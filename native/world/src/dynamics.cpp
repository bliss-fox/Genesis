#include "world.hpp"

#include <chrono/physics/ChBody.h>
#include <chrono/physics/ChLinkLock.h>
#include <chrono/physics/ChSystemNSC.h>
#include <chrono/solver/ChDirectSolverLS.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <stdexcept>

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

}  // namespace world
