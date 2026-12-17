"""Offline protocol checks using a non-default step and no packaged client."""
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
from audit_m22 import SIMULATION, audit_history, hash_text
from replay_m22_runs import explicit_history


def wire(obj):
    return json.dumps(obj, separators=(",", ":"))


def sequence(rows):
    return [dict(row, event_number=i, wall_ms=i) for i, row in enumerate(rows, 1)]


def sample(folder, *, count=6, revoked=False, completed=False, shown=True):
    """The job can publish five states, show four, and stop after computing six."""
    dt = 375
    pose = dict(com_m=[0., 0., 0.], rotation_wxyz=[1., 0., 0., 0.])
    geometry = dict(revision=1, com_m=pose["com_m"])
    part = dict(id="p")
    hinge = dict(id="h", pivot_mm=[0, 1, 0])
    design = dict(part=part, hinge=hinge)
    simulation = dict(step_us=dt, steps=5)
    inp = dict(design=design, simulation=simulation)
    fingerprints = dict(design_fingerprint=hash_text(wire(design)), simulation_fingerprint=hash_text(wire(simulation)),
                        experiment_fingerprint=hash_text(wire(inp)))
    key = hash_text(wire([part, geometry, [], []]))
    mesh = dict(vertices_mm=[], indices=[], geometry_key=key)
    view = dict(**inp, **fingerprints, revision=1, geometry=geometry, frame="world_xy_midplane_z0")
    doc = dict(**view, sample_mode=True, state="hinged", work_id="work-55-1", geometry_key=key, geometry_revision=1)
    snaps = [dict(pose, time_us=i*dt, omega_rad_s=0., velocity_m_s=[0.]*3, omega_body_rad_s=[0.]*3)
             for i in range(count)]
    status = "completed" if completed else "cancelled"
    clock = dict(actual_step_us=dt, requested_step_us=dt)
    rec = dict(view, clock=clock, status=status, snapshots=snaps)
    if completed:
        clock["end_us"] = snaps[-1]["time_us"]
    else:
        rec["last_valid_snapshot"] = snaps[-1]
    verdict = dict(evaluation="not_checked" if completed else "incomplete",
                   trajectory="passed" if completed else "incomplete")
    diagnostic = "" if completed else "experiment cancelled"
    report = dict(records=[rec], diagnostic=diagnostic,
                  **{k: dict(status=v, revision=1) for k, v in verdict.items()})
    for name, data in (("input", inp), ("design-r1", doc), ("view", dict(view, state="hinged", mesh=mesh)),
                       ("run-1", report)):
        (folder / (name + ".json")).write_text(wire(data), encoding="utf-8")

    idle = dict(revision=1, generation=0, run=0)
    active = dict(idle, run=1, generation=1)
    rest = dict(idle, generation=2)
    close = dict(idle, generation=3)
    ref = dict(work_id=doc["work_id"], run_id="55-1-1")
    source = dict(part_id="p", geometry_key=key, geometry_revision=1, experiment_fingerprint=fingerprints["experiment_fingerprint"])
    shape = dict(pose, part_id="p", hinge_id="h", pivot_mm=[0., 1., 0.],
                 geometry_revision=1, geometry_key=key, design_state="hinged")
    rows = [dict(idle, event="ready", sample_mode=True, session="55-1", work_id=doc["work_id"],
                 input_error="", design_state="hinged"),
            dict(active, event="start", source="Chrono", **ref, **source, hinge_id="h", pivot_mm=[0., 1., 0.],
                 design_fingerprint=fingerprints["design_fingerprint"], simulation_fingerprint=fingerprints["simulation_fingerprint"])]
    if shown:
        rows.append(dict(active, event="present", state="running", evaluation="incomplete", trajectory="incomplete",
                         time_us=dt*3, published=5, skipped=2, done=False, primary_finished=False, **shape))
    rows.append(dict(active, event="release", reason="space", done=False,
                     time_us=dt*3 if shown else 0, skipped=2 if shown else 0))
    if revoked:
        rows.append(dict(rest, event="result_revoke", reason="focus", result_run=1, result_generation=1))
    rows.extend([dict(rest, event="result", result_revision=1, result_run=1, result_generation=1,
                      **ref, **{"result_"+k: v for k, v in source.items()}, applied=not revoked,
                      **({"reason": "focus"} if revoked else {}), status=status, diagnostic=diagnostic, **verdict),
                 dict(rest, event="present", state="design" if revoked else status,
                      time_us=0, published=0, skipped=0, primary_finished=False, done=False, **shape, **verdict),
                 dict(close, event="closing_begin"), dict(close, event="close")])
    return sequence(rows)


@pytest.mark.parametrize("count,shown", [(1, False), (5, True), (6, True)])
def test_legal_cancellation(tmp_path, count, shown):
    rows = sample(tmp_path, count=count, shown=shown)
    assert len(explicit_history(tmp_path, rows, rows[0])) == 1


@pytest.mark.parametrize("count", [2, 3, 4])
def test_published_or_displayed_beyond_cancelled_prefix(tmp_path, count):
    rows = sample(tmp_path, count=count)
    with pytest.raises(ValueError, match=r"55-1-1.*event 3.*published.*expected.*actual"):
        explicit_history(tmp_path, rows, rows[0])


def test_viewer_audit_rejects_published_but_absent_frame(tmp_path):
    from check_viewer import match_report

    rows = sample(tmp_path, count=4)
    partial = json.loads((tmp_path / "run-1.json").read_bytes())
    other = tmp_path / "full"
    other.mkdir()
    sample(other, completed=True)
    full = json.loads((other / "run-1.json").read_bytes())
    for report in (full, partial):
        report["records"][0]["backend"] = "Chrono"
    with pytest.raises(ValueError, match=r"event 3.*published"):
        match_report(partial, full, [rows[2]])


@pytest.mark.parametrize("target,field,value", [
    ("active", "time_us", 375000), ("active", "time_us", 1126),
    ("active", "geometry_revision", 2), ("active", "rotation_wxyz", [True, 0., 0., 0.]),
    ("active", "com_m", [0., 0., 1.e-14]), ("active", "published", True),
    ("active", "skipped", 1), ("release", "time_us", 375000),
    ("revoked", "trajectory", "passed"), ("completed", "trajectory", "failed"),
    ("idle", "time_us", 375), ("idle", "rotation_wxyz", [0., 1., 0., 0.]),
])
def test_display_evidence(tmp_path, target, field, value):
    rows = sample(tmp_path, revoked=target == "revoked", completed=target == "completed")
    explicit_history(tmp_path, rows, rows[0])
    index = {"active": 2, "release": 3}.get(target, -3)
    rows[index][field] = value
    with pytest.raises(ValueError, match=rf"event {rows[index]['event_number']}.*{field}"):
        explicit_history(tmp_path, rows, rows[0])


@pytest.mark.parametrize("field", ["job_generation", "base_revision"])
def test_build_delivery_must_match_submission_even_without_a_run(tmp_path, field):
    doc = dict(work_id="work-55-1", sample_mode=False, state="empty", revision=1, design={}, simulation=SIMULATION)
    (tmp_path / "design-r1.json").write_text(wire(doc))
    base = dict(run=0, revision=1, generation=0)
    job = dict(base, job_id=1, draft_id=1)
    rows = sequence([dict(base, event="ready", session="55-1", work_id=doc["work_id"], sample_mode=False, design_state="empty"),
                     dict(job, event="build_begin", part_id="p"),
                     dict(job, event="build_delivery", base_revision=1, job_generation=0, candidate_ready=False, part_id="p"),
                     dict(job, event="build_result", applied=False, reason="failed", diagnostic="failed"),
                     dict(base, event="closing_begin", generation=1), dict(base, event="close", generation=1)])

    def audit():
        (tmp_path / "events.jsonl").write_text("\n".join(map(wire, rows)))
        return audit_history(tmp_path, allow_edits=True)

    assert audit() == []
    rows[2][field] += 1
    with pytest.raises(ValueError, match=rf"event 3.*{field}"):
        audit()
