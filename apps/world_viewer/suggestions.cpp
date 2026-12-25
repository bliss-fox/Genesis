#include "client.hpp"
#include <cmath>
#include <format>
#include <random>

namespace genesis {
namespace {
XYZ level_point(XYZ free, const XYZ& pivot) {
    free[1] = pivot[1];
    return free;
}

double milliseconds(Clock::duration dt) {
    return std::chrono::duration<double,std::milli>(dt).count();
}
} // namespace

void Client::toggle_assist() {
    invalidate("toggle");
    assist_mode = assist_mode == "off" ? enabled_mode : "off";
    if (draft && !draft->numeric) draft->moved = Clock::now();
    record("assist_mode",{{"assist_mode",assist_mode}});
}

void Client::invalidate(const char* reason) {
    if (!request) return;
    inference->cancel();
    record("assist_invalidate",{{"request_id",request->id},{"reason",reason},
                                {"visible",ghost && ghost->presented},{"pending",!answered}});
    request.reset();
    ghost.reset();
}

bool Client::eligible() const {
    if (closing_state || assist_mode == "off" || !design || !world::view_has_hinge(design) || creation ||
        comparison_active() ||
        !grabbed || camera_dragging() || active || !draft || draft->numeric ||
        draft->base != design || draft->generation != generation || !draft->seq ||
        !draft->projectable || !edit_error.empty() || viewport.selected != viewport.hinge_id)
        return false;
    const auto level = level_point(draft->point,pivot);
    try {
        return world::different_axis(design,pivot,draft->point) &&
               world::different_axis(design,pivot,level) &&
               world::different_axis(design,draft->point,level);
    } catch (const std::invalid_argument&) {
        return false;
    }
}

assist::Context Client::context() const {
    const auto& point = draft->point;
    double distance = std::hypot(point[0]-pivot[0],point[1]-pivot[1]);
    const auto a = viewport.project_mm(pivot), b = viewport.project_mm(point);
    const double pixels = std::hypot(a.x-b.x,a.y-b.y)/canvas.GetDPIScaling();
    return {std::abs(point[1]-pivot[1])/distance, pixels,
            std::min(1.,distance/draft->path_mm),draft->preference};
}

json Client::binding(const assist::Context& input, int id) const {
    const auto& data = world::view_data(design);
    auto candidates = json::array();
    for (const auto& [key,kind] : input.choices) {
        const auto point = kind=="level" ? level_point(draft->point,pivot) : draft->point;
        candidates.push_back({{"id",key},{"kind",kind},{"point_mm",point}});
    }
    auto fresh = context();
    fresh.choices = input.choices;
    const auto described = fresh.describe();
    return {{"work_id",work_id},{"part_id",viewport.part_id},{"hinge_id",viewport.hinge_id},
            {"base_revision",data.at("revision")},{"design_fingerprint",data.at("design_fingerprint")},
            {"geometry_key",data.at("mesh").at("geometry_key")},
            {"experiment_fingerprint",data.at("experiment_fingerprint")},
            {"interaction_generation",generation},{"draft_id",draft->id},{"seq",draft->seq},
            {"request_id",id},{"candidate_version",id},{"candidates",candidates},
            {"context",described},{"context_fingerprint",assist::fingerprint(described)},
            {"assist_mode",assist_mode},{"provider",inference->name()}};
}

bool Client::current_request() const {
    return request && eligible() && request->id == request_serial &&
           request->binding == binding(request->context,request->id);
}

void Client::update_assist() {
    const auto now = Clock::now();
    if (request && !answered && now-request->sent >= assist::timeout) {
        answered = true;
        inference->cancel();
        record("assist_reply",{{"request_id",request->id},{"status","timeout"},{"raw",""},
                               {"inference_ms",nullptr},{"elapsed_ms",milliseconds(now-request->sent)}});
    }
    auto replies = inference->poll();
    if (held_reply && (!test_hold_first_reply || closing_state)) {
        replies.push_back(std::move(*held_reply));
        held_reply.reset();
    }
    for (auto& reply : replies) {
        if (test_hold_first_reply && !closing_state && reply.ticket->id == 1) {
            held_reply = std::move(reply);
            record("assist_held", {{"request_id", 1}});
            continue;
        }
        // The same coordinates in another window, version or gesture cannot
        // satisfy this identity check. Only one terminal reply per ticket.
        std::string status = "stale";
        if (reply.ticket == request && current_request()) {
            if (answered) status = "duplicate";
            else {
                answered = true;
                status = assist::decode(reply);
                if (status == "level" && draft->preference >= 0) {
                    for (const auto& [id,kind] : request->context.choices)
                        if (kind == "level") ghost = Ghost{level_point(draft->point,pivot),id};
                }
            }
        }
        record("assist_reply",{{"request_id",reply.ticket->id},{"status",status},
            {"provider",inference->name()},{"raw",reply.answer.raw},{"model_intent",reply.answer.model_intent},
            {"inference_ms",reply.inference_ms},{"elapsed_ms",milliseconds(now-reply.ticket->sent)}});
    }
    if (closing_state || request || !draft || !draft->seq || draft->numeric || camera_dragging() || assist_mode=="off" ||
        now-draft->moved < assist::stable || !eligible()) return;
    auto input = context();
    if (!std::isfinite(input.distance_px)) return;
    // Opaque labels and enumeration order vary independently of intent.
    static std::mt19937 rng{std::random_device{}()};
    const auto prefix = std::format("{:08x}-",rng());
    input.choices[0] = {prefix+"a","free"};
    input.choices[1] = {prefix+"b","level"};
    if (rng() & 1) std::swap(input.choices[0].first,input.choices[1].first);
    if (rng() & 1) std::swap(input.choices[0],input.choices[1]);
    const int id = ++request_serial;
    auto metadata = binding(input,id);
    const auto sent = Clock::now();
    request = std::make_shared<assist::Request>(id,draft->moved,sent,input,metadata);
    answered = false;
    metadata["stable_ms"] = milliseconds(sent-draft->moved);
    metadata["timeout_ms"] = assist::timeout.count();
    record("assist_request",std::move(metadata),sent);
    inference->submit(request);
}

bool Client::acceptable() const {
    return ghost && ghost->presented && request && layout_request == request->id &&
           layout.show() && current_request();
}

void Client::present_assist(Clock::time_point presented) {
    if (!ghost) return;
    const bool visible = request && layout_request == request->id && layout.show();
    if (visible && !ghost->presented)
        record("assist_visible",{{"request_id",request->id},{"candidate_id",ghost->id},
               {"latency_ms",milliseconds(presented-request->moved)},
               {"request_to_present_ms",milliseconds(presented-request->sent)}},presented);
    ghost->presented = visible;
}

} // namespace genesis
