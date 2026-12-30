#include "studio_actions.hpp"
#include "ai_secret.hpp"
#include <algorithm>
#include <format>

namespace genesis::ui {
using nlohmann::json;

json planning_request(const ai::AISettings& settings, Scene scene, int slot, const std::string& prompt) {
    if (ai::trim_ascii(prompt).empty() || prompt.size()>512 || !ai::is_valid_utf8(prompt))
        throw std::invalid_argument("请用一句话描述意图，最多 512 字节。");
    json options = json::object(), scenes = json::array({"未支持"});
    for (auto target : studio_scenes) {
        const auto name = scene_name(target);
        scenes.push_back(name);
        auto& commands = options[name] = json::array();
        for (auto action : actions_for(target,prompt))
            commands.push_back({{"id",commands.size()},{"label",describe(action)}});
    }
    const auto instruction = std::string(
        "你是创作伙伴。只返回 JSON，字段 scene 目标场景中文名、steps 操作编号数组、idea 创意建议、"
        "pending 还未解决的部分、bars 两端点名称数组、fixed 支点名称数组。不使用的字符串或数组留空。"
        "可以自由探索新结构。idea 用两句话建议一种可观察的现象，pending 如实保留受限或依赖实物的部分。"
        "不要声称已执行、判定通过或给出假想读数。没有可行步骤也要回应创意。"
        "可独立完成的部分可以单独规划。想新画机构时 scene 选我的草图，"
        "用户明确要新机构运动时 steps 从试算开始，否则留空。"
        "用连续大写字母表示点，bars 例如 [\"AB\",\"BC\",\"BD\"]，fixed 例如 [\"A\"]。"
        "最多26点32根杆，必须连通，本机排布，用户可编辑。不要生成尺寸坐标和物理参数。"
        "不新画时 bars 和 fixed 留空。"
        "从目标场景的清单中选 0 到 4 个编号，顺序为设起始角、改变条件或试算、叠图或笔位、定位、播放或暂停、查看清单。"
        "每类最多一个。只切换场景用空数组。保持当前场景，除非明确要求切换。"
        "没有可执行部分时 scene 选未支持并留空 steps。仅可选择用户原句里的自定义值，参数不匹配时不得擅自取近似档。"
        "不用猜数值或解释试验结论。雨刷只比较每个 1.3 秒采样窗口是否摆够 90 度。"
        "齿轮工作台允许依次新建底板、接轮、试算和起转对照。接轮后由用户摆放，不能预设放置结果。"
        "单缸机可调减重孔、接输出轮、调制动、试推力、比较起转、定位换阀分歧。燃烧、温度和油耗均待探索。"
        "重力摆比较首次过竖线，双摆移动笔在第二根杆上的位置。可选操作如下。\n")+options.dump();
    json input{{"scene",scene_name(scene)},{"intent",prompt}};
    if (scene!=Scene::sketch) input["selection"] = slot>last_slot(scene)?"自定义":slot_label(scene,slot);
    const json names{{"type","array"},{"items",{{"type","string"}}}};
    json schema{{"type","object"},{"additionalProperties",false},{"required",{"scene","steps","idea","pending","bars","fixed"}},
        {"properties",{
            {"scene",{{"type","string"},{"enum",scenes}}},
            {"idea",{{"type","string"}}},{"pending",{{"type","string"}}},{"bars",names},{"fixed",names},
            {"steps",{{"type","array"},{"items",{{"type","integer"}}}}}
        }}};
    const auto url = ai::validate_and_resolve_url(settings.base_url,settings.protocol);
    if (!url.ok) throw std::invalid_argument(url.user_message);
    return ai::text_request(url,settings.model,instruction,input.dump(),schema);
}

namespace {
int phase(Intent intent) {
    switch (intent) {
    case Intent::release_at: case Intent::gear_blank: return 0;
    case Intent::attach_pen: case Intent::overlay: return 2;
    case Intent::focus: case Intent::replay: case Intent::reversal: case Intent::spinup: case Intent::valve_check: return 3;
    case Intent::play: case Intent::pause: return 4;
    case Intent::inspect: return 5;
    case Intent::carry_output: return 6;
    default: return 1;
    }
}
} // namespace

StudioPlan parse_plan(Scene scene, const std::string& reply, const std::string& prompt) {
    if (reply.size()>512) throw std::invalid_argument("模型输出过长，未执行。");
    const auto plan = world::parse_strict_json(reply);
    if (!plan.is_object() || plan.size()!=2 || !plan.at("scene").is_string() ||
        !plan.at("steps").is_array() || plan["steps"].size()>4)
        throw std::invalid_argument("计划格式错误，未执行。");
    for (auto target : studio_scenes) {
        if (plan.at("scene")!=scene_name(target)) continue;
        const auto options = actions_for(target,prompt);
        StudioPlan result;
        if (target!=scene) result.push_back({Intent::open,target});
        int previous = -1;
        for (const auto& index : plan.at("steps")) {
            if (!index.is_number_integer() || index<0 || index>=options.size())
                throw std::invalid_argument("模型选择了未知操作。");
            const auto action = options.at(index.get<size_t>());
            const bool read_rail=action.intent==Intent::move_slide &&
                (SlideTool(action.slot)==SlideTool::nearest || SlideTool(action.slot)==SlideTool::farthest ||
                 SlideTool(action.slot)==SlideTool::low_angle || SlideTool(action.slot)==SlideTool::high_angle ||
                 (action.reports_reading() && SlideTool(action.slot)!=SlideTool::clip_lamp));
            const int order=read_rail?3:action.intent==Intent::solve && target==Scene::train?2:phase(action.intent);
            if (order<=previous) throw std::invalid_argument("步骤重复或顺序冲突。");
            previous=order;
            result.push_back(action);
        }
        if (!result.empty()) return result;
    }
    throw std::invalid_argument("没有匹配的操作。");
}

Proposal parse_proposal(Scene scene, const std::string& reply, const std::string& prompt) {
    if (reply.size()>8192) throw std::invalid_argument("计划超出长度。");
    const auto doc=world::parse_strict_json(reply);
    Proposal out;
    if (!doc.is_object() || !doc.at("steps").is_array()) throw std::invalid_argument("缺少计划。");
    if (doc.size()==2) {
        out.actions=parse_plan(scene,reply,prompt);
        return out;
    }
    if (doc.size()!=6 || !doc.at("scene").is_string() || !doc.at("bars").is_array() ||
        !doc.at("fixed").is_array()) throw std::invalid_argument("计划格式不符。");
    out.idea=doc.at("idea").get<std::string>();
    out.pending=doc.at("pending").get<std::string>();
    if (!doc.at("bars").empty() || !doc.at("fixed").empty()) {
        if (doc.at("scene")!=scene_name(Scene::sketch))
            throw std::invalid_argument("新草图需要在我的草图中预览。");
        out.draft=layout_sketch(doc.at("bars").get<std::vector<std::string>>(),
                               doc.at("fixed").get<std::vector<std::string>>());
        if (!doc.at("steps").empty()) {
            out.actions=parse_plan(Scene::sketch,json{{"scene",doc.at("scene")},{"steps",doc.at("steps")}}.dump(),prompt);
            if (out.actions.front().intent!=Intent::solve)
                throw std::invalid_argument("草案需要先试算才能测量或回放。");
        }
    } else if (!doc.at("steps").empty() || (doc.at("scene")!="未支持" && doc.at("scene")!=scene_name(scene))) {
        out.actions=parse_plan(scene,json{{"scene",doc.at("scene")},{"steps",doc.at("steps")}}.dump(),prompt);
    } else if (out.idea.empty() && out.pending.empty()) {
        throw std::invalid_argument("没有可用的建议。");
    }
    return out;
}

void StudioPlanner::ask(const ai::AISettings& settings, Scene scene, int slot, const std::string& prompt) {
    stop();
    launch(settings,planning_request(settings,scene,slot,prompt).dump(),scene,prompt,false);
}

void StudioPlanner::discuss(const ai::AISettings& settings,const std::string& topic,const std::string& question,
    const std::pair<std::string,std::string>* previous) {
    stop();
    if (ai::trim_ascii(question).empty() || question.size()>1024 || !ai::is_valid_utf8(question))
        throw std::invalid_argument("请写下问题，最多 1024 字节。");
    const auto url=ai::validate_and_resolve_url(settings.base_url,settings.protocol);
    if (!url.ok) throw std::invalid_argument(url.user_message);
    json content{{"scene",topic},{"question",question}};
    if (previous) content["previous"]={{"question",previous->first},{"answer",previous->second}};
    constexpr auto instruction=
        "你是 Genesis 机械工坊的 AI 伙伴小齿。用用户的语言直接回应，像坐在同一张工作台边的同伴。"
        "可以讨论机构原理、比较创意、拆分目标和建议可逆的小实验。用简短纯文本，先回答，再给一个可操作的下一步。"
        "你只能看到场景名称、这次问题中的文字和用户主动附带的上一轮对话。用户可能在问题中选贴本机读数。你没有执行或读取工程的权限。"
        "不得杜撰读数、尺寸、校核结论或声称已执行操作。区分假设和事实。实测请引导用户在小齿点本机读数。"
        "创作画布快捷键包括 9 直列六联机，0 对置六联机，Shift+9 星形六联机，Q 调整，B 试算依据，F1 设置，F2 鼠标跟随。"
        "不要输出命令、JSON 或要求用户提供密钥。";
    launch(settings,ai::text_request(url,settings.model,instruction,content.dump()).dump(),Scene::sketch,{},true);
}

void StudioPlanner::launch(const ai::AISettings& settings,std::string body,Scene scene,std::string prompt,bool read_only) {
    const auto url = ai::validate_and_resolve_url(settings.base_url,settings.protocol);
    if (!settings.external_enabled || !url.ok || settings.model.empty())
        throw std::invalid_argument("请先保存有效的模型地址和名称。也可在画布直接使用本地指令。");
    cancel = std::make_shared<ai::HttpCancelToken>();
    running = true;
    worker = std::jthread([this,settings,url,body=std::move(body),scene,prompt=std::move(prompt),token=cancel,read_only](std::stop_token stop) {
        ai::HttpPostRequest request;
        try {
            request.url = url;
            request.body = body;
            request.timeout_ms = std::clamp(settings.timeout_ms,ai::kMinTimeoutMs,ai::kMaxTimeoutMs);
            if (!settings.secret_ref.empty()) {
                auto store = ai::create_secret_store(ai::default_config_dir(),"genesis_stage4");
                auto saved = store->load_detailed(settings.secret_ref,settings.base_url);
                if (!saved.ok()) throw std::runtime_error("密钥与当前服务不匹配或不可用，请重新配置。");
                request.bearer_token.swap(saved.api_key);
            }
            if (request.bearer_token.empty() && !url.is_loopback)
                throw std::runtime_error("请先保存与该地址绑定的加密密钥。");
            const auto response = ai::winhttp_post_json(request,token);
            ai::secure_wipe(request.bearer_token);
            if (response.transport_error != ai::HttpTransportError::none)
                throw std::runtime_error("请求中断或连接失败，未执行。请检查模型连接。");
            if (response.http_status<200 || response.http_status>=300)
                throw std::runtime_error(std::format("模型服务返回 HTTP {}，未执行。",response.http_status));
            const auto parsed = ai::OpenAICompatibleProvider{}.parse_connection_test_response(settings.protocol,response.body);
            if (!parsed.ok) throw std::runtime_error("模型未返回完整答复，未执行。");
            if (!stop.stop_requested() && read_only) {
                if (parsed.reply_text.size()>8192 || parsed.reply_text.find('\0')!=std::string::npos ||
                    !ai::is_valid_utf8(parsed.reply_text) || ai::trim_ascii(parsed.reply_text).empty())
                    throw std::runtime_error("答复为空、过长或编码无效，请换一种问法。");
                answer=ai::trim_ascii(parsed.reply_text);
            } else if (!stop.stop_requested()) {
                try { suggestion = parse_proposal(scene,parsed.reply_text,prompt); }
                catch (const std::exception&) { error = "模型未选出有效操作。请具体描述想改变的条件。"; }
            }
        } catch (const std::exception& e) {
            ai::secure_wipe(request.bearer_token);
            error = e.what();
        }
        running = false;
    });
}

void StudioPlanner::stop() {
    if (worker.joinable()) {
        worker.request_stop();
        if (cancel) cancel->cancel();
        worker.join();
    }
    running = false;
    cancel.reset();
    suggestion = {};
    answer.clear();
    error.clear();
}
} // namespace genesis::ui
