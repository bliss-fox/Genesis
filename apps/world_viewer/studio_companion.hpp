#pragma once
#include "studio_actions.hpp"
#include <deque>

namespace genesis::ui {

enum class GuideState { ready, working, draft, attention, help };
struct CompanionGuide {
    // The default model context is the public scene name and preset label.
    std::string topic;
    GuideState state=GuideState::draft;
    std::string headline,detail,next,principle;
    std::string change;
    std::string highlight;
    int sample=-1;
    int channel=-1;
};
CompanionGuide workshop_guide(const Studio& s,const LinkagePanel& p);
CompanionGuide sketch_guide(const LinkagePanel& p);
std::string companion_answer(const CompanionGuide& guide,const std::string& question,
    const Studio* studio=nullptr,const nlohmann::json* bom=nullptr);
std::string slide_readings(const TrainRun& run,int cursor,int selected);
std::string reading_question(const CompanionGuide& guide,const Studio* studio,const std::string& question);

struct Companion {
    enum class Source { local, model, notice };
    struct Exchange {
        std::string topic,question,reply;
        Source source=Source::local;
        bool can_preview{};
    };
    bool open{},scroll{},unread{},include_previous{};
    std::string input,quotation;
    std::optional<Exchange> review;
    std::deque<Exchange> history;
    static constexpr size_t capacity=20;
    void remember(Exchange pair);
    void finish_review(bool accepted,const std::string& note);
    void clear();
    void ask(const ai::AISettings& settings,const std::string& topic,const std::string& question);
    bool can_continue(const ai::AISettings& settings,const std::string& topic) const;
    bool pending() const {return waiting.has_value();}
    const std::string& pending_text() const {return waiting.value().question;}
    void collect();
    void cancel();
private:
    StudioPlanner dialogue;
    std::optional<Exchange> waiting;
    std::string service,model;
    ai::ExternalProtocol protocol{};
};

} // namespace genesis::ui
