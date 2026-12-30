#include "studio_companion.hpp"
#include <chrono>
#include <thread>

namespace {
using namespace genesis;
using namespace genesis::ui;
void check(bool value,const char* message) {
    if (!value) throw std::runtime_error(message);
}
void settle(Companion& c) {
    const auto until=std::chrono::steady_clock::now()+std::chrono::seconds(5);
    while (c.pending()) {
        if (std::chrono::steady_clock::now()>until) throw std::runtime_error("no model response");
        c.collect();
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}
}

void companion_test(const std::string& localhost) {
    check(localhost.starts_with("http://127.0.0.1:"),"loopback required");
    Companion c;
    LinkagePanel drawing;
    auto g=sketch_guide(drawing);
    check(g.state==GuideState::draft && companion_answer(g,"第一人称视角").find("F2")!=std::string::npos,
        "empty sketch or camera answer");
    const auto bill=nlohmann::json::parse(R"({
        "bom_version":"local-test",
        "project":{"total_kind_count":2,"total_instance_count":3,"total_planned_qty":null,"groups":[
            {"category":"加工件","kind_count":0,"instance_count":0,"planned_qty_total":0,"rows":[]},
            {"category":"标准件","kind_count":1,"instance_count":2,"planned_qty_total":5,
                "rows":[{"name":"螺母","part_number":"M6","planned_qty":5,"instance_count":2}]},
            {"category":"采购总成","kind_count":1,"instance_count":1,"planned_qty_total":null,
                "rows":[{"name":"减速机","planned_qty":null,"instance_count":1}]}
        ]},"example":{"groups":[]}})");
    const auto list=companion_answer(g,"标准件和采购总成的用量",nullptr,&bill);
    check(list.find("项目  2 种，计划 待确认，实例 3 件")!=std::string::npos &&
        list.find("螺母  ·  M6\n  计划 5 件，实例 2 件")!=std::string::npos &&
        list.find("采购总成  1 种，计划 待确认，实例 1 件")!=std::string::npos &&
        list.find("减速机  ·  待确认")!=std::string::npos,"parts lost their category, quantity or pending label");
    bool refused=false;
    try {(void)reading_question(g,nullptr,"不该引用");} catch (const std::invalid_argument&) {refused=true;}
    check(refused,"draft exported as a reading");
    auto card=g;
    card.state=GuideState::ready;
    card.headline="样本";
    card.detail="1.25 mm";
    card.next="private-only";
    const auto quoted=reading_question(card,nullptr,"讨论一下");
    check(quoted=="讨论一下\n\n我选取的本机读数\n样本\n1.25 mm","unexpected reading attachment");
    c.input="原稿";
    c.review=Companion::Exchange{g.topic,c.input,{},Companion::Source::notice};
    c.finish_review(false,"已返回");
    check(c.input=="原稿" && !c.review && c.history.back().reply=="已返回","cancel lost draft");
    c.review=Companion::Exchange{g.topic,"示例指令",{},Companion::Source::notice};
    c.finish_review(true,"已确认");
    check(c.input=="原稿" && !c.review && c.history.back().question=="示例指令","example changed draft");
    c.review=Companion::Exchange{g.topic,c.input,{},Companion::Source::notice};
    c.finish_review(true,"已确认");
    check(c.input.empty() && !c.review && c.history.size()==3,"accepted preview not recorded");
    c.clear();
    for (size_t i=0;i<Companion::capacity+5;++i)
        c.remember({"本地",std::to_string(i),"private-only"});
    check(c.history.size()==Companion::capacity && c.history.front().question=="5" && c.unread,"unbounded session");
    for (const auto mode:{ai::ExternalProtocol::openai_responses,ai::ExternalProtocol::anthropic_messages,
                         ai::ExternalProtocol::openai_chat_completions}) {
        ai::AISettings cfg;
        cfg.protocol=mode;
        cfg.model="buddy-test";
        cfg.base_url=localhost+"/v1";
        cfg.external_enabled=false;
        check(ai::validate_and_resolve_url(cfg.base_url,mode).is_loopback,"local connections only");
        bool denied=false;
        try {c.ask(cfg,g.topic,"not-enabled");} catch (const std::exception&) {denied=true;}
        check(denied && !c.pending(),"sent while disabled");
        cfg.external_enabled=true;
        c.include_previous=true;
        c.ask(cfg,g.topic,"first");
        settle(c);
        check(c.history.back().source==Companion::Source::model && c.history.back().reply=="在这里" &&
            c.can_continue(cfg,g.topic) && !c.can_continue(cfg,"齿轮工作台"),"wrong session");
        auto alternative=cfg;
        alternative.protocol=mode==ai::ExternalProtocol::openai_responses?
            ai::ExternalProtocol::anthropic_messages:ai::ExternalProtocol::openai_responses;
        check(!c.can_continue(alternative,g.topic),"context crossed protocols");
        c.include_previous=true;
        c.ask(cfg,g.topic,"second");
        settle(c);
        check(c.history.back().reply=="{\"scene\":\"单缸发动机\",\"steps\":[1]}" &&
            c.history.back().source==Companion::Source::model && !c.include_previous,"model text changed into commands");
        c.ask(cfg,g.topic,"third");
        settle(c);
        c.ask(cfg,g.topic,quoted);
        settle(c);
        check(c.history.back().question==quoted && c.history.back().reply=="在这里","reviewed text changed");
        cfg.base_url=localhost+"/refuse";
        check(!c.can_continue(cfg,g.topic),"context crossed providers");
        c.include_previous=true;
        c.ask(cfg,g.topic,"refused");
        settle(c);
        check(c.history.back().source==Companion::Source::notice && !c.can_continue(cfg,g.topic),"failed request retained a reply");
        cfg.base_url=localhost+"/delay";
        c.ask(cfg,g.topic,"cancel");
        std::this_thread::sleep_for(std::chrono::milliseconds(170));
        c.cancel();
        c.collect();
        check(!c.pending() && c.history.back().source==Companion::Source::notice &&
            c.history.back().reply.find("取消")!=std::string::npos,"late reply survived cancellation");
    }
    c.input="unsent";
    c.quotation="unsent";
    c.clear();
    check(c.history.empty() && c.input.empty() && c.quotation.empty() && !c.pending() && !c.unread,"session not cleared");
}
