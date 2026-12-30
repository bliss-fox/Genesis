#include "studio.hpp"
#include <cmath>
#include <iostream>
#include <numbers>

namespace {
using namespace genesis::ui;
using nlohmann::json;
void require(bool ok,const char* why) {
    if (!ok) throw std::runtime_error(why);
}
template<class F> void invalid(F f) {
    try { f(); } catch (const std::exception&) { return; }
    throw std::runtime_error("bad wing mount accepted");
}

void test_recipe() {
    for (int variant:{0,1,2}) {
        auto p=bird_preset(variant);
        const auto original=p;
        for (int direction=0;direction<360;++direction) {
            p.pair.origin={0,-int(std::lround(40.*std::sin(direction*std::numbers::pi/180.)))};
            p.pair.wheels.at(1).direction=direction;
            p.pair.wheels.at(1).tooth=direction%32;
            const auto mount=p.mount();
            const auto& a=mount.sides.at(0);
            const auto& b=mount.sides.at(1);
            require(std::abs(a.tip[0]+b.tip[0])+std::abs(a.tip[1]-b.tip[1])<1e-7,"wing rest chirality");
            require(std::abs(std::hypot(a.elbow[0]-a.crank[0],a.elbow[1]-a.crank[1])-70)<1e-8,
                "pin/reach mismatch");
        }
        const BirdDrawing drawing(p);
        std::array<int,7> counts{};
        for (const auto& loop:drawing.loops) {
            require(loop.cut==(counts.at(loop.part)>0),"unlabelled hole or double outside");
            ++counts.at(loop.part);
            if (loop.part<5 || loop.cut) continue;
            const auto& side=drawing.mount.sides.at(loop.part-5);
            bool has_tip=false;
            for (const auto& v:loop.points)
                if (std::hypot(v[0]-side.tip[0],v[1]-side.tip[1])<1e-9) has_tip=true;
            require(has_tip && loop.z==BirdPlan::wing_z,"input outline omitted a wingtip or layer");
        }
        require(counts==std::array{7,9,9,4,4,6,6},"lost an input hole or slot");
        const BirdRecipe saved{p,103};
        const auto good=saved.document();
        require(BirdRecipe::read(good)==saved,"wing recipe round trip");
        for (const auto& bad:{json(7900),json(11000.0),json(11001),json(12250),json(-1)}) {
            auto record=good;
            record["eccentric_um"]=bad;
            invalid([&]{(void)BirdRecipe::read(record);});
        }
        for (const auto& key:{"step_us","version","sample"}) {
            auto record=good;
            record[key]=0xffffffffffffffffULL;
            invalid([&]{(void)BirdRecipe::read(record);});
        }
        auto record=good;
        require(record["version"]==1 && !record.contains("tip_x_mm"),"legacy wing encoding changed");
        record["version"]=2;
        for (const auto& width:{json(137),json(172),json(184.0),json(207)}) {
            record["tip_x_mm"]=width;
            invalid([&]{(void)BirdRecipe::read(record);});
        }
        record["tip_x_mm"]=184;
        require(BirdRecipe::read(record).plan.tip_x_mm==184,"custom tip lost");
        record=good;
        record["pair"]["sample"]=55;
        record["pair"]["step_us"]=400;
        invalid([&]{(void)BirdRecipe::read(record);});
        p=original;
        p.pair.wheels[1].teeth=31;
        invalid([&]{(void)p.input();});
        p=original;
        p.pair.brake=-1;
        invalid([&]{(void)p.input();});
        p.pair=train_preset(3);
        invalid([&]{(void)p.input();});
    }
    // Drag B across every phase and angle seam. A full orbit means two
    // turns of B and zero relative motion of either drilled hole in stock.
    for (int tooth=0;tooth<32;++tooth) {
        auto p=bird_preset(2);
        p.pair.origin={0,0};
        p.pair.wheels[1].tooth=tooth;
        const int drilled=p.mount().drill_index;
        for (int angle=1;angle<=360;++angle) {
            p.pair.origin[1]=-int(std::lround(40.*std::sin(angle*std::numbers::pi/180.)));
            p.pair.turn(1,angle);
            require(p.mount().drill_index==drilled,"bore crossed a phase seam");
        }
    }
    std::stop_source stop;
    stop.request_stop();
    StudioJob cancelled{};
    run_bird(cancelled,bird_preset(),stop.get_token());
    require(!cancelled.result && !cancelled.rest.load(),"cancelled trial got poses");
}

void record(const BirdPlan& plan) {
    std::cout<<"START "<<plan.throw_um<<' '<<plan.pair.torque_mnm<<std::endl;
    StudioJob job{};
    run_bird(job,plan,{});
    const auto& result=*job.result;
    const auto& r=*result.bird;
    const auto& run=result.run;
    require(!run.frames.empty() && run.frames.size()==r.data.size() && r.low!=r.high,"missing motion");
    require(r.symmetry_mm<1e-4 && r.closure_mm<1e-4 && r.phase_error_deg<1e-4,"joint or mirror drift");
    const auto& design=run.report.at("input").at("design");
    const auto& parts=design.at("parts");
    const auto& topo=run.report.at("topology");
    require(parts.size()==7 && topo.at("jacobian_rank")==34 && topo.at("instantaneous_dof")==2,
        "wing topology changed");
    require(parts.at(1).at("features").size()==8 && parts.at(2).at("features")==parts.at(1).at("features"),
        "wheels use different holes");
    require(design.at("bom").at("items").size()==5 && parts.at(1).at("part_number")!="GT-Z32",
        "drilled pair counted as undrilled");
    for (const auto& part:parts) require(part.at("is_example")==plan.pair.example,"wrong BOM provenance");
    const auto source=plan.pair.input().at("design").at("parts");
    const auto beta=plan.pair.wheels.at(1).direction;
    auto corrupt=r.data.at(13);
    for (int side:{0,1}) {
        const auto& gear=parts.at(1+side);
        const auto& blank=source.at(1+side);
        require(blank.at("profile")==gear.at("profile") && blank.at("features").size()==7,
            "changed gear profile");
        for (size_t k=0;k<7;++k) require(blank.at("features").at(k)==gear.at("features").at(k),
            "changed original holes");
        const auto yaw=[](const json& body) {return body.at("pose").at("rotation_xyz_deg").at(2).get<double>();};
        require(std::abs(std::remainder(yaw(gear)+beta-yaw(blank),360.))<1e-8,"reindexed a web");
        corrupt.wing_deg[side]+=side?360.:-360.;
        require(corrupt.wing_error_deg(r.mount,side)>359.999,"sensor wrapped by a full turn");
    }
    json points=json::array();
    for (int time:{0,2000,12000,36000,80000,180000,400000,800000,1200000,1600000}) {
        const auto k=time/job.step_us;
        const auto& f=run.frames.at(k);
        const auto& s=r.data.at(k);
        json centres=json::array();
        for (const auto& pose:f.poses) centres.push_back(pose.com_m);
        points.push_back({{"us",f.time_us},{"rpm",s.rpm},{"angle",f.input_deg},{"wing",s.wing_deg},
            {"tips",s.tips},{"elbows",s.elbows},{"pins",s.cranks},{"com_m",std::move(centres)},
            {"input_j",f.input_j},{"load_j",f.absorbed_j}});
    }
    const auto& native=run.report.at("parts_geometry");
    json rigid=json::array();
    for (const auto& part:native) rigid.push_back({{"com",part.at("com_m")},{"mass",part.at("mass_kg")},
        {"izz",part.at("inertia_kg_m2").at(2).at(2)}});
    const json series{{"recipe",BirdRecipe{plan}.document()},{"geometry",std::move(rigid)},{"parts",parts},
        {"samples",std::move(points)},{"sweep",r.sweep()},{"turns",r.turns}};
    std::cout<<"WINGS "<<series.dump()<<std::endl;
    std::cout<<"MEASURED "<<r.turns<<' '<<r.sweep()<<' '<<r.closure_mm<<' '<<r.symmetry_mm<<' '
        <<r.phase_error_deg<<' '<<r.residual_j<<std::endl;
}
} // namespace

void bird_test() {
    test_recipe();
    record(bird_preset());
    auto slow=bird_preset(1);
    slow.pair.example=false;
    slow.pair.torque_mnm=-12;
    slow.pair.damping_mnms=14;
    slow.pair.origin={22,-15};
    slow.pair.turn(1,111);
    slow.pair.wheels.at(1).tooth=19;
    slow.pair.power(1);
    record(slow);
    auto fast=bird_preset(2);
    fast.pair.torque_mnm=120;
    fast.pair.damping_mnms=3;
    record(fast);
    // Smallest web clearance. Moving the motor and reversing its sign
    // must reproduce all six poses and both energies at matching times.
    auto edge=fast;
    edge.pair.origin={0,0};
    edge.pair.wheels.at(1).direction=165;
    edge.pair.wheels.at(1).tooth=3;
    edge.pair.damping_mnms=6;
    edge.pair.torque_mnm=108;
    require(edge.mount().drill_index==945+2880,"missing closest web");
    require(edge.step_us()==400,"18 rad/s boundary changed");
    record(edge);
    edge.pair.power(1);
    edge.pair.torque_mnm=-108;
    record(edge);
    edge.pair.torque_mnm=-109;
    require(edge.step_us()==200,"above 18 rad/s needs smaller steps");
    record(edge);

    for (int length:{BirdPlan::min_tip,BirdPlan::max_tip}) {
        auto shaped=bird_preset();
        shaped.tip_x_mm=length;
        const auto r=shaped.mount(),reference=bird_preset().mount();
        for (int i:{0,1}) {
            require(r.sides[i].elbow==reference.sides[i].elbow &&
                r.sides[i].shoulder==reference.sides[i].shoulder &&
                r.sides[i].crank==reference.sides[i].crank && r.sides[i].tip!=reference.sides[i].tip,
                "sizing the feathers moved a pin");
        }
        record(shaped);
    }
    // Keep the full throw while checking the heaviest wing at both clocks.
    fast.tip_x_mm=BirdPlan::max_tip;
    require(fast.step_us()==100,"heavy wing at speed requires 100 us");
    auto test=fast;
    test.pair.torque_mnm=24*test.pair.damping_mnms;
    require(test.step_us()==200,"24 rad/s boundary changed");
    ++test.pair.torque_mnm;
    require(test.step_us()==100,"heavy wing clock skipped");
    const BirdRecipe last{test,BirdPlan::duration_us/test.step_us()};
    require(BirdRecipe::read(last.document())==last,"high-speed sample lost");
    record(fast);
    edge.tip_x_mm=BirdPlan::max_tip;
    edge.pair.power(0);
    edge.pair.torque_mnm=108;
    record(edge);
}
