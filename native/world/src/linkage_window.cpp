// Timing is a question about already recorded samples. No interpolation,
// back-driving, or skipping earlier encounters to find a better later one.
#include "experiment_internal.hpp"
#include "linkage.hpp"

namespace world {
namespace {
using Time = std::int64_t;

struct Window {
    Time count, deadline, minimum, pin;
    std::vector<PinXY> offsets{{0,0}};

    Window(const json& q, const json& route, const json& sketch) {
        fields(q,{"encounters","finish_by_us","min_duration_us","pin","offsets_mm"});
        count=strict_int64(q.at("encounters"),"encounters");
        deadline=strict_int64(q.at("finish_by_us"),"finish_by_us");
        minimum=strict_int64(q.at("min_duration_us"),"min_duration_us");
        pin=strict_int64(q.at("pin"),"pin");
        const auto start=route.at("through_us").get<Time>(), end=route.at("end_us").get<Time>();
        if (count<1 || count>16 || deadline<=start || deadline>end || minimum<0 || minimum>end-start)
            throw std::invalid_argument("检查前 1 至 16 次进入，截止时刻须位于后段内，最短用时不能超出后段时长");
        if (pin<0 || static_cast<size_t>(pin)>=sketch.at("pins_mm").size())
            throw std::invalid_argument("计时问题的移动点不在草图中");
        const auto& moves=q.at("offsets_mm");
        if (!moves.is_array() || moves.size()>8)
            throw std::invalid_argument("请指定至多 8 组附加位移，原位自动计入");
        for (const auto& xy : moves) {
            const auto v=coordinates<2>(xy,"offsets_mm");
            if (std::ranges::find(offsets,v)!=offsets.end() || std::max(std::abs(v[0]),std::abs(v[1]))>20000)
                throw std::invalid_argument("附加位移不得为零、重复或超出范围");
            offsets.push_back(v);
        }
    }
};

json interval(const json& pass, Time step, const Window& q) {
    const auto& band=pass.at("status");
    json result{{"step_us",step},{"band",band},{"status","not_checked"}};
    if (band!="inside" && band!="outside") {
        result["diagnostic"]=pass.value("diagnostic","本次未完成正向行程");
        return result;
    }
    const auto a=pass.at("start_us").get<Time>(), b=pass.at("end_us").get<Time>();
    const auto lower=b-a-2*step, upper=b-a;
    result["entry_us"]={a,a+step};
    result["exit_us"]={b-step,b};
    result["duration_us"]={lower,upper};
    result["max_offset_mm"]=pass.at("max_offset_mm");
    result["travel_outside_count"]=pass.at("travel_outside_count");
    result["deadline"]=b<=q.deadline ? "within" : b-step>q.deadline ? "late" : "unresolved";
    result["duration"]=lower>=q.minimum ? "within" : upper<q.minimum ? "short" : "unresolved";
    if (band=="outside" || result["deadline"]=="late" || result["duration"]=="short")
        result["status"]="missed";
    else if (result["deadline"]=="unresolved" || result["duration"]=="unresolved")
        result["status"]="unresolved";
    else result["status"]="within_samples";
    return result;
}

json encounter(const json& row, size_t k, Time step, const Window& q) {
    json item{{"number",k+1},{"status","not_checked"}};
    if (!row.contains("pairs") || k>=row.at("pairs").size()) {
        item["diagnostic"]=row.contains("pairs") ? "记录中没有这次进入，未检" :
            row.value("diagnostic","缺少配对读数，未检");
        return item;
    }
    const auto& pair=row.at("pairs").at(k);
    auto a=interval(row.at("original_step").at("passes").at(k),step,q);
    auto b=interval(row.at("smaller_step").at("passes").at(k),step/2,q);
    if (pair=="not_checked" || pair=="reversed")
        item["diagnostic"]="行程截断、反向、采样不足或两个时间段无法配对";
    else if (pair=="disagreement" || a.at("deadline")!=b.at("deadline") || a.at("duration")!=b.at("duration")) {
        item["status"]="disagreement";
        item["diagnostic"]="两种步长对同一次经过的判断不同";
    } else {
        item["status"]=a.at("status");
        if (item["status"]=="unresolved") item["diagnostic"]="采样区间跨过设定门槛，无法确定";
    }
    item["original_step"]=std::move(a);
    item["smaller_step"]=std::move(b);
    return item;
}

std::string summarize(const json& rows) {
    if (rows.empty()) return "not_checked";
    for (const char* key : {"not_checked","disagreement","unresolved","missed"})
        if (std::ranges::any_of(rows,[&](const json& row){return row.at("status")==key;})) return key;
    return std::ranges::all_of(rows,[](const json& row){return row.at("status")=="within_samples";})
        ? "within_samples" : "not_checked";
}
} // namespace

json linkage_window(const LinkageRun& run, const json& stroke, const json& trial, const json& question) {
    const auto route=linkage_route(run,stroke);
    const auto& sketch=run.report.at("sketch");
    const Window q(question,route,sketch);
    json answer{{"question",question},{"status","not_checked"},{"basis","paired_sample_brackets"},
                {"route",route},{"frozen",stroke.at("frozen")},{"positions",json::array()}};
    if (!trial.contains("slide") || trial.at("slide").at("options").empty()) {
        answer["diagnostic"]="缺少锁定笔位的双步长读数，先做移点对照";
        return answer;
    }
    const auto& plan=trial.at("slide");
    const auto& option=plan.at("options").front();
    if (trial.at("sketch")!=sketch || trial.at("probe").at("pin")!=q.pin ||
        plan.at("through_us")!=route.at("through_us") || option.at("rule")!="original" ||
        option.at("frozen")!=stroke.at("frozen"))
        throw std::invalid_argument("必须沿用原草图、移动点、时间分界与原笔位");
    const auto& positions=option.at("positions");
    const auto step=sketch.at("step_us").get<Time>();
    for (const auto& v : q.offsets) {
        json row{{"offset_mm",v},{"status","not_checked"},{"encounters",json::array()}};
        const auto found=std::ranges::find_if(positions,[&](const json& r){return r.at("offset_mm")==v;});
        if (found==positions.end()) row["diagnostic"]="指定的位移没有双步长试验";
        else {
            for (size_t i=0; i<static_cast<size_t>(q.count); ++i)
                row["encounters"].push_back(encounter(*found,i,step,q));
            row["status"]=summarize(row.at("encounters"));
        }
        answer["positions"].push_back(std::move(row));
    }
    answer["status"]=summarize(answer.at("positions"));
    return answer;
}

} // namespace world
