#include "ui_stage4.hpp"
#include "ai_advisor.hpp"
#include "document.hpp"

#include <imgui.h>
#include <misc/cpp/imgui_stdlib.h>
#include <algorithm>
#include <cstring>
#include <format>
#include <string>
#include <vector>

namespace genesis::ui {
namespace {

using nlohmann::json;

void copy_to_buf(const std::string& src, char* dst, size_t cap) {
    if (!dst || cap == 0) return;
    const size_t n = std::min(src.size(), cap - 1);
    std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

}  // namespace

Stage4UiState::~Stage4UiState() {
    shutdown();
}

void Stage4UiState::init() {
    if (initialized_) return;
    try {
        config_store_ = std::make_unique<ai::AIConfigStore>();
        secret_store_ = ai::create_secret_store(config_store_->directory(), "genesis_stage4");
        const auto loaded = config_store_->load();
        settings_ = loaded.settings;
        fill_connection(settings_);
        has_saved_key_ = secret_store_ && !settings_.secret_ref.empty() &&
                         secret_store_->has_valid_secret(settings_.secret_ref, settings_.base_url);
        if (has_saved_key_) {
            secret_status_msg_ = "已绑定加密密钥 (" + settings_.secret_backend + ")";
        } else if (!settings_.secret_ref.empty()) {
            secret_status_msg_ = "当前地址的密钥不可用，请重新绑定。";
        } else if (model_ready()) secret_status_msg_ = "本机服务可以免密钥使用。";
        else secret_status_msg_ = "选择服务后填入自己的 API 密钥。本地指令无需密钥。";
    } catch (const std::exception& ex) {
        secret_status_msg_ = std::string("密钥存储初始化提示：") + ex.what();
    }
    initialized_ = true;
}

bool Stage4UiState::model_ready() const {
    if (!settings_.external_enabled || settings_.model.empty() || !secret_store_) return false;
    const auto endpoint=ai::validate_and_resolve_url(settings_.base_url,settings_.protocol);
    return endpoint.ok && (has_saved_key_ || (endpoint.is_loopback && settings_.secret_ref.empty()));
}

void Stage4UiState::shutdown() {
    if (llm_cancel_) llm_cancel_->cancel();
    if (llm_worker_.joinable()) {
        llm_worker_.request_stop();
        llm_worker_.join();
    }
    if (compare_worker_.joinable()) {
        compare_worker_.request_stop();
        compare_worker_.join();
    }
    std::memset(key_buf_, 0, sizeof(key_buf_));
    initialized_ = false;
}

void Stage4UiState::start_isolated_comparison(const world::View& design, const json& proposals) {
    if (compare_running_.load() || !design || !world::view_is_assembly(design)) return;
    if (compare_worker_.joinable()) compare_worker_.join();
    compare_running_.store(true);
    {
        std::lock_guard<std::mutex> lk(async_mutex_);
        compare_error_.clear();
        last_comparison_ = json{};
        comparison_base_ = design;
    }
    compare_worker_ = std::jthread([this, design, proposals](std::stop_token stop) {
        try {
            json res = world::evaluate_assembly_candidates_isolated(design, proposals, stop);
            std::lock_guard<std::mutex> lk(async_mutex_);
            last_comparison_ = std::move(res);
        } catch (const std::exception& ex) {
            std::lock_guard<std::mutex> lk(async_mutex_);
            compare_error_ = ex.what();
        }
        compare_running_.store(false);
    });
}

void Stage4UiState::start_llm_connection_test() {
    if (llm_running_.load() || !secret_store_) return;
    if (llm_worker_.joinable()) llm_worker_.join();

    const std::string raw_url = ai::trim_ascii(url_buf_);
    const std::string model = ai::trim_ascii(model_buf_);
    const auto proto = static_cast<ai::ExternalProtocol>(protocol_idx_);
    const auto resolved = ai::validate_and_resolve_url(raw_url, proto);
    if (!resolved.ok) {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "URL 校验失败：" + resolved.user_message;
        return;
    }
    if (model.empty()) {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "请填写该服务可用的模型 ID。";
        return;
    }

    std::string api_key = ai::trim_ascii(key_buf_);
    const auto connection = settings_.for_endpoint(raw_url);
    if (api_key.empty() && !connection.secret_ref.empty()) {
        auto loaded = secret_store_->load_detailed(connection.secret_ref, raw_url);
        if (loaded.ok()) api_key = std::move(loaded.api_key);
    }
    if (api_key.empty() && !resolved.is_loopback) {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "缺少已保存的 API 密钥（仅本地回环端点允许无密钥）。";
        return;
    }

    llm_cancel_ = std::make_shared<ai::HttpCancelToken>();
    llm_running_.store(true);
    {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "正在通过 WinHTTP TLS 测试外部模型连通性...";
    }
    const int timeout = std::clamp(timeout_ms_, ai::kMinTimeoutMs, ai::kMaxTimeoutMs);
    auto cancel = llm_cancel_;
    llm_worker_ = std::jthread([this, resolved, proto, model, timeout, cancel, key = std::move(api_key)](std::stop_token) mutable {
        ai::OpenAICompatibleProvider provider;
        const auto payload = provider.build_connection_test_request(proto, model, false);
        ai::HttpPostRequest req{};
        req.url = resolved;
        req.bearer_token = key;
        req.content_type = payload.content_type;
        req.body = payload.body;
        req.timeout_ms = timeout;
        const auto resp = ai::winhttp_post_json(req, cancel);
        ai::secure_wipe(req.bearer_token);

        std::string msg;
        if (resp.transport_error != ai::HttpTransportError::none) {
            msg = "连接失败：" + ai::redact_secrets(resp.detail, key);
        } else if (resp.http_status < 200 || resp.http_status >= 300) {
            msg = std::format("HTTP {}：{}", resp.http_status,
                              ai::redact_secrets(ai::extract_server_error_hint(resp.body), key));
        } else {
            const auto parsed = provider.parse_connection_test_response(proto, resp.body);
            if (parsed.ok) {
                msg = std::format("连通性通过（{:.0f} ms，模型 {}）", resp.latency_ms,
                                  parsed.response_model.empty() ? model : parsed.response_model);
            } else {
                msg = "响应解析失败：" + ai::redact_secrets(parsed.user_message, key);
            }
        }
        ai::secure_wipe(key);
        {
            std::lock_guard<std::mutex> lk(async_mutex_);
            llm_status_ = std::move(msg);
        }
        llm_running_.store(false);
    });
}

void Stage4UiState::start_llm_semantic_advice(const world::View& design, const json& analysis) {
    if (llm_running_.load() || !secret_store_ || !design) return;
    if (llm_worker_.joinable()) llm_worker_.join();

    const std::string raw_url = ai::trim_ascii(url_buf_);
    const std::string model = ai::trim_ascii(model_buf_);
    const auto proto = static_cast<ai::ExternalProtocol>(protocol_idx_);
    const auto resolved = ai::validate_and_resolve_url(raw_url, proto);
    if (!resolved.ok || model.empty()) {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "请先填写有效的外部 Base URL 和 Model。";
        return;
    }

    std::string api_key = ai::trim_ascii(key_buf_);
    const auto connection = settings_.for_endpoint(raw_url);
    if (api_key.empty() && !connection.secret_ref.empty()) {
        auto loaded = secret_store_->load_detailed(connection.secret_ref, raw_url);
        if (loaded.ok()) api_key = std::move(loaded.api_key);
    }
    if (api_key.empty() && !resolved.is_loopback) {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "请先保存加密 API 密钥后再请求外部语义建议。";
        return;
    }

    const std::string sys_prompt =
        "You are a Genesis CAD/CAE mechanical engineering advisor. "
        "Summarize the assembly findings and rank the engineering trade-offs in concise Chinese (<= 160 words). "
        "NEVER claim physics passed without Chrono verification; all numeric verification is performed by OCCT/Chrono.";
    const std::string user_prompt = "Assembly diagnostics JSON:\n" + analysis.dump();

    const auto body = ai::text_request(resolved,model,sys_prompt,user_prompt);

    llm_cancel_ = std::make_shared<ai::HttpCancelToken>();
    llm_running_.store(true);
    {
        std::lock_guard<std::mutex> lk(async_mutex_);
        llm_status_ = "正在请求外部模型给出工程语义分析...";
        llm_reply_.clear();
    }
    const int timeout = std::clamp(timeout_ms_, ai::kMinTimeoutMs, ai::kMaxTimeoutMs);
    auto cancel = llm_cancel_;
    llm_worker_ = std::jthread([this, resolved, proto, timeout, cancel,
                                payload_str = body.dump(), key = std::move(api_key)](std::stop_token) mutable {
        ai::OpenAICompatibleProvider provider;
        ai::HttpPostRequest req{};
        req.url = resolved;
        req.bearer_token = key;
        req.content_type = "application/json";
        req.body = payload_str;
        req.timeout_ms = timeout;
        const auto resp = ai::winhttp_post_json(req, cancel);
        ai::secure_wipe(req.bearer_token);

        std::string status_msg, reply_msg;
        if (resp.transport_error != ai::HttpTransportError::none) {
            status_msg = "请求失败：" + ai::redact_secrets(resp.detail, key);
        } else if (resp.http_status < 200 || resp.http_status >= 300) {
            status_msg = std::format("HTTP {}：{}", resp.http_status,
                                     ai::redact_secrets(ai::extract_server_error_hint(resp.body), key));
        } else {
            const auto parsed = provider.parse_connection_test_response(proto, resp.body);
            if (parsed.ok) {
                status_msg = std::format("已收到语义建议（{:.0f} ms；数值仍以 Chrono 隔离验证为准）", resp.latency_ms);
                reply_msg = ai::redact_secrets(parsed.reply_text, key);
            } else {
                status_msg = "解析响应失败：" + ai::redact_secrets(parsed.user_message, key);
            }
        }
        ai::secure_wipe(key);
        {
            std::lock_guard<std::mutex> lk(async_mutex_);
            llm_status_ = std::move(status_msg);
            llm_reply_ = std::move(reply_msg);
        }
        llm_running_.store(false);
    });
}

void Stage4UiState::draw_automation_plc_tab(
    const world::View& design,
    bool readonly,
    const world::AssemblyFrame& live_frame,
    const std::function<bool(const json&, const char*)>& apply_physics_patch) {
    if (!design || !world::view_is_assembly(design)) {
        ImGui::TextDisabled("请先进入多零件装配（≥2 个零件）以配置传感器与确定性软 PLC。");
        return;
    }

    const world::View observed = design;
    const auto& d_obj = world::view_data(observed).at("design");
    const auto pids = world::view_part_ids(design);
    const auto cids = world::view_connection_ids(design);

    // Live PLC & Sensor Telemetry Card
    if (!live_frame.plc_state.empty() || !live_frame.sensors.empty()) {
        ImGui::TextColored(ImVec4(0.38f, 0.90f, 0.78f, 1.0f),
                           "实时软 PLC 状态：%s (停留 %.3f s)",
                           live_frame.plc_state.empty() ? "—" : live_frame.plc_state.c_str(),
                           live_frame.plc_state_elapsed_s);
        for (const auto& sr : live_frame.sensors) {
            ImGui::TextColored(sr.triggered ? ImVec4(0.35f, 0.92f, 0.55f, 1.0f) : ImVec4(0.68f, 0.74f, 0.80f, 1.0f),
                               "  [%s] %s (%s): %.3f %s",
                               sr.triggered ? "ON " : "OFF", sr.id.c_str(), sr.type.c_str(),
                               sr.value, sr.unit.c_str());
        }
        ImGui::Separator();
    }

    ImGui::BeginDisabled(readonly);

    // --- 1. Sensors CRUD ---
    json cur_sensors = (d_obj.contains("sensors") && d_obj.at("sensors").is_array())
        ? d_obj.at("sensors") : json::array();
    if (ImGui::CollapsingHeader(std::format("物理快照传感器 ({})", cur_sensors.size()).c_str(),
                                ImGuiTreeNodeFlags_DefaultOpen)) {
        for (size_t i = 0; i < cur_sensors.size(); ++i) {
            const auto& s = cur_sensors.at(i);
            ImGui::BulletText("%s [%s]", s.value("id", "").c_str(), s.value("type", "").c_str());
            ImGui::SameLine();
            if (ImGui::SmallButton(std::format("删##sen_{}", i).c_str())) {
                json next_s = cur_sensors;
                next_s.erase(next_s.begin() + static_cast<ptrdiff_t>(i));
                apply_physics_patch(json{{"sensors", next_s.empty() ? json(nullptr) : next_s}}, "delete_sensor");
                break;
            }
        }

        static int sen_type = 1; // limit_switch
        static int sen_ci = 0, sen_pa = 0, sen_pb = 1, sen_trig = 0;
        static double sen_thresh = 20.0, sen_range = 25.0, sen_hyst = 0.5;
        static constexpr const char* kSenTypes[] = {
            "joint_position (关节位置/角度)",
            "limit_switch (限位开关)",
            "proximity (接近/光电传感器)",
            "force_torque (接触力/驱动力矩)"};
        static constexpr const char* kTrigNames[] = {"gte (≥ 触发)", "lte (≤ 触发)"};
        ImGui::Combo("传感器类型", &sen_type, kSenTypes, 4);

        if ((sen_type == 0 || sen_type == 1) && !cids.empty()) {
            sen_ci = std::clamp(sen_ci, 0, static_cast<int>(cids.size()) - 1);
            if (ImGui::BeginCombo("目标连接副", cids[static_cast<size_t>(sen_ci)].c_str())) {
                for (int i = 0; i < static_cast<int>(cids.size()); ++i)
                    if (ImGui::Selectable(cids[static_cast<size_t>(i)].c_str(), i == sen_ci)) sen_ci = i;
                ImGui::EndCombo();
            }
            if (sen_type == 1) {
                ImGui::InputDouble("触发阈值 (mm/°)", &sen_thresh, 1.0, 5.0, "%.2f");
                ImGui::Combo("触发条件", &sen_trig, kTrigNames, 2);
                ImGui::InputDouble("回差 hysteresis", &sen_hyst, 0.1, 0.5, "%.2f");
            }
        } else if (sen_type == 2 && pids.size() >= 2) {
            sen_pa = std::clamp(sen_pa, 0, static_cast<int>(pids.size()) - 1);
            sen_pb = std::clamp(sen_pb, 0, static_cast<int>(pids.size()) - 1);
            if (sen_pa == sen_pb) sen_pb = (sen_pa + 1) % static_cast<int>(pids.size());
            if (ImGui::BeginCombo("安装零件", pids[static_cast<size_t>(sen_pa)].c_str())) {
                for (int i = 0; i < static_cast<int>(pids.size()); ++i)
                    if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == sen_pa)) sen_pa = i;
                ImGui::EndCombo();
            }
            if (ImGui::BeginCombo("检测目标零件", pids[static_cast<size_t>(sen_pb)].c_str())) {
                for (int i = 0; i < static_cast<int>(pids.size()); ++i)
                    if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == sen_pb)) sen_pb = i;
                ImGui::EndCombo();
            }
            ImGui::InputDouble("感应距离 range_mm", &sen_range, 2.0, 10.0, "%.2f");
        } else if (sen_type == 3 && !pids.empty()) {
            sen_pa = std::clamp(sen_pa, 0, static_cast<int>(pids.size()) - 1);
            if (ImGui::BeginCombo("测力零件(接触法向力)", pids[static_cast<size_t>(sen_pa)].c_str())) {
                for (int i = 0; i < static_cast<int>(pids.size()); ++i)
                    if (ImGui::Selectable(pids[static_cast<size_t>(i)].c_str(), i == sen_pa)) sen_pa = i;
                ImGui::EndCombo();
            }
            ImGui::InputDouble("触发力阈值 (N)", &sen_thresh, 0.5, 2.0, "%.2f");
        }

        if (ImGui::Button("+ 添加物理快照传感器", ImVec2(-1.0f, 0.0f))) {
            json next_s = cur_sensors;
            std::string sid;
            for (size_t serial = next_s.size() + 1;; ++serial) {
                sid = std::format("sen-{}", serial);
                if (std::ranges::none_of(next_s, [&](const auto& existing) {
                        return existing.value("id", "") == sid;
                    })) break;
            }
            if (sen_type == 0 && !cids.empty()) {
                next_s.push_back({{"id", sid}, {"type", "joint_position"}, {"connection_id", cids[static_cast<size_t>(sen_ci)]}});
                apply_physics_patch(json{{"sensors", next_s}}, "add_sensor");
            } else if (sen_type == 1 && !cids.empty()) {
                next_s.push_back({{"id", sid}, {"type", "limit_switch"}, {"connection_id", cids[static_cast<size_t>(sen_ci)]},
                                  {"threshold", sen_thresh}, {"trigger", sen_trig == 0 ? "gte" : "lte"},
                                  {"hysteresis", std::max(0.0, sen_hyst)}});
                apply_physics_patch(json{{"sensors", next_s}}, "add_sensor");
            } else if (sen_type == 2 && pids.size() >= 2) {
                next_s.push_back({{"id", sid}, {"type", "proximity"}, {"part_id", pids[static_cast<size_t>(sen_pa)]},
                                  {"target_part_id", pids[static_cast<size_t>(sen_pb)]},
                                  {"range_mm", std::max(0.5, sen_range)}});
                apply_physics_patch(json{{"sensors", next_s}}, "add_sensor");
            } else if (sen_type == 3 && !pids.empty()) {
                next_s.push_back({{"id", sid}, {"type", "force_torque"}, {"part_id", pids[static_cast<size_t>(sen_pa)]},
                                  {"threshold", std::max(0.0, sen_thresh)}, {"trigger", "gte"}});
                apply_physics_patch(json{{"sensors", next_s}}, "add_sensor");
            }
        }
    }

    // --- 2. Deterministic Soft-PLC Controller ---
    if (ImGui::CollapsingHeader("确定性固定周期软 PLC 控制器", ImGuiTreeNodeFlags_DefaultOpen)) {
        const bool has_ctrl = d_obj.contains("controller") && d_obj.at("controller").is_object();
        if (has_ctrl) {
            const auto& c = d_obj.at("controller");
            ImGui::Text("扫描周期：%lld μs  |  初态：%s",
                        c.value("scan_period_us", 1000LL),
                        c.value("initial_state", "").c_str());
            if (c.contains("states") && c.at("states").is_array()) {
                for (const auto& st : c.at("states")) {
                    const size_t n_out = st.contains("outputs") ? st.at("outputs").size() : 0;
                    const size_t n_tr = st.contains("transitions") ? st.at("transitions").size() : 0;
                    ImGui::BulletText("状态 %s（%zu 路有限力/转矩输出，%zu 条转移）",
                                      st.value("name", "").c_str(), n_out, n_tr);
                }
            }
            if (ImGui::Button("清除软 PLC 控制器", ImVec2(-1.0f, 0.0f))) {
                apply_physics_patch(json{{"controller", nullptr}}, "clear_controller");
            }
        } else {
            ImGui::TextDisabled("尚未配置软 PLC。严禁强制速度/位置副，仅允许控制有限力/转矩驱动启停与方向。");
            const std::string d_cid = d_obj.contains("drive") && d_obj.at("drive").is_object()
                ? d_obj.at("drive").value("connection_id", "") : "";
            std::vector<std::string> switches;
            for (const auto& sensor : cur_sensors) {
                if (!d_cid.empty() && sensor.value("type", "") == "limit_switch" &&
                    sensor.value("connection_id", "") == d_cid)
                    switches.push_back(sensor.at("id").get<std::string>());
            }
            if (std::ranges::find(switches, template_sensor_id_) == switches.end())
                template_sensor_id_ = switches.empty() ? "" : switches.front();
            if (!switches.empty() && ImGui::BeginCombo("反转限位开关", template_sensor_id_.c_str())) {
                for (const auto& id : switches)
                    if (ImGui::Selectable(id.c_str(), id == template_sensor_id_)) template_sensor_id_ = id;
                ImGui::EndCombo();
            }
            const bool can_template = !template_sensor_id_.empty();
            ImGui::BeginDisabled(!can_template);
            if (ImGui::Button("生成标准往复限位软 PLC 模板 (正向→限位反转→停机)", ImVec2(-1.0f, 0.0f))) {
                const auto& s_id = template_sensor_id_;
                const int step_us = world::view_data(design).at("simulation").value("step_us", 1000);
                json ctrl{
                    {"scan_period_us", step_us * 2},
                    {"initial_state", "FORWARD"},
                    {"states", json::array({
                        {{"name", "FORWARD"},
                         {"outputs", json::array({{{"connection_id", d_cid}, {"enabled", true}, {"direction", 1}, {"scale", 1.0}}})},
                         {"transitions", json::array({{{"to", "REVERSE"},
                                                       {"all", json::array({{{"sensor_id", s_id}, {"op", "eq"}, {"value", true}}})},
                                                       {"min_dwell_s", 0.02}}})}},
                        {{"name", "REVERSE"},
                         {"outputs", json::array({{{"connection_id", d_cid}, {"enabled", true}, {"direction", -1}, {"scale", 0.8}}})},
                         {"transitions", json::array({{{"to", "STOP"}, {"min_dwell_s", 0.25}}})}},
                        {{"name", "STOP"},
                         {"outputs", json::array({{{"connection_id", d_cid}, {"enabled", false}}})},
                         {"transitions", json::array()}}
                    })}
                };
                apply_physics_patch(json{{"controller", ctrl}}, "apply_plc_template");
            }
            ImGui::EndDisabled();
            if (!can_template) {
                ImGui::TextDisabled("请先配置主驱动，并在该运动副上添加限位开关。");
            }
        }
    }

    if (ImGui::CollapsingHeader("编辑传感器、PLC 步序与关联配置")) {
        constexpr const char* keys[] = {"sensors", "controller", "drives", "loads", "springs", "couplings"};
        auto load_draft = [&] {
            json editable = json::object();
            for (const char* key : keys) editable[key] = d_obj.value(key, json(nullptr));
            automation_draft_ = editable.dump(2);
            automation_draft_base_ = observed;
            automation_parse_error_.clear();
        };
        if (automation_draft_.empty()) load_draft();
        const bool stale = automation_draft_base_.lock() != observed;
        if (stale) ImGui::TextWrapped("装配已变化。重新载入当前配置后可继续编辑。");
        if (ImGui::SmallButton("载入当前配置")) load_draft();
        ImGui::TextWrapped("修改引用编号即可重新绑定。字段设为 null 可解除对应配置。可在同一次提交中调整传感器和 PLC 条件。");
        ImGui::InputTextMultiline("##automation_json", &automation_draft_, ImVec2(-1.0f, 210.0f));
        ImGui::BeginDisabled(automation_draft_base_.lock() != observed);
        if (ImGui::Button("提交配置变更")) {
            automation_parse_error_.clear();
            try {
                const auto patch = world::parse_strict_json(automation_draft_);
                if (!patch.is_object()) throw std::invalid_argument("配置必须为 JSON 对象");
                for (const auto& [key, unused] : patch.items()) {
                    (void)unused;
                    if (std::ranges::find(keys, key) == std::end(keys))
                        throw std::invalid_argument("此面板不支持字段 " + key);
                }
                if (apply_physics_patch(patch, "edit_automation_bindings")) automation_draft_.clear();
            } catch (const std::exception& e) {
                automation_parse_error_ = e.what();
            }
        }
        ImGui::EndDisabled();
        if (!automation_parse_error_.empty()) ImGui::TextWrapped("%s", automation_parse_error_.c_str());
    }
    ImGui::EndDisabled();
}

void Stage4UiState::draw_ai_advisor_tab(
    const world::View& design,
    bool readonly,
    const std::function<bool(const json&, const char*)>& apply_physics_patch) {
    if (!initialized_) init();
    if (!design || !world::view_is_assembly(design)) {
        ImGui::TextDisabled("多零件 AI 辅助与隔离对照需要至少 2 个零件的装配视图。");
        return;
    }

    const auto cur_fp = world::view_data(design).at("experiment_fingerprint").get<std::string>();
    if (analysis_base_.lock() != design) {
        analysis_base_ = design;
        try {
            last_analysis_ = world::analyze_assembly_diagnostics(design, nullptr);
        } catch (...) {
            last_analysis_ = json{};
        }
    }

    ImGui::TextWrapped("红线：AI/规则仅提供语义建议与候选补丁，全部物理结果由 OCCT + Chrono 在隔离副本实算，须人工确认后经 History 原子提交。");
    ImGui::Separator();

    // --- 1. Deterministic Diagnostics & Proposals ---
    if (ImGui::Button("刷新多零件工程诊断", ImVec2(-1.0f, 0.0f))) {
        try {
            last_analysis_ = world::analyze_assembly_diagnostics(design, nullptr);
        } catch (...) {}
    }

    if (last_analysis_.is_object() && last_analysis_.value("ok", false)) {
        ImGui::Text("总质量 %.3f kg | DOF=%d | 碰撞=%s | 传感器=%zu",
                    last_analysis_.value("total_mass_kg", 0.0),
                    last_analysis_.value("instantaneous_dof", 0),
                    last_analysis_.value("contacts_enabled", false) ? "开" : "关",
                    last_analysis_.value("sensor_count", size_t{0}));
        if (last_analysis_.contains("findings") && last_analysis_.at("findings").is_array()) {
            for (const auto& f : last_analysis_.at("findings")) {
                const std::string sev = f.value("severity", "info");
                const ImVec4 col = (sev == "error") ? ImVec4(1.0f, 0.42f, 0.38f, 1.0f)
                                                    : ImVec4(0.95f, 0.78f, 0.30f, 1.0f);
                ImGui::TextColored(col, "• [%s] %s", sev.c_str(), f.value("message", "").c_str());
            }
        }

        const bool has_props = last_analysis_.contains("proposals") &&
                               last_analysis_.at("proposals").is_array() &&
                               !last_analysis_.at("proposals").empty();
        if (has_props) {
            ImGui::Spacing();
            const bool busy = compare_running_.load();
            ImGui::BeginDisabled(busy);
            if (ImGui::Button(busy ? "正在 Chrono 隔离副本并行复算中..." : "隔离副本 Chrono 对照试算 (零污染主设计)",
                              ImVec2(-1.0f, 0.0f))) {
                start_isolated_comparison(design, last_analysis_.at("proposals"));
            }
            ImGui::EndDisabled();
        } else {
            ImGui::TextDisabled("当前装配尚无待优化驱动/接触候选补丁（配置主驱动或碰撞后将自动生成）。");
        }
    }

    // --- 2. Isolated Chrono Verification Results + Human-Confirm Commit ---
    {
        std::lock_guard<std::mutex> lk(async_mutex_);
        const bool same_base = comparison_base_.lock() == design;
        if (same_base && !compare_error_.empty()) {
            ImGui::TextColored(ImVec4(1.0f, 0.42f, 0.38f, 1.0f), "隔离对照失败：%s", compare_error_.c_str());
        }
        if (!same_base && last_comparison_.is_object()) {
            ImGui::TextDisabled("对照结果已过期，请基于当前设计与试算设置重新比较。");
        }
        if (same_base && last_comparison_.is_object() && last_comparison_.value("ok", false) &&
            last_comparison_.value("base_experiment_fingerprint", "") == cur_fp) {
            ImGui::Separator();
            const auto& bm = last_comparison_.at("base_metrics");
            const std::string rec_id = last_comparison_.contains("recommended_candidate_id") &&
                                       last_comparison_.at("recommended_candidate_id").is_string()
                ? last_comparison_.at("recommended_candidate_id").get<std::string>()
                : std::string{};
            ImGui::TextColored(ImVec4(0.45f, 0.88f, 0.82f, 1.0f),
                               "隔离对照结果（基线=%s | %s推荐=%s）",
                               bm.value("outcome", "").c_str(),
                               last_comparison_.value("recommendation_basis", "") == "physics_only" ? "物理指标" : "目标",
                               rec_id.empty() ? "无通过方案" : rec_id.c_str());

            if (last_comparison_.contains("candidates") && last_comparison_.at("candidates").is_array()) {
                for (const auto& c : last_comparison_.at("candidates")) {
                    const std::string cid = c.value("id", "");
                    const std::string title = c.value("title", cid);
                    const auto& cm = c.at("metrics");
                    const bool verified = cm.value("verified_by_chrono", false);
                    const std::string out = cm.value("outcome", "rejected");
                    const bool is_rec = (!rec_id.empty() && cid == rec_id);

                    ImGui::PushID(cid.c_str());
                    ImGui::TextColored(is_rec ? ImVec4(0.35f, 0.92f, 0.55f, 1.0f) : ImVec4(0.88f, 0.92f, 0.96f, 1.0f),
                                       "%s%s", is_rec ? "★ " : "• ", title.c_str());
                    ImGui::Text("  Chrono实算=%s | 结果=%s | 副残差=%.4fmm | 穿透=%.3fmm",
                                verified ? "已完成校核" : "未完成校核", out.c_str(),
                                cm.value("max_joint_residual_mm", 0.0),
                                cm.value("peak_penetration_mm", 0.0));
                    const auto diagnostic = c.value("diagnostic", cm.value("diagnostic", std::string{}));
                    if (!diagnostic.empty()) ImGui::TextWrapped("%s", diagnostic.c_str());
                    if (verified && out == "passed" && c.value("patch_kind", "") == "assembly_physics" &&
                        comparison_base_.lock() == design && !readonly) {
                        if (ImGui::SmallButton("人工确认并原子应用 (Ctrl+Z 可撤销)")) {
                            apply_physics_patch(c.at("patch"), "ai_candidate_apply");
                        }
                    }
                    ImGui::PopID();
                }
            }
        }
    }

    // --- 3. Optional External LLM (WinHTTP + DPAPI/WinCred Encrypted Secret Store) ---
    ImGui::Spacing();
    draw_model_settings(true,design);
}

void Stage4UiState::fill_connection(const ai::ModelConnection& entry) {
    copy_to_buf(entry.base_url,url_buf_,sizeof(url_buf_));
    copy_to_buf(entry.model,model_buf_,sizeof(model_buf_));
    protocol_idx_ = int(entry.protocol);
    timeout_ms_ = entry.timeout_ms;
    std::memset(key_buf_,0,sizeof(key_buf_));
    secret_status_msg_ = entry.secret_ref.empty() ? "填入模型 ID 和密钥，可按需修改服务地址。" :
        "已保存此服务的密钥。留空可沿用，填入新密钥将替换它。";
    std::lock_guard<std::mutex> lock(async_mutex_);
    llm_status_.clear();
    llm_reply_.clear();
}

void Stage4UiState::save_connection() {
    const auto url = ai::trim_ascii(url_buf_);
    const auto proto = static_cast<ai::ExternalProtocol>(protocol_idx_);
    const auto resolved = ai::validate_and_resolve_url(url,proto);
    auto entry = settings_.for_endpoint(url);
    entry.base_url = url;
    entry.model = ai::trim_ascii(model_buf_);
    entry.protocol = proto;
    entry.timeout_ms = std::clamp(timeout_ms_,ai::kMinTimeoutMs,ai::kMaxTimeoutMs);
    entry.external_enabled = true;
    if (!resolved.ok || entry.model.empty()) {
        secret_status_msg_ = resolved.ok ? "请填写模型 ID。" : resolved.user_message;
        return;
    }
    auto key = ai::trim_ascii(key_buf_);
    std::memset(key_buf_,0,sizeof(key_buf_));
    if (!key.empty()) {
        const auto saved = secret_store_->save_detailed(key,url,entry.secret_ref);
        ai::secure_wipe(key);
        if (!saved.ok()) {
            secret_status_msg_ = "密钥加密保存失败。"+saved.detail;
            return;
        }
        entry.secret_ref = saved.secret_ref;
        entry.secret_endpoint = resolved.canonical_binding;
        entry.secret_backend = saved.backend;
    } else if ((!resolved.is_loopback || !entry.secret_ref.empty()) &&
               !secret_store_->has_valid_secret(entry.secret_ref,url)) {
        secret_status_msg_ = "请为这个地址单独填写密钥。";
        return;
    }
    auto next = settings_;
    next.activate(entry);
    config_store_->save(next);
    settings_ = std::move(next);
    has_saved_key_ = !entry.secret_ref.empty();
    secret_status_msg_ = "已选用 "+entry.model+(has_saved_key_ ? " · 密钥已加密保存" : " · 本机连接");
}

void Stage4UiState::remove_key(const std::string& ref) {
    if (!secret_store_->remove_detailed(ref).confirmed_gone()) {
        secret_status_msg_="清除失败，密钥可能仍在。";
        return;
    }
    const auto remove = [&](ai::ModelConnection& entry) {
        if (entry.secret_ref!=ref) return;
        entry.secret_ref.clear();
        entry.secret_endpoint.clear();
        entry.secret_backend.clear();
        entry.external_enabled=false;
    };
    if (settings_.secret_ref==ref) has_saved_key_=false;
    remove(settings_);
    for (auto& entry : settings_.other_connections) remove(entry);
    std::memset(key_buf_,0,sizeof(key_buf_));
    config_store_->save(settings_);
    config_store_->scrub_backup_secret_ref(ref);
    secret_status_msg_="已清除该服务的密钥。";
}

void Stage4UiState::draw_model_settings(bool advisor, const world::View& design) {
    if (advisor && !ImGui::CollapsingHeader("外部模型与加密密钥")) return;
    const bool busy = llm_running_.load();
    ImGui::TextWrapped("%s",secret_status_msg_.c_str());
    {
        std::lock_guard<std::mutex> lock(async_mutex_);
        if (!llm_status_.empty()) ImGui::TextWrapped("%s",llm_status_.c_str());
    }
    if (busy && ImGui::Button("取消连接请求") && llm_cancel_) llm_cancel_->cancel();
    ImGui::BeginDisabled(busy || !config_store_ || !secret_store_);
    const auto gap = ImGui::GetStyle().ItemSpacing.x;
    const auto width = (ImGui::GetContentRegionAvail().x-gap)/2;
    for (int i=0; i<int(ai::presets.size()); ++i) {
        if (i%2) ImGui::SameLine();
        const auto& pre = ai::presets[i];
        if (ImGui::Button(pre.name,{width,0})) {
            auto entry = settings_.for_endpoint(pre.url);
            if (entry.base_url.empty()) {
                entry.protocol = pre.protocol;
                entry.base_url = pre.url;
                entry.model = pre.model;
                entry.timeout_ms = 60000;
            }
            fill_connection(entry);
        }
    }
    if (ImGui::BeginCombo("连接","已保存的服务 / 自定义网关")) {
        const auto option = [&](const ai::ModelConnection& entry) {
            if (entry.base_url.empty()) return;
            const auto label = entry.model+"   "+entry.base_url;
            if (ImGui::Selectable(label.c_str())) fill_connection(entry);
        };
        option(settings_);
        for (const auto& entry : settings_.other_connections) option(entry);
        if (ImGui::Selectable("自定义网关")) fill_connection({});
        ImGui::EndCombo();
    }
    static constexpr const char* protocols[]{"Chat Completions","OpenAI Responses","Claude Messages"};
    if (ImGui::InputText("服务地址",url_buf_,sizeof(url_buf_))) {
        std::memset(key_buf_,0,sizeof(key_buf_));
        secret_status_msg_ = "密钥只用于已绑定的地址。";
    }
    ImGui::InputText("模型 ID",model_buf_,sizeof(model_buf_));
    ImGui::Combo("协议",&protocol_idx_,protocols,3);
    ImGui::InputInt("超时 (ms)",&timeout_ms_,1000,5000);
    ImGui::InputText("API Key",key_buf_,sizeof(key_buf_),ImGuiInputTextFlags_Password);
    const auto bound = settings_.for_endpoint(url_buf_);
    bool erase=false;
    if (!bound.secret_ref.empty()) {
        if (ImGui::SmallButton("清除此服务的密钥")) ImGui::OpenPopup("##remove-key");
        if (ImGui::BeginPopup("##remove-key")) {
            ImGui::TextWrapped("永久清除 %s 的密钥？",bound.base_url.c_str());
            erase = ImGui::Button("确认清除");
            ImGui::SameLine();
            if (ImGui::Button("取消") || erase) ImGui::CloseCurrentPopup();
            ImGui::EndPopup();
        }
    }
    try {
        if (erase) remove_key(bound.secret_ref);
        if (ImGui::Button("保存并选用")) save_connection();
        ImGui::SameLine();
        if (ImGui::Button("测试连接")) start_llm_connection_test();
    } catch (const std::exception& e) {
        secret_status_msg_ = std::string("配置未完整保存。")+e.what();
    }
    if (advisor && ImGui::SmallButton("请求语义建议") && last_analysis_.is_object())
        start_llm_semantic_advice(design, last_analysis_);
    ImGui::EndDisabled();
    std::lock_guard<std::mutex> lock(async_mutex_);
    if (advisor && !llm_reply_.empty()) {
        ImGui::Separator();
        ImGui::TextWrapped("%s",llm_reply_.c_str());
    }
}

}  // namespace genesis::ui
