#pragma once

#include "ai_config.hpp"
#include "ai_http.hpp"
#include "ai_provider.hpp"
#include "ai_secret.hpp"
#include "experiment.hpp"
#include <nlohmann/json.hpp>

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace genesis::ui {

class Stage4UiState {
  public:
    Stage4UiState() = default;
    ~Stage4UiState();
    Stage4UiState(const Stage4UiState&) = delete;
    Stage4UiState& operator=(const Stage4UiState&) = delete;

    void init();
    void shutdown();
    const ai::AISettings& model_settings() const { return settings_; }
    bool model_ready() const;
    void draw_model_settings(bool advisor, const world::View& design = {});

    void draw_automation_plc_tab(
        const world::View& design,
        bool readonly,
        const world::AssemblyFrame& live_frame,
        const std::function<bool(const nlohmann::json&, const char*)>& apply_physics_patch);

    void draw_ai_advisor_tab(
        const world::View& design,
        bool readonly,
        const std::function<bool(const nlohmann::json&, const char*)>& apply_physics_patch);

  private:
    void start_isolated_comparison(const world::View& design, const nlohmann::json& proposals);
    void start_llm_connection_test();
    void save_connection();
    void remove_key(const std::string& ref);
    void fill_connection(const ai::ModelConnection& entry);
    void start_llm_semantic_advice(const world::View& design, const nlohmann::json& analysis);

    bool initialized_ = false;
    std::unique_ptr<ai::AIConfigStore> config_store_;
    std::unique_ptr<ai::SecretStore> secret_store_;
    ai::AISettings settings_{};
    char url_buf_[256]{};
    char model_buf_[128]{};
    char key_buf_[1024]{};
    int protocol_idx_ = 0;
    int timeout_ms_ = ai::kDefaultTimeoutMs;
    bool has_saved_key_ = false;
    std::string secret_status_msg_;

    nlohmann::json last_analysis_;
    std::weak_ptr<const world::PreparedView> analysis_base_;
    std::weak_ptr<const world::PreparedView> automation_draft_base_;
    std::string automation_draft_;
    std::string automation_parse_error_;
    std::string template_sensor_id_;

    std::mutex async_mutex_;
    std::atomic_bool compare_running_{false};
    std::jthread compare_worker_;
    std::weak_ptr<const world::PreparedView> comparison_base_;
    nlohmann::json last_comparison_;
    std::string compare_error_;

    std::atomic_bool llm_running_{false};
    std::shared_ptr<ai::HttpCancelToken> llm_cancel_;
    std::jthread llm_worker_;
    std::string llm_status_;
    std::string llm_reply_;
};

}  // namespace genesis::ui
