#pragma once

#include "world.hpp"
#include <chrono/physics/ChLink.h>
#include <chrono/solver/ChConstraintTwoBodies.h>
#include <chrono/solver/ChSystemDescriptor.h>
#include <algorithm>
#include <cmath>
#include <numbers>

namespace world {
// Scalar constraint on an existing grounded joint. At each committed sample
// the pawl advances monotonically or captures the observed position. The NSC
// solver computes the next impulse together with joint and contact impulses.
// No auxiliary inertia, body pose writes or kinematic motor.
class RetainerLink final : public chrono::ChLink {
    using Vector = chrono::ChVector3d;
    using Values = chrono::ChVectorDynamic<>;
    chrono::ChConstraintTwoBodies row;
    const RetainerSpec spec;
    const bool linear;
    const bool latch;
    const double scale;
    const Vector axis;
    const Vector anchor;
    const double origin;
    double gap{}, reaction{}, stop{};
    int teeth{};
    bool engaged{}, released{};

    void load_row() {
        // Link body 1 is the moving B. Chrono expresses translational
        // velocities in world coordinates and angular velocities locally.
        const auto u = axis * static_cast<double>(spec.direction);
        auto b = row.Get_Cq_a();
        auto a = row.Get_Cq_b();
        a.setZero();
        b.setZero();
        const auto local = m_body1->TransformDirectionParentToLocal(u);
        const auto angular = linear ? chrono::Vcross(anchor, local) : local;
        for (int i = 0; i < 3; ++i) {
            if (linear) b(i) = u[i];
            b(3+i) = angular[i];
            a((linear ? 0 : 3)+i) = -u[i];
        }
    }

public:
    RetainerLink(const Connection& c, chrono::ChBodyFrame* fixed, chrono::ChBodyFrame* moving,
                 const Vector& axis_world, const Vector& anchor_b, double initial)
        : spec(*c.retainer), linear(c.type == ConnectionType::prismatic), latch(spec.mode == "latch"),
          scale(linear ? 1000.0 : 180.0/std::numbers::pi), axis(axis_world), anchor(anchor_b), origin(initial) {
        m_body1 = moving;
        m_body2 = fixed;
        row.SetVariables(&moving->Variables(), &fixed->Variables());
        row.SetMode(latch ? chrono::ChConstraint::Mode::LOCK : chrono::ChConstraint::Mode::UNILATERAL);
        SetValid(true);
        SetDisabled(true);
    }

    RetainerLink* Clone() const override { return new RetainerLink(*this); }
    chrono::ChFramed GetFrame1Rel() const override { return chrono::ChFramed(anchor); }
    chrono::ChFramed GetFrame2Rel() const override { return {}; }
    unsigned GetNumConstraintsBilateral() override { return latch ? 1u : 0u; }
    unsigned GetNumConstraintsUnilateral() override { return latch ? 0u : 1u; }

    RetainerFrame sample(const std::string& id, double coordinate, std::int64_t time_ns, double trigger) {
        const double q = time_ns == 0 ? 0.0 : (coordinate-origin)*scale;
        const double advance = spec.direction*q;
        const double effort = IsActive() ? spec.direction*reaction : 0;
        if (!std::isfinite(q) || !std::isfinite(effort) || !std::isfinite(trigger))
            throw std::runtime_error("non-finite retainer reading on " + id);
        if ((spec.release_ms && time_ns >= spec.release_ms*1'000'000LL) ||
            (!spec.release_joint.empty() && (spec.release_at > 0 ? trigger >= spec.release_at : trigger <= spec.release_at)))
            released = true;
        if (!released) {
            if (latch) {
                if (!engaged && (spec.interval == 0 || advance >= spec.interval)) {
                    engaged = true;
                    stop = advance;
                }
            } else {
                engaged = true;
                if (spec.mode == "ratchet") {
                    const double crossed = std::floor(std::max(0.0, advance)/spec.interval);
                    if (crossed > 1'000'000) throw std::runtime_error("ratchet travel exceeds one million teeth on " + id);
                    teeth = std::max(teeth, static_cast<int>(crossed));
                    stop = teeth*spec.interval;
                } else stop = std::max(stop, advance);
            }
        }
        gap = (advance-stop)/scale;
        SetDisabled(!engaged || released);
        if (IsActive()) load_row();
        return {id, released ? "released" : engaged ? "engaged" : "waiting", linear, teeth,
                q, spec.direction*stop, effort};
    }

    void IntStateGatherReactions(unsigned i, Values& l) override { l(i) = reaction; }
    void IntStateScatterReactions(unsigned i, const Values& l) override { reaction = l(i); }
    void IntLoadResidual_CqL(unsigned i, Values& r, const Values& l, double c) override {
        row.AddJacobianTransposedTimesScalarInto(r, l(i)*c);
    }
    void IntLoadConstraint_C(unsigned i, Values& rhs, double c, bool clamp, double bound) override {
        double value = gap*c;
        if (clamp) value = latch ? std::clamp(value, -bound, bound) : std::max(value, -bound);
        rhs(i) += value;
    }
    void IntToDescriptor(unsigned, const chrono::ChStateDelta&, const Values&, unsigned i,
                         const Values& l, const Values& rhs) override {
        row.SetLagrangeMultiplier(l(i));
        row.SetRightHandSide(rhs(i));
    }
    void IntFromDescriptor(unsigned, chrono::ChStateDelta&, unsigned i, Values& l) override {
        l(i) = row.GetLagrangeMultiplier();
    }
    void InjectConstraints(chrono::ChSystemDescriptor& desc) override {
        if (IsActive()) desc.InsertConstraint(&row);
    }
    void ConstraintsFetch_react(double factor) override { reaction = row.GetLagrangeMultiplier()*factor; }
};
} // namespace world
