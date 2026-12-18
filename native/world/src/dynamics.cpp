#include "world.hpp"

#include <chrono/physics/ChBody.h>
#include <chrono/physics/ChLinkLock.h>
#include <chrono/physics/ChLinkMate.h>
#include <chrono/physics/ChSystemNSC.h>
#include <chrono/solver/ChDirectSolverLS.h>
#include <chrono/timestepper/ChTimestepperHHT.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>
#include <unordered_map>

namespace world {
namespace {
using namespace chrono;

// Chrono 10's step return code alone does not propagate every linear solve
// failure. Surface factorization and solve failures before committing a frame.
class CheckedQR final : public ChSolverSparseQR {
  public:
    bool Setup(ChSystemDescriptor& system, bool analyze) override {
        if (!ChSolverSparseQR::Setup(system, analyze))
            throw std::runtime_error("Chrono SparseQR factorization failed");
        return true;
    }

    double Solve(ChSystemDescriptor& system) override {
        if (!ChSolverSparseQR::Solve(system))
            throw std::runtime_error("Chrono SparseQR solve failed");
        // A rank-deficient QR can return success with an inconsistent solution.
        const double residual = (A() * x() - b()).stableNorm();
        const double scale = b().stableNorm();
        if (!std::isfinite(residual) || !std::isfinite(scale) || residual > 1e-8 * scale)
            throw std::runtime_error("Chrono SparseQR residual exceeds 1e-8 of the RHS norm");
        return 1;
    }
};

// Multi-body CheckedQR: handles converged near-zero Newton RHS cleanly while
// still rejecting any rank-deficient or inconsistent solve above 1e-12 / 1e-8*||b||.
class CheckedQRMulti final : public ChSolverSparseQR {
  public:
    bool Setup(ChSystemDescriptor& system, bool analyze) override {
        if (!ChSolverSparseQR::Setup(system, analyze))
            throw std::runtime_error("Chrono SparseQR factorization failed (multi-body)");
        return true;
    }

    double Solve(ChSystemDescriptor& system) override {
        if (!ChSolverSparseQR::Solve(system))
            throw std::runtime_error("Chrono SparseQR solve failed (multi-body)");
        const double residual = (A() * x() - b()).stableNorm();
        const double scale = b().stableNorm();
        const double limit = std::max(1e-12, 1e-8 * scale);
        if (!std::isfinite(residual) || !std::isfinite(scale) || residual > limit)
            throw std::runtime_error("Chrono SparseQR residual exceeds tolerance (multi-body)");
        return 1;
    }
};

ChVector3d vector3(const Vec3& v) {
    return {v[0], v[1], v[2]};
}

Snapshot observe(const ChBody& body, const ChVector3d& axis, std::int64_t time_ns) {
    const auto& p = body.GetPos();
    const auto& q = body.GetRot();
    const auto& v = body.GetPosDt();
    const auto w = body.GetAngVelParent();
    const auto local = body.GetAngVelLocal();
    Snapshot frame{time_ns, {p.x(), p.y(), p.z()}, {q.e0(), q.e1(), q.e2(), q.e3()},
                   {v.x(), v.y(), v.z()}, w.Dot(axis), {local.x(), local.y(), local.z()}};
    auto finite = [](double x) { return std::isfinite(x); };
    if (!std::ranges::all_of(frame.com_m, finite) || !std::ranges::all_of(frame.rotation_wxyz, finite)
        || !std::ranges::all_of(frame.velocity_m_s, finite) || !finite(frame.omega_rad_s)
        || !std::ranges::all_of(frame.omega_body_rad_s, finite))
        throw std::runtime_error("Chrono returned a non-finite state");
    return frame;
}
}  // namespace

void release(const MassProperties& props, const Hinge& hinge, const Simulation& simulation,
             std::vector<Snapshot>& snapshots, std::stop_token stop,
             const std::function<void(const Snapshot&)>& on_step) {
    ChSystemNSC system;
    system.SetNumThreads(1, 1, 1);
    auto solver = std::make_shared<CheckedQR>();
    system.SetSolver(solver);
    system.SetTimestepperType(ChTimestepper::Type::EULER_IMPLICIT_LINEARIZED);
    system.SetGravitationalAcceleration(vector3(simulation.gravity_m_s2));

    auto ground = std::make_shared<ChBody>();
    ground->SetFixed(true);
    system.AddBody(ground);

    auto body = std::make_shared<ChBody>();
    body->SetPos(vector3(props.com_m));
    body->SetMass(props.mass_kg);
    const auto& I = props.inertia_kg_m2;
    body->SetInertiaXX({I[0][0], I[1][1], I[2][2]});
    body->SetInertiaXY({I[0][1], I[0][2], I[1][2]});
    system.AddBody(body);

    const auto axis = vector3(hinge.axis);
    ChMatrix33<> basis;
    basis.SetFromAxisZ(axis);
    auto pin = std::make_shared<ChLinkLockRevolute>();
    pin->Initialize(body, ground, ChFramed(vector3(hinge.pivot_m), basis.GetQuaternion()));
    system.AddLink(pin);

    // Half-step verification can require a fractional microsecond.
    const double dt = simulation.step_ns * 1e-9;
    snapshots.push_back(observe(*body, axis, 0));
    if (stop.stop_requested()) throw Cancelled{};
    if (on_step) on_step(snapshots.back());
    for (int i = 1; i <= simulation.steps; ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto before = solver->GetNumSolveCalls();
        const double start = system.GetChTime();
        if (!system.DoStepDynamics(dt) || solver->GetNumSolveCalls() == before)
            throw std::runtime_error("Chrono step failed or skipped SparseQR");
        // Check each increment to half a nanosecond. Chrono sums floating
        // seconds, so its cumulative value is not the source of tick times.
        const auto time_ns = i * simulation.step_ns;
        const double end = system.GetChTime();
        if (!std::isfinite(end) || std::abs((end - start) * 1e9 - simulation.step_ns) >= 0.5)
            throw std::runtime_error("Chrono simulation clock mismatch");
        snapshots.push_back(observe(*body, axis, time_ns));
        if (on_step) on_step(snapshots.back());
    }
}

void release_assembly(
    const std::vector<AssemblyBodyInput>& bodies,
    const std::vector<Connection>& connections,
    const Simulation& simulation,
    std::vector<AssemblySnapshot>& snapshots,
    std::stop_token stop,
    const std::function<void(const AssemblySnapshot&)>& on_step) {
    if (bodies.empty()) throw std::invalid_argument("assembly simulation requires at least one body");
    if (simulation.gravity_m_s2[2] != 0.0) {
        throw std::invalid_argument("M2.5 planar multi-body dynamics rejects non-zero gravity Z component");
    }

    ChSystemNSC system;
    system.SetNumThreads(1, 1, 1);
    auto solver = std::make_shared<CheckedQRMulti>();
    system.SetSolver(solver);
    system.SetTimestepperType(ChTimestepper::Type::HHT);
    auto hht = std::dynamic_pointer_cast<ChTimestepperHHT>(system.GetTimestepper());
    if (!hht) throw std::runtime_error("Chrono failed to initialize HHT timestepper");
    // HHT operates in acceleration/force residual units: Qc = C / (beta * h^2).
    // At h = 125 us, 1 ULP in position (~1e-16 m) produces Qc ~ 3e-8 m/s^2,
    // so abstol = 1e-6 m/s^2 gives sub-picometer constraint accuracy while
    // staying comfortably above double-precision ULP stalls.
    hht->SetAlpha(-0.05);
    hht->SetMaxIters(12);
    hht->SetAbsTolerances(1e-6, 1e-6);
    hht->SetRelTolerance(1e-7);
    hht->SetJacobianUpdateMethod(ChTimestepperImplicit::JacobianUpdate::EVERY_ITERATION);
    hht->SetStepControl(false);
    hht->AcceptTerminatedStep(false);
    system.SetGravitationalAcceleration(vector3(simulation.gravity_m_s2));

    // Shared shifted origin preserves precision under large world translations.
    Vec3 system_origin_mm = bodies.front().props.origin_mm;
    for (const auto& b : bodies) {
        if (b.fixed) {
            system_origin_mm = b.props.origin_mm;
            break;
        }
    }

    auto ground = std::make_shared<ChBody>();
    ground->SetFixed(true);
    system.AddBody(ground);

    std::vector<std::shared_ptr<ChBody>> ch_bodies;
    std::vector<ChVector3d> init_coms_sim;
    std::unordered_map<std::string, std::size_t> body_index;
    ch_bodies.reserve(bodies.size());
    init_coms_sim.reserve(bodies.size());

    for (std::size_t i = 0; i < bodies.size(); ++i) {
        const auto& spec = bodies[i];
        auto body = std::make_shared<ChBody>();
        const ChVector3d com_sim{
            spec.props.com_m[0] + (spec.props.origin_mm[0] - system_origin_mm[0]) * 1e-3,
            spec.props.com_m[1] + (spec.props.origin_mm[1] - system_origin_mm[1]) * 1e-3,
            spec.props.com_m[2] + (spec.props.origin_mm[2] - system_origin_mm[2]) * 1e-3
        };
        body->SetPos(com_sim);
        body->SetRot(QUNIT);
        body->SetMass(spec.props.mass_kg);
        const auto& I = spec.props.inertia_kg_m2;
        body->SetInertiaXX({I[0][0], I[1][1], I[2][2]});
        body->SetInertiaXY({I[0][1], I[0][2], I[1][2]});
        if (spec.fixed) {
            body->SetFixed(true);
        }
        system.AddBody(body);
        if (!spec.fixed) {
            // Exact planar guide (z, rx, ry locked to XY plane; x, y, rz free).
            auto guide = std::make_shared<ChLinkMateGeneric>(false, false, true, true, true, false);
            guide->Initialize(body, ground, ChFramed(com_sim, QUNIT));
            system.AddLink(guide);
        }
        body_index.emplace(spec.part.id, i);
        ch_bodies.push_back(std::move(body));
        init_coms_sim.push_back(com_sim);
    }

    for (const auto& conn : connections) {
        if (conn.status != ConnectionStatus::valid) {
            throw std::invalid_argument("cannot simulate assembly with invalid connection: " + conn.id);
        }
        const auto ia = body_index.at(conn.part_a_id);
        const auto ib = body_index.at(conn.part_b_id);
        const Vec3 wa_mm = pose_local_to_world_mm(bodies[ia].part.pose, conn.local_anchor_a_mm);
        const Vec3 wb_mm = pose_local_to_world_mm(bodies[ib].part.pose, conn.local_anchor_b_mm);
        const ChVector3d wa_sim{
            (wa_mm[0] - system_origin_mm[0]) * 1e-3,
            (wa_mm[1] - system_origin_mm[1]) * 1e-3,
            (wa_mm[2] - system_origin_mm[2]) * 1e-3
        };
        const ChVector3d wb_sim{
            (wb_mm[0] - system_origin_mm[0]) * 1e-3,
            (wb_mm[1] - system_origin_mm[1]) * 1e-3,
            (wb_mm[2] - system_origin_mm[2]) * 1e-3
        };
        const ChVector3d ra_rel = wa_sim - init_coms_sim[ia];
        const ChVector3d rb_rel = wb_sim - init_coms_sim[ib];

        std::shared_ptr<ChLinkMateGeneric> link;
        if (conn.type == ConnectionType::fixed) {
            // Planar weld: locks relative X, Y, and Rz (z, rx, ry already locked by planar guides).
            link = std::make_shared<ChLinkMateGeneric>(true, true, false, false, false, true);
        } else {
            // Planar revolute pin: locks relative X, Y (allows free rotation about Z).
            link = std::make_shared<ChLinkMateGeneric>(true, true, false, false, false, false);
        }
        link->Initialize(ch_bodies[ia], ch_bodies[ib], /*pos_are_relative=*/true,
                         ChFramed(ra_rel, QUNIT), ChFramed(rb_rel, QUNIT));
        system.AddLink(link);
    }

    auto observe_all = [&](std::int64_t time_ns) -> AssemblySnapshot {
        AssemblySnapshot snap{};
        snap.time_ns = time_ns;
        snap.bodies.reserve(bodies.size());
        auto finite = [](double x) { return std::isfinite(x); };
        for (std::size_t i = 0; i < bodies.size(); ++i) {
            const auto& body = *ch_bodies[i];
            const auto& p = body.GetPos();
            const auto& q = body.GetRot();
            const auto& v = body.GetPosDt();
            const auto local_w = body.GetAngVelLocal();
            AssemblyBodySnapshot bs{
                bodies[i].part.id,
                {p.x() + system_origin_mm[0] * 1e-3,
                 p.y() + system_origin_mm[1] * 1e-3,
                 p.z() + system_origin_mm[2] * 1e-3},
                {q.e0(), q.e1(), q.e2(), q.e3()},
                {v.x(), v.y(), v.z()},
                {local_w.x(), local_w.y(), local_w.z()}
            };
            if (!std::ranges::all_of(bs.com_m, finite) ||
                !std::ranges::all_of(bs.rotation_wxyz, finite) ||
                !std::ranges::all_of(bs.velocity_m_s, finite) ||
                !std::ranges::all_of(bs.omega_body_rad_s, finite)) {
                throw std::runtime_error("Chrono returned a non-finite multi-body state for " + bs.part_id);
            }
            snap.bodies.push_back(std::move(bs));
        }
        return snap;
    };

    // Compute exact consistent initial accelerations A(0) and constraint reactions L(0)
    // at rest (V(0) = 0) without perturbing initial positions X(0) or velocities V(0),
    // so HHT achieves true 2nd-order O(h^2) accuracy starting from step 1.
    system.Setup();
    system.Update(UpdateFlags::UPDATE_ALL);
    system.DescriptorPrepareInject();
    {
        ChState X0;
        ChStateDelta V0, A0;
        system.StateSetup(X0, V0, A0);
        X0.setZero(system.GetNumCoordsPosLevel(), &system);
        V0.setZero(system.GetNumCoordsVelLevel(), &system);
        A0.setZero(system.GetNumCoordsVelLevel(), &system);
        double T0 = 0.0;
        system.StateGather(X0, V0, T0);
        ChVectorDynamic<> R0(system.GetNumCoordsVelLevel());
        ChVectorDynamic<> Qc0(system.GetNumConstraints());
        ChVectorDynamic<> L0(system.GetNumConstraints());
        R0.setZero();
        Qc0.setZero();
        L0.setZero();
        system.LoadResidual_F(R0, 1.0);
        system.StateSolveCorrection(A0, L0, R0, Qc0, 1.0, 0.0, 0.0, X0, V0, T0,
                                    false, UpdateFlags::UPDATE_ALL_NO_VISUAL, true, true);
        system.StateScatterAcceleration(A0);
        system.StateScatterReactions(L0);
    }

    const double dt = simulation.step_ns * 1e-9;
    snapshots.reserve(static_cast<std::size_t>(simulation.steps) + 1);
    snapshots.push_back(observe_all(0));
    if (stop.stop_requested()) throw Cancelled{};
    if (on_step) on_step(snapshots.back());

    for (int i = 1; i <= simulation.steps; ++i) {
        if (stop.stop_requested()) throw Cancelled{};
        const auto before = solver->GetNumSolveCalls();
        const double start = system.GetChTime();
        if (!system.DoStepDynamics(dt) || solver->GetNumSolveCalls() == before)
            throw std::runtime_error("Chrono multi-body step failed or skipped SparseQR");
        const auto time_ns = i * simulation.step_ns;
        const double end = system.GetChTime();
        if (!std::isfinite(end) || std::abs((end - start) * 1e9 - simulation.step_ns) >= 0.5)
            throw std::runtime_error("Chrono multi-body simulation clock mismatch");
        snapshots.push_back(observe_all(time_ns));
        if (on_step) on_step(snapshots.back());
    }
}

}  // namespace world
