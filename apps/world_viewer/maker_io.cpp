#include "maker.hpp"
#include "document.hpp"
#include "studio_document.hpp"
#include <format>

namespace genesis::maker {
namespace {
json xy(Point p) {return json::array({p.x,p.y});}
Point point2(const json& a) {return {a.at(0).get<double>(),a.at(1).get<double>()};}
json location(Point p,double z=0) {return json::array({p.x,p.y,z});}
json marker(Line l) {return {{"part",l.id},{"angle_deg",l.angle},{"mm",l.mm}};}
int number(const json& v) {
    if (!ui::integer_in(v,0,10000000)) throw std::invalid_argument("编号或整数超出范围。");
    return v.get<int>();
}
Line read_line(const json& v) {
    return {number(v.at("part")),v.at("angle_deg").get<double>(),v.at("mm").get<double>()};
}
}

std::string part_id(Id id) {return std::format("part-{:02}",id+1);}
std::string joint_id(Id id) {return std::format("conn-{:02}",id);}

json Plan::input() const {
    validate();
    json parts=json::array(),items=json::array(),joints=json::array(),elastic=json::array();
    json drives=json::array(),loads=json::array(),sensors=json::array();
    const auto solid=[&](Id id,const std::string& name,bool example,double thick,double density,Point pos) {
        const auto code=std::format("MK-{:03}",id);
        json row={{"bom_id",code},{"part_number",code},{"category","加工件"},{"name",name},{"is_example",example}};
        json body=row;
        row["planned_qty"]=1;
        items.push_back(std::move(row));
        body["id"]=part_id(id);
        body["density_kg_m3"]=density;
        body["density_source"]=example?"示例输入":"造物台输入";
        body["thickness_mm"]=thick;
        body["pose"]={{"position_mm",location(pos,id?0:-12)},{"rotation_xyz_deg",{0,0,0}}};
        return body;
    };
    // Use an XZ section for the board so its extruded thickness spans Y.
    // The physical front of the plate is at Z=-10, behind all moving parts.
    auto base=solid(0,"固定底板",sample,half_y*2,2700,{});
    base["workplane"]={{"preset","xz"},{"origin_mm",{0,0,0}}};
    base["profile"]={{"type","polygon"},{"points_mm",{{-half_x,-2},{half_x,-2},{half_x,2},{-half_x,2}}}};
    base["collision_shape"]="none";
    parts.push_back(std::move(base));
    for (const auto& p:pieces) {
        auto b=solid(p.id,p.name,p.sample,p.thickness,p.density,p.pos);
        if (p.shape==Shape::disk) {
            b["profile"]={{"type","circle"},{"center_mm",{0,0}},{"radius_mm",p.width/2}};
            b["collision_shape"]="cylinder";
        } else {
            const double x=p.width*.5,y=p.height*.5;
            b["outline_mm"]={{-x,-y},{x,-y},{x,y},{-x,y}};
            b["cuts_mm"]=json::array();
            b["collision_shape"]="box";
        }
        parts.push_back(std::move(b));
        sensors.push_back({{"id",std::format("touch-{}",p.id)},{"type","force_torque"},{"part_id",part_id(p.id)},
                           {"threshold",.001},{"trigger","gte"}});
        if (!p.joint) continue;
        const bool swivel=p.mount==Mount::pivot;
        const auto j=joint_id(p.joint);
        json joint={{"id",j},{"part_a_id",part_id(0)},{"part_b_id",part_id(p.id)},
            {"type",swivel?"revolute":p.mount==Mount::guide?"prismatic":"fixed"},
            {"local_anchor_a_mm",location(p.pos+p.pin,12)},{"local_anchor_b_mm",location(p.pin)}};
        if (p.mobile()) joint["axis"]=swivel?location({},1):location(unit(p.axis));
        if (p.stops) joint["limits_mm"]={p.low,p.high};
        const auto& h=p.hold;
        if (h.mode!=Hold::none) {
            auto& r=joint["retainer"];
            r={{"mode",h.mode==Hold::ratchet?"ratchet":h.mode==Hold::latch?"latch":"one_way"},{"direction",h.direction}};
            if (h.mode==Hold::ratchet) r[swivel?"pitch_deg":"pitch_mm"]=h.interval;
            if (h.mode==Hold::latch) r[swivel?"catch_deg":"catch_mm"]=h.interval;
            if (h.release_ms) r["release_ms"]=h.release_ms;
            if (h.source) {
                const auto& source=*find(h.source);
                r["release_on"]={{"connection_id",joint_id(source.joint)},
                    {source.mount==Mount::guide?"at_mm":"at_deg",h.trigger}};
            }
        }
        joints.push_back(std::move(joint));
        if (p.power!=0) {
            json d={{"connection_id",j},{"direction",p.power>0?1:-1},{"enabled",true},
                    {"cutoff_time_s",p.cutoff_ms?json(.001*p.cutoff_ms):json(nullptr)}};
            d[swivel?"torque_nm":"force_n"]=std::abs(p.power)*(swivel?.001:1.);
            drives.push_back(std::move(d));
        }
        if (p.mobile() && p.drag>0) {
            json l={{"connection_id",j},{"enabled",true}};
            l[swivel?"damping_nm_s_per_rad":"damping_n_s_per_m"]=p.drag*(swivel?.001:1.);
            loads.push_back(std::move(l));
        }
    }
    for (const auto& s:springs) {
        const auto pos=[](End e){return location(e.local,e.part?0:12);};
        elastic.push_back({{"id",std::format("sp-{}",s.id)},{"type","linear"},
            {"part_a_id",part_id(s.a.part)},{"part_b_id",part_id(s.b.part)},
            {"local_anchor_a_mm",pos(s.a)},{"local_anchor_b_mm",pos(s.b)},
            {"stiffness",s.stiffness},{"rest_length_mm",s.rest},{"damping",s.damping}});
    }
    const json material={{"static_friction",friction},{"sliding_friction",friction},{"restitution",0.0},
        {"source","造物台设定"}};
    json d={{"mode","3d"},{"parts",std::move(parts)},{"frame_part_id",part_id(0)},{"connections",std::move(joints)},
            {"contacts",{{"enabled",true},{"margin_mm",.025},{"default_material",material}}},
            {"springs",std::move(elastic)},{"sensors",std::move(sensors)},
            {"bom",{{"version","MK-1"},{"items",std::move(items)}}}};
    const auto attach=[&](json& all,const char* one,const char* many) {
        if (all.empty()) return;
        d[one]=all.front();
        if (all.size()>1) {all.erase(all.begin());d[many]=std::move(all);}
    };
    attach(drives,"drive","drives");
    attach(loads,"load","loads");
    // Goal deliberately excluded. It is a read-only projection on the completed frames.
    return {{"design",std::move(d)},{"simulation",{{"solver","chrono_bb"},{"gravity_m_s2",{0,-gravity,0}},
        {"step_us",250},{"steps",duration_ms*4}}}};
}

world::View Plan::compile() const {
    const auto doc=input();
    return world::prepare_assembly_view(doc.at("design"),doc);
}

json Plan::document() const {
    validate();
    json rows=json::array(),spr=json::array();
    int version=1;
    const auto& seq=goal.sequence;
    const bool v5=!question.empty() || seq.stroke.id || goal.ceiling.id ||
        std::ranges::any_of(pieces,[](const auto& b){return b.finish!=Finish::normal;});
    for (const auto& p:pieces) {
        rows.push_back({{"id",p.id},{"name",p.name},{"shape",int(p.shape)},{"mount",int(p.mount)},
            {"joint",p.joint},{"center_mm",xy(p.pos)},{"pin_mm",xy(p.pin)},{"size_mm",{p.width,p.height,p.thickness}},
            {"density",p.density},{"axis_deg",p.axis},{"drive",p.power},{"drag",p.drag},{"cutoff_ms",p.cutoff_ms},
            {"stops",p.stops},{"limits_mm",{p.low,p.high}},{"example",p.sample}});
        if (p.finish!=Finish::normal) rows.back()["finish"]=int(p.finish);
        const auto& h=p.hold;
        if (h.mode!=Hold::none) {
            version=2;
            rows.back()["retainer"]={{"mode",int(h.mode)},{"forward",h.direction==1},{"interval",h.interval},
                {"release_ms",h.release_ms},{"source",h.source},{"trigger",h.trigger}};
        }
    }
    const auto anchor=[](End end){return json::array({end.part,xy(end.local)});};
    for (const auto& s:springs)
        spr.push_back({{"id",s.id},{"a",anchor(s.a)},{"b",anchor(s.b)},{"k",s.stiffness},{"c",s.damping},{"rest_mm",s.rest}});
    json target={{"part",goal.id},{"angle_deg",goal.angle},{"travel_mm",goal.travel}};
    if (goal.tail_ms || goal.count!=1) {
        version=2;
        target["tail_ms"]=goal.tail_ms;
        target["count"]=goal.count;
    }
    json doc={{"format","genesis.maker"},{"version",version},{"next",next},{"example",sample},{"duration_ms",duration_ms},
        {"friction",friction},{"gravity",gravity},{"pieces",rows},{"springs",spr},
        {"goal",target}};
    if (!groups.empty() || !title.empty() || goal.off.drive || v5) {
        doc["version"]=3;
        doc["title"]=title;
        doc["groups"]=json::array();
        for (const auto& g:groups)
            doc["groups"].push_back({{"id",g.id},{"name",g.name},{"inlet",g.inlet},{"outlet",g.outlet},{"members",g.members}});
    }
    if (goal.off.drive) {
        doc["version"]=4;
        doc["goal"]["power_off"]={{"drive",goal.off.drive},{"watch",goal.off.watch},{"max_mm",goal.off.limit_mm}};
    }
    if (v5) {
        doc["version"]=5;
        if (!question.empty()) doc["question"]=question;
        if (goal.ceiling.id) doc["goal"]["ceiling"]=marker(goal.ceiling);
        if (seq.stroke.id) {
            auto& row=doc["goal"]["sequence"];
            row={{"stroke",marker(seq.stroke)},{"ordinal",seq.ordinal},{"timing",int(seq.timing)},
                 {"moment",int(seq.moment)},{"action",seq.action.id}};
            if (seq.moment==Moment::crossing) row["action"]=marker(seq.action);
            if (seq.partner) row["partner"]=seq.partner;
        }
    }
    return doc;
}

Plan Plan::read(const json& doc) {
    if (doc.at("format")!="genesis.maker" || number(doc.at("version"))>5)
        throw std::invalid_argument("这不是受支持的造物台作品。");
    Plan out;
    out.sample=doc.at("example").get<bool>();
    out.next=number(doc.at("next"));
    out.duration_ms=number(doc.at("duration_ms"));
    out.friction=doc.at("friction").get<double>();
    out.gravity=doc.at("gravity").get<double>();
    if (doc.contains("question")) out.question=doc.at("question").get<std::string>();
    if (number(doc.at("version"))>=3) {
        out.title=doc.at("title").get<std::string>();
        if (doc.at("groups").size()>max_parts) throw std::invalid_argument("组件过多。");
        for (const auto& group:doc.at("groups")) {
            Group g{number(group.at("id")),group.at("name").get<std::string>(),number(group.at("inlet")),number(group.at("outlet")),{}};
            if (group.at("members").size()>max_parts) throw std::invalid_argument("组件内零件过多。");
            for (const auto& id:group.at("members")) g.members.push_back(number(id));
            out.groups.push_back(std::move(g));
        }
    }
    const auto& g=doc.at("goal");
    out.goal={number(g.at("part")),g.at("angle_deg").get<double>(),g.at("travel_mm").get<double>()};
    if (g.contains("tail_ms")) {out.goal.tail_ms=number(g.at("tail_ms"));out.goal.count=number(g.at("count"));}
    if (g.contains("power_off")) {
        const auto& off=g.at("power_off");
        out.goal.off={number(off.at("drive")),number(off.at("watch")),off.at("max_mm").get<double>()};
    }
    if (g.contains("ceiling")) out.goal.ceiling=read_line(g.at("ceiling"));
    if (g.contains("sequence")) {
        const auto& row=g.at("sequence");
        auto& s=out.goal.sequence;
        s.stroke=read_line(row.at("stroke"));
        s.ordinal=number(row.at("ordinal"));
        s.timing=Timing(number(row.at("timing")));
        s.moment=Moment(number(row.at("moment")));
        s.action=s.moment==Moment::crossing?read_line(row.at("action")):Line{number(row.at("action"))};
        if (row.contains("partner")) s.partner=number(row.at("partner"));
    }
    if (doc.at("pieces").size()>max_parts || doc.at("springs").size()>max_springs)
        throw std::invalid_argument("作品超过造物台容量。");
    for (const auto& item:doc.at("pieces")) {
        Piece p;
        p.id=number(item.at("id")); p.joint=number(item.at("joint"));
        p.shape=Shape(number(item.at("shape"))); p.mount=Mount(number(item.at("mount")));
        p.name=item.at("name").get<std::string>(); p.sample=item.at("example").get<bool>();
        if (item.contains("finish")) p.finish=Finish(number(item.at("finish")));
        p.pos=point2(item.at("center_mm")); p.pin=point2(item.at("pin_mm"));
        const auto& size=item.at("size_mm");
        p.width=size.at(0).get<double>(); p.height=size.at(1).get<double>(); p.thickness=size.at(2).get<double>();
        p.density=item.at("density").get<double>(); p.axis=item.at("axis_deg").get<double>();
        p.power=item.at("drive").get<double>(); p.drag=item.at("drag").get<double>();
        p.cutoff_ms=number(item.at("cutoff_ms")); p.stops=item.at("stops").get<bool>();
        p.low=item.at("limits_mm").at(0).get<double>(); p.high=item.at("limits_mm").at(1).get<double>();
        if (item.contains("retainer")) {
            const auto& h=item.at("retainer");
            p.hold={Hold(number(h.at("mode"))),h.at("forward").get<bool>()?1:-1,h.at("interval").get<double>(),
                number(h.at("release_ms")),number(h.at("source")),h.at("trigger").get<double>()};
        }
        out.pieces.push_back(std::move(p));
    }
    const auto end=[](const json& a){return End{number(a.at(0)),point2(a.at(1))};};
    for (const auto& item:doc.at("springs"))
        out.springs.push_back({number(item.at("id")),end(item.at("a")),end(item.at("b")),
            item.at("rest_mm").get<double>(),item.at("k").get<double>(),item.at("c").get<double>()});
    if (out.document()!=doc) throw std::invalid_argument("存在多余、失效或格式不符的字段，原作已保留。");
    return out;
}
json Module::document() const {
    validate();
    return {{"format","genesis.maker-module"},{"version",1},{"name",name},{"inlet",inlet},{"outlet",outlet},
        {"layout",layout.document()}};
}
Module Module::read(const json& doc) {
    if (doc.at("format")!="genesis.maker-module" || number(doc.at("version"))!=1)
        throw std::invalid_argument("组件格式或版本不受支持。");
    Module m{doc.at("name").get<std::string>(),number(doc.at("inlet")),number(doc.at("outlet")),Plan::read(doc.at("layout"))};
    if (m.document()!=doc) throw std::invalid_argument("组件中有无法识别的字段。");
    return m;
}
void store_document(const std::filesystem::path& file,const json& doc) {
    world::save_json_document_atomic(file,doc);
}
json open_document(const std::filesystem::path& file) {
    return world::parse_strict_json(world::read_document(file));
}
} // namespace genesis::maker
