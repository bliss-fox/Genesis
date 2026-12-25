#include "world.hpp"

#include <chrono/physics/ChBody.h>
#include <chrono/physics/ChLinkLock.h>
#include <chrono/physics/ChLinkMate.h>
#include <chrono/physics/ChLoad.h>
#include <chrono/physics/ChLoadContainer.h>
#include <chrono/physics/ChSystemNSC.h>
#include <chrono/solver/ChDirectSolverLS.h>
#include <chrono/timestepper/ChTimestepperHHT.h>

#include <Eigen/Dense>
#include <algorithm>
#include <cmath>
#include <memory>
#include <numbers>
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

// Evaluate finite drive torque along the canonical revolute joint axis (part_a -> part_b).
// Never prescribes angle, velocity or output trajectory; pure applied torque only.
double eval_drive_torque_nm(const std::optional<DriveSpec>& drive, double time_s) {
    if (!drive || !drive->enabled || drive->torque_nm == 0.0) return 0.0;
    if (drive->cutoff_time_s.has_value()) {
        const double tc = *drive->cutoff_time_s;
        if (tc <= 0.0) return 0.0;
        if (time_s > tc + 1e-12) return 0.0;
    }
    return static_cast<double>(drive->direction) * drive->torque_nm;
}

// Grounded revolute joint finite-torque + linear viscous damper load (one side fixed frame).
// sign = +1 if active body is part_b (reaction on fixed part_a); -1 if active body is part_a.
class PlanarJointTorqueSingle final : public ChLoadCustom {
  public:
    PlanarJointTorqueSingle(std::shared_ptr<ChBody> active_body,
                            const ChVector3d& axis_world,
                            double body_sign,
                            std::optional<DriveSpec> drive,
                            double damping_nm_s_per_rad)
        : ChLoadCustom(active_body),
          m_body(std::move(active_body)),
          m_axis_world(axis_world),
          m_sign(body_sign),
          m_drive(std::move(drive)),
          m_damping(damping_nm_s_per_rad) {}

    ChLoadBase* Clone() const override { return new PlanarJointTorqueSingle(*this); }

    bool IsStiff() override { return m_damping > 0.0; }

    void ComputeQ(ChState* state_x, ChStateDelta* state_w) override {
        load_Q.setZero();
        if (!m_body->Variables().IsActive()) return;
        ChQuaterniond q = m_body->GetRot();
        ChVector3d w_loc = m_body->GetAngVelLocal();
        if (state_x && state_x->size() >= 7) {
            q = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
        }
        if (state_w && state_w->size() >= 6) {
            w_loc = ChVector3d((*state_w)(3), (*state_w)(4), (*state_w)(5));
        }
        const ChVector3d u_loc = q.RotateBack(m_axis_world);
        const double tau_drive = eval_drive_torque_nm(m_drive, GetChTime());
        const double w_along = u_loc.Dot(w_loc);
        const double tau_body = m_sign * tau_drive - m_damping * w_along;
        load_Q.segment(3, 3) = (tau_body * u_loc).eigen();
    }

    void ComputeJacobian(ChState* state_x, ChStateDelta* /*state_w*/) override {
        if (!m_jacobians) return;
        m_jacobians->K.setZero();
        m_jacobians->R.setZero();
        m_jacobians->M.setZero();
        if (m_damping <= 0.0 || !m_body->Variables().IsActive()) return;
        ChQuaterniond q = m_body->GetRot();
        if (state_x && state_x->size() >= 7) {
            q = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
        }
        const Eigen::Vector3d u = q.RotateBack(m_axis_world).eigen();
        m_jacobians->R.block<3, 3>(3, 3) = m_damping * (u * u.transpose());
    }

  private:
    std::shared_ptr<ChBody> m_body;
    ChVector3d m_axis_world;
    double m_sign;
    std::optional<DriveSpec> m_drive;
    double m_damping;
};

// Floating revolute joint finite-torque + linear viscous damper load (both part_a & part_b moving).
// Action-reaction torque pair strictly satisfying Newton's 3rd law: -tau on part_a, +tau on part_b.
class PlanarJointTorquePair final : public ChLoadCustomMultiple {
  public:
    PlanarJointTorquePair(std::shared_ptr<ChBody> body_a,
                          std::shared_ptr<ChBody> body_b,
                          const ChVector3d& axis_world,
                          std::optional<DriveSpec> drive,
                          double damping_nm_s_per_rad)
        : ChLoadCustomMultiple(body_a, body_b),
          m_body_a(std::move(body_a)),
          m_body_b(std::move(body_b)),
          m_axis_world(axis_world),
          m_drive(std::move(drive)),
          m_damping(damping_nm_s_per_rad) {}

    ChLoadBase* Clone() const override { return new PlanarJointTorquePair(*this); }

    bool IsStiff() override { return m_damping > 0.0; }

    void ComputeQ(ChState* state_x, ChStateDelta* state_w) override {
        load_Q.setZero();
        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        ChVector3d wa_loc = m_body_a->GetAngVelLocal();
        ChVector3d wb_loc = m_body_b->GetAngVelLocal();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        if (state_w && state_w->size() >= 12) {
            wa_loc = ChVector3d((*state_w)(3), (*state_w)(4), (*state_w)(5));
            wb_loc = ChVector3d((*state_w)(9), (*state_w)(10), (*state_w)(11));
        }
        const ChVector3d ua_loc = qa.RotateBack(m_axis_world);
        const ChVector3d ub_loc = qb.RotateBack(m_axis_world);
        const double w_rel = ub_loc.Dot(wb_loc) - ua_loc.Dot(wa_loc);
        const double tau_drive = eval_drive_torque_nm(m_drive, GetChTime());
        const double tau_joint = tau_drive - m_damping * w_rel;
        load_Q.segment(3, 3) = (-tau_joint * ua_loc).eigen();
        load_Q.segment(9, 3) = (tau_joint * ub_loc).eigen();
    }

    void ComputeJacobian(ChState* state_x, ChStateDelta* /*state_w*/) override {
        if (!m_jacobians) return;
        m_jacobians->K.setZero();
        m_jacobians->R.setZero();
        m_jacobians->M.setZero();
        if (m_damping <= 0.0) return;
        ChQuaterniond qa = m_body_a->GetRot();
        ChQuaterniond qb = m_body_b->GetRot();
        if (state_x && state_x->size() >= 14) {
            qa = ChQuaterniond((*state_x)(3), (*state_x)(4), (*state_x)(5), (*state_x)(6));
            qb = ChQuaterniond((*state_x)(10), (*state_x)(11), (*state_x)(12), (*state_x)(13));
        }
        const Eigen::Vector3d ua = qa.RotateBack(m_axis_world).eigen();
        const Eigen::Vector3d ub = qb.RotateBack(m_axis_world).eigen();
        m_jacobians->R.block<3, 3>(3, 3) = m_damping * (ua * ua.transpose());
        m_jacobians->R.block<3, 3>(3, 9) = -m_damping * (ua * ub.transpose());
        m_jacobians->R.block<3, 3>(9, 3) = -m_damping * (ub * ua.transpose());
        m_jacobians->R.block<3, 3>(9, 9) = m_damping * (ub * ub.transpose());
    }

  private:
    std::shared_ptr<ChBody> m_body_a;
    std::shared_ptr<ChBody> m_body_b;
    ChVector3d m_axis_world;
    std::optional<DriveSpec> m_drive;
    double m_damping;
};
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
    const std::optional<DriveSpec>& drive,
    const std::optional<LoadSpec>& load,
    const Simulation& simulation,
    std::vector<AssemblySnapshot>& snapshots,
    std::stop_token stop,
    const std::function<void(const AssemblySnapshot&)>& on_step) {
    if (bodies.empty()) throw std::invalid_argument("assembly simulation requires at least one body");
    for (const auto& b : bodies) {
        if (part_is_nonplanar_3d(b.part)) {
            throw std::invalid_argument(
                "planar Chrono dynamics does not support 3D out-of-plane part pose or tilted workplane (" +
                b.part.id + "); 3D unconstrained dynamics is scheduled for Stage 2");
        }
    }
    if (simulation.gravity_m_s2[2] != 0.0) {
        throw std::invalid_argument("planar multi-body dynamics rejects non-zero gravity Z component");
    }

    std::unordered_map<std::string, std::size_t> conn_index;
    conn_index.reserve(connections.size());
    for (std::size_t k = 0; k < connections.size(); ++k) {
        conn_index.emplace(connections[k].id, k);
    }

    auto validate_joint_ref = [&](const std::string& cid, const char* role) -> std::size_t {
        const auto it = conn_index.find(cid);
        if (it == conn_index.end()) {
            throw std::invalid_argument(std::string(role) + " references unknown connection: " + cid);
        }
        const auto& c = connections[it->second];
        if (c.status != ConnectionStatus::valid) {
            throw std::invalid_argument(std::string(role) + " references invalid connection: " + cid);
        }
        if (c.type != ConnectionType::revolute) {
            throw std::invalid_argument(std::string(role) + " requires a revolute connection (got fixed): " + cid);
        }
        return it->second;
    };

    std::optional<std::size_t> drive_conn_idx;
    if (drive.has_value()) {
        if (!std::isfinite(drive->torque_nm) || drive->torque_nm < 0.0 || drive->torque_nm > max_drive_torque_nm) {
            throw std::invalid_argument("drive.torque_nm out of valid finite range");
        }
        if (drive->direction != 1 && drive->direction != -1) {
            throw std::invalid_argument("drive.direction must be +1 or -1");
        }
        if (drive->cutoff_time_s.has_value() &&
            (!std::isfinite(*drive->cutoff_time_s) || *drive->cutoff_time_s < 0.0 ||
             *drive->cutoff_time_s > max_cutoff_time_s)) {
            throw std::invalid_argument("drive.cutoff_time_s out of valid finite range");
        }
        drive_conn_idx = validate_joint_ref(drive->connection_id, "drive");
    }

    std::optional<std::size_t> load_conn_idx;
    if (load.has_value()) {
        if (!std::isfinite(load->damping_nm_s_per_rad) || load->damping_nm_s_per_rad < 0.0 ||
            load->damping_nm_s_per_rad > max_load_damping_nm_s_per_rad) {
            throw std::invalid_argument("load.damping_nm_s_per_rad out of valid finite range");
        }
        load_conn_idx = validate_joint_ref(load->connection_id, "load");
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

    // Attach finite-torque drive and viscous damper load elements via ChLoadContainer.
    // Zero prescribed angle/velocity motors; pure generalized forces with exact damping Jacobian.
    auto load_container = std::make_shared<ChLoadContainer>();
    bool has_any_load_elem = false;
    auto attach_joint_load = [&](std::size_t cidx, std::optional<DriveSpec> j_drive, double j_damping) {
        if (!j_drive.has_value() && j_damping <= 0.0) return;
        const auto& conn = connections[cidx];
        const auto ia = body_index.at(conn.part_a_id);
        const auto ib = body_index.at(conn.part_b_id);
        const bool fixed_a = bodies[ia].fixed;
        const bool fixed_b = bodies[ib].fixed;
        if (fixed_a && fixed_b) {
            throw std::invalid_argument("cannot apply torque or damping between two fixed bodies on " + conn.id);
        }
        const ChVector3d axis_w = vector3(conn.axis);
        if (fixed_a) {
            load_container->Add(std::make_shared<PlanarJointTorqueSingle>(
                ch_bodies[ib], axis_w, +1.0, std::move(j_drive), j_damping));
        } else if (fixed_b) {
            load_container->Add(std::make_shared<PlanarJointTorqueSingle>(
                ch_bodies[ia], axis_w, -1.0, std::move(j_drive), j_damping));
        } else {
            load_container->Add(std::make_shared<PlanarJointTorquePair>(
                ch_bodies[ia], ch_bodies[ib], axis_w, std::move(j_drive), j_damping));
        }
        has_any_load_elem = true;
    };

    const bool same_drive_load_joint =
        drive_conn_idx.has_value() && load_conn_idx.has_value() && (*drive_conn_idx == *load_conn_idx);
    const double eff_damping = (load.has_value() && load->enabled) ? load->damping_nm_s_per_rad : 0.0;
    if (same_drive_load_joint) {
        attach_joint_load(*drive_conn_idx, drive, eff_damping);
    } else {
        if (drive_conn_idx.has_value()) {
            attach_joint_load(*drive_conn_idx, drive, 0.0);
        }
        if (load_conn_idx.has_value() && eff_damping > 0.0) {
            attach_joint_load(*load_conn_idx, std::nullopt, eff_damping);
        }
    }
    if (has_any_load_elem) {
        system.Add(load_container);
    }

    // Prepare exact body inertia matrices & initial world COMs for live telemetry & energy accounting.
    std::vector<Eigen::Matrix3d> body_inertias(bodies.size());
    std::vector<Eigen::Vector3d> body_com0_m(bodies.size());
    for (std::size_t i = 0; i < bodies.size(); ++i) {
        for (int r = 0; r < 3; ++r) {
            body_inertias[i](r, 0) = bodies[i].props.inertia_kg_m2[r][0];
            body_inertias[i](r, 1) = bodies[i].props.inertia_kg_m2[r][1];
            body_inertias[i](r, 2) = bodies[i].props.inertia_kg_m2[r][2];
        }
        body_com0_m[i] = Eigen::Vector3d(
            init_coms_sim[i].x() + system_origin_mm[0] * 1e-3,
            init_coms_sim[i].y() + system_origin_mm[1] * 1e-3,
            init_coms_sim[i].z() + system_origin_mm[2] * 1e-3);
    }
    const Eigen::Vector3d g_vec(simulation.gravity_m_s2[0], simulation.gravity_m_s2[1], simulation.gravity_m_s2[2]);
    std::vector<double> unwrapped_rad(bodies.size(), 0.0);
    double prev_time_s = 0.0;
    double prev_drive_w = 0.0;
    double prev_p_load = 0.0;
    double cum_w_in = 0.0;
    double cum_w_load = 0.0;
    bool has_prev_step = false;
    const double dt = simulation.step_ns * 1e-9;
    constexpr double rad_to_deg = 180.0 / std::numbers::pi;
    constexpr double rad_s_to_rpm = 30.0 / std::numbers::pi;

    auto observe_all = [&](std::int64_t time_ns) -> AssemblySnapshot {
        AssemblySnapshot snap{};
        snap.time_ns = time_ns;
        snap.bodies.reserve(bodies.size());
        auto finite = [](double x) { return std::isfinite(x); };
        double kinetic_j = 0.0;
        double potential_j = 0.0;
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
            const double twist = 2.0 * std::atan2(q.e3(), q.e0());
            unwrapped_rad[i] += std::remainder(twist - unwrapped_rad[i], 2.0 * std::numbers::pi);
            if (!bodies[i].fixed) {
                const double m = bodies[i].props.mass_kg;
                const Eigen::Vector3d vv(bs.velocity_m_s[0], bs.velocity_m_s[1], bs.velocity_m_s[2]);
                const Eigen::Vector3d ww(bs.omega_body_rad_s[0], bs.omega_body_rad_s[1], bs.omega_body_rad_s[2]);
                const Eigen::Vector3d com(bs.com_m[0], bs.com_m[1], bs.com_m[2]);
                kinetic_j += 0.5 * (m * vv.squaredNorm() + ww.dot(body_inertias[i] * ww));
                potential_j += -m * g_vec.dot(com - body_com0_m[i]);
            }
            snap.bodies.push_back(std::move(bs));
        }

        const double time_s = time_ns * 1e-9;
        auto joint_kin = [&](std::size_t cidx) -> std::pair<double, double> {
            const auto& conn = connections[cidx];
            const auto ia = body_index.at(conn.part_a_id);
            const auto ib = body_index.at(conn.part_b_id);
            const double sz = conn.axis[2] >= 0.0 ? 1.0 : -1.0;
            const double th_rel_rad = sz * (unwrapped_rad[ib] - unwrapped_rad[ia]);
            const ChVector3d axis_w = vector3(conn.axis);
            const double w_rel = (ch_bodies[ib]->GetAngVelParent() - ch_bodies[ia]->GetAngVelParent()).Dot(axis_w);
            return {th_rel_rad, w_rel};
        };

        if (drive_conn_idx.has_value()) {
            const auto [th_rad, w_rel] = joint_kin(*drive_conn_idx);
            const double tau = eval_drive_torque_nm(drive, time_s);
            const double p_in = tau * w_rel;
            if (has_prev_step) {
                cum_w_in += integrate_drive_step_work_j(drive, prev_time_s, prev_drive_w, time_s, w_rel);
            }
            prev_drive_w = w_rel;
            JointPowerSnapshot js{};
            js.connection_id = drive->connection_id;
            js.angle_deg = th_rad * rad_to_deg;
            js.omega_rad_s = w_rel;
            js.rpm = w_rel * rad_s_to_rpm;
            js.actual_torque_nm = tau;
            js.power_w = p_in;
            js.cumulative_work_j = cum_w_in;
            if (!finite(js.angle_deg) || !finite(js.omega_rad_s) || !finite(js.actual_torque_nm) ||
                !finite(js.power_w) || !finite(js.cumulative_work_j)) {
                throw std::runtime_error("non-finite drive telemetry");
            }
            snap.drive = js;
        }
        if (load_conn_idx.has_value()) {
            const auto [th_rad, w_rel] = joint_kin(*load_conn_idx);
            const double tau_load = -eff_damping * w_rel;
            const double p_load = eff_damping * w_rel * w_rel;
            if (has_prev_step) {
                cum_w_load += 0.5 * (prev_p_load + p_load) * dt;
            }
            prev_p_load = p_load;
            JointPowerSnapshot js{};
            js.connection_id = load->connection_id;
            js.angle_deg = th_rad * rad_to_deg;
            js.omega_rad_s = w_rel;
            js.rpm = w_rel * rad_s_to_rpm;
            js.actual_torque_nm = tau_load;
            js.power_w = p_load;
            js.cumulative_work_j = cum_w_load;
            if (!finite(js.angle_deg) || !finite(js.omega_rad_s) || !finite(js.actual_torque_nm) ||
                !finite(js.power_w) || !finite(js.cumulative_work_j)) {
                throw std::runtime_error("non-finite load telemetry");
            }
            snap.load = js;
        }
        prev_time_s = time_s;
        has_prev_step = true;
        snap.kinetic_energy_j = kinetic_j;
        snap.potential_energy_j = potential_j;
        snap.energy_residual_j = (kinetic_j + potential_j + cum_w_load) - cum_w_in;
        if (!finite(snap.kinetic_energy_j) || !finite(snap.potential_energy_j) || !finite(snap.energy_residual_j)) {
            throw std::runtime_error("non-finite assembly energy snapshot");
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
