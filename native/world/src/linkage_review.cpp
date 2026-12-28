// A recording may be shared by another process. Its claims never become
// current results until the original experiment and each observation agree.
#include "experiment_internal.hpp"
#include "linkage_internal.hpp"

namespace world {
namespace {
void require_same(const json& archived, const json& regenerated, std::string_view label) {
    // Compare canonical JSON, including integer time fields. Whitespace and
    // object key order are immaterial. Do not round physical sample values.
    if (archived.dump()!=regenerated.dump())
        throw std::invalid_argument(std::format("记录中的 {} 与本机复算不一致，未采用",label));
}

json reproduce_measurement(const LinkageRun& run, const json& readings, std::stop_token stop) {
    fields(readings,{"tracer","passages","stroke","swing"});
    json query = json::object();
    json invalid_time;
    if (readings.contains("swing")) {
        const auto& swing=readings.at("swing");
        query["swing_window_us"]=swing.at("window_us");
        if (swing.contains("selected")) query["swing_from_us"]=swing.at("selected").at("from_us");
    }
    if (readings.contains("tracer")) query["tracer"]=readings.at("tracer").at("marker");
    if (readings.contains("stroke")) query["stroke"]=readings.at("stroke").at("question");
    if (readings.contains("passages")) {
        const auto& p = readings.at("passages");
        if (!p.contains("band_deg"))
            throw std::invalid_argument("原记录缺少计时范围，无法验证。请修正后重新导出");
        const auto limits = coordinates<2>(p.at("band_deg"),"band_deg");
        const auto start = strict_int64(p.at("from_us"),"from_us");
        if (start<0 || start>run.frames.back().time_us || start%run.frames.at(1).time_us)
            throw std::invalid_argument("原记录的计时起点未落在实际帧上");
        if (limits[0]<limits[1]) {
            query["band_deg"]=p.at("band_deg");
            query["from_us"]=start;
        } else {
            try {
                (void)measure_linkage_passages(run,limits[0],limits[1],start);
            } catch (const std::invalid_argument& e) {
                invalid_time={{"status","not_checked"},{"diagnostic",e.what()},
                    {"band_deg",limits},{"from_us",start}};
            }
        }
    }
    auto regenerated = measure_linkage(run,query,stop);
    if (!invalid_time.empty()) regenerated["passages"]=std::move(invalid_time);
    require_same(readings,regenerated,"measurement");
    return regenerated;
}
} // namespace

LinkageReview reproduce_linkage(const json& study, const LinkageProgress& progress, std::stop_token stop) {
    if (stop.stop_requested()) throw Cancelled{};
    fields(study,{"format","format_version","sketch","status","experiment_fingerprint","sketch_fingerprint",
        "topology","bom","parts_geometry","original_evaluation","trajectory","backend","sample_count",
        "samples","measurement","stroke_test"});
    if (study.at("format")!="genesis.linkage.study" || strict_int64(study.at("format_version"),"format_version")!=1)
        throw std::invalid_argument("需要 genesis.linkage.study v1");
    const auto& sketch = study.at("sketch");
    const auto steps = strict_int64(sketch.at("steps"),"steps");
    if (study.at("status")!="completed" || steps<1 || steps>20000 || !study.contains("samples") ||
        !study.at("samples").is_array() || study.at("samples").size()!=static_cast<size_t>(steps)+1 ||
        strict_int64(study.at("sample_count"),"sample_count")!=steps+1)
        throw std::invalid_argument("需要完整的逐帧读数。请在桌面导出全部读数，或运行 --linkage 加 --samples");
    if (study.at("sketch_fingerprint")!=fingerprint(sketch))
        throw std::invalid_argument("草图与记录中的标识不一致");
    const auto& samples = study.at("samples");
    const bool test = study.contains("stroke_test");
    const size_t extra = test ? 2*(1+study.at("stroke_test").at("probe").at("offsets_mm").size()) : 0;
    if (extra>18) throw std::invalid_argument("复查最多支持 8 个位移");
    if (progress) progress(0,1+extra);
    LinkageReview verified;
    auto& run = verified.run;
    run = run_linkage(sketch,stop);
    if (run.report.at("status")!="completed")
        throw std::invalid_argument("本机无法完成原试算。"+run.report.value("diagnostic","请检查物理校核"));
    for (const auto& [key,value] : run.report.items())
        require_same(study.at(key),value,key);
    if (run.frames.size()!=samples.size()) throw std::invalid_argument("复算帧数与原记录不一致");
    for (size_t i=0; i<run.frames.size(); ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        require_same(samples.at(i),linkage_sample(run.frames[i]),std::format("samples[{}]",i));
    }
    if (study.contains("measurement"))
        verified.measurement = reproduce_measurement(run,study.at("measurement"),stop);
    if (progress) progress(1,1+extra);
    if (test) {
        const auto& archived = study.at("stroke_test");
        const auto& question = archived.at("probe");
        if (!verified.measurement.contains("stroke") || !verified.measurement.at("stroke").contains("frozen") ||
            question.at("frozen")!=verified.measurement.at("stroke").at("frozen"))
            throw std::invalid_argument("移点对照没有沿用原试验的笔位和通道");
        const auto& stroke=verified.measurement.at("stroke");
        if (question.contains("slide") && (stroke.contains("search") || stroke.at("question").contains("route")) &&
            question.at("slide").value("through_us",sketch.at("steps").get<int>()/2*sketch.at("step_us").get<int>())!=
                linkage_route(run,stroke).at("through_us"))
            throw std::invalid_argument("通道和试移笔位须使用同一个时间分界");
        verified.stroke_test = challenge_linkage(sketch,question,[&](size_t done, size_t total) {
            if (progress) progress(1+done,1+total);
        },stop);
        require_same(archived,verified.stroke_test,"stroke_test");
    }
    if (stop.stop_requested()) throw Cancelled{};
    return verified;
}

} // namespace world
