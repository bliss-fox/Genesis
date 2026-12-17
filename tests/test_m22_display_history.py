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


def sample(folder, *, count=None, dt=375, steps=5, revoked=False, completed=False, shown=True):
    """The job can publish five states, show four, and stop after computing six."""
    if count is None:
        count = steps + 1
    pose = dict(com_m=[0., 0., 0.], rotation_wxyz=[1., 0., 0., 0.])
    geometry = dict(revision=1, com_m=pose["com_m"])
    part = dict(id="p")
    hinge = dict(id="h", pivot_mm=[0, 1, 0])
    design = dict(part=part, hinge=hinge)
    simulation = dict(step_us=dt, steps=steps)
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
        show_idx = min(3, max(0, steps - 2)) if steps >= 2 else 0
        show_pub = steps if steps >= 1 else 0
        show_skip = max(0, show_idx - 1)
        rows.append(dict(active, event="present", state="running", evaluation="incomplete", trajectory="incomplete",
                         time_us=dt*show_idx, published=show_pub, skipped=show_skip, done=False, primary_finished=False, **shape))
    rows.append(dict(active, event="release", reason="space", done=False,
                     time_us=(dt*show_idx if shown else 0), skipped=(show_skip if shown else 0)))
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


@pytest.mark.parametrize("index,field", [(3, "done"), (2, "done"), (2, "primary_finished")])
def test_cancelled_before_stop(tmp_path, index, field):
    rows = sample(tmp_path, count=5)
    rows[index][field] = True
    if field == "done":
        rows[3]["done"] = True  # Monotone even when the active presentation was already done.
    with pytest.raises(ValueError, match=rf"55-1-1.*event {index+1}.*{field}.*cancelled"):
        explicit_history(tmp_path, rows, rows[0])


def test_cancelled_result_requires_prior_release(tmp_path):
    rows = sample(tmp_path, shown=False)
    release, result = rows[2:4]
    rows[2:4] = [dict(result, run=1, generation=1), dict(release, done=True)]
    with pytest.raises(ValueError, match=r"55-1-1.*event 3.*cancelled.*release"):
        explicit_history(tmp_path, sequence(rows), rows[0])


def test_cancel_during_half_step_validation(tmp_path):
    rows = sample(tmp_path)
    rows[2].update(primary_finished=True, published=6)
    path = tmp_path / "run-1.json"
    report = json.loads(path.read_bytes())
    record, = report["records"]
    record["clock"]["end_us"] = record["snapshots"][-1]["time_us"]
    path.write_text(wire(report))
    assert explicit_history(tmp_path, rows, rows[0])[0][1]["status"] == "cancelled"


def test_computation_failure_can_settle_before_release(tmp_path):
    """Synthetic protocol sample. The failure has only the initial snapshot."""
    ready, start, frame, release, result, idle, closing, close = sample(tmp_path, count=1)
    path = tmp_path / "run-1.json"
    report = json.loads(path.read_bytes())
    status = "computation_failed"
    report["records"][0]["status"] = status
    report["diagnostic"] = "synthetic solver failure"
    path.write_text(wire(report))
    rows = sequence([ready, start, dict(result, status=status, diagnostic=report["diagnostic"], run=1, generation=1),
                     dict(frame, state=status, time_us=0, skipped=0, published=1, primary_finished=True, done=True),
                     dict(release, time_us=0, skipped=0, done=True), dict(idle, state=status), closing, close])
    assert explicit_history(tmp_path, rows, ready)[0][1]["status"] == status


@pytest.mark.parametrize("flag,minimum", [("primary_finished", 5), ("done", 6)])
def test_completion_publication_boundary(tmp_path, flag, minimum):
    from check_viewer import match_report

    rows = sample(tmp_path, completed=True)
    report = json.loads((tmp_path / "run-1.json").read_bytes())
    rows[2].update(published=minimum, **{flag: True})
    rows[3]["done"] = rows[2]["done"]
    # The other flag may still read false. The displayed slot precedes both loads.
    assert explicit_history(tmp_path, rows, rows[0])
    rows[2]["published"] -= 1
    for check in (lambda: explicit_history(tmp_path, rows, rows[0]),
                  lambda: match_report(report, report, [rows[2]])):
        with pytest.raises(ValueError, match=rf"event 3.*{flag}.*published.*{minimum}.*actual {minimum-1}"):
            check()


def test_previous_publication_bound(tmp_path):
    from check_viewer import match_report

    rows = sample(tmp_path, completed=True)
    report = json.loads((tmp_path / "run-1.json").read_bytes())
    first = rows[2]
    empty = dict(first, time_us=0, published=0, skipped=0)
    # Initial unpublished display, repeat, jump, then equality at the prior count minus one.
    intervening = dict(event="assist_invalidate", run=1, revision=1, generation=1)
    rows[2:3] = [empty, dict(empty, published=1), first, intervening, dict(first, time_us=1500, published=6)]
    rows[7]["time_us"] = 1500
    rows = sequence(rows)
    assert explicit_history(tmp_path, rows, rows[0])
    rows[6]["time_us"] = rows[7]["time_us"] = 1125
    shown = [r for r in rows if r["event"] == "present" and r["run"]]
    for check in (lambda: explicit_history(tmp_path, rows, rows[0]),
                  lambda: match_report(report, report, shown)):
        with pytest.raises(ValueError, match=r"event 7.*time_us.*1500.*1125.*event 5.*published=5"):
            check()


def test_late_cancellation_during_next_trial(tmp_path):
    rows = sample(tmp_path)
    ready, start, frame, release, result, idle, closing, close = rows
    (tmp_path / "run-2.json").write_bytes((tmp_path / "run-1.json").read_bytes())
    second = dict(start, run=2, generation=3, run_id="55-1-2")
    late = dict(result, run=2, generation=3, applied=False, reason="stale")
    again = dict(frame, run=2, generation=3, published=2, time_us=0, skipped=0)
    rows = sequence([ready, start, frame, release, second, again, late,
                     dict(again, time_us=375), dict(release, run=2, generation=3, time_us=375, skipped=0),
                     dict(result, result_run=2, run_id=second["run_id"], result_generation=3, generation=4),
                     dict(idle, generation=4), dict(closing, generation=5), dict(close, generation=5)])
    assert len(explicit_history(tmp_path, rows, ready)) == 2
    rows[7]["time_us"] = rows[8]["time_us"] = 0
    with pytest.raises(ValueError, match=r"55-1-2.*event 8.*time_us.*event 6"):
        explicit_history(tmp_path, rows, ready)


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
    release = dict(rows[3], time_us=0, skipped=0, done=True)
    with pytest.raises(ValueError, match=r"55-1-1 event 4.*release.done.*cancelled"):
        match_report(partial, full, [], release=release, session=rows[0]["session"])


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


def _prepare_legacy_case(src, dst, rows, monkeypatch, *, completed=False):
    """Prepare an offline copy of a synthetic sample for check_viewer.audit and recheck_m21c.audit."""
    from copy import deepcopy
    import numpy as np
    import check_viewer
    import recheck_m21c

    dst.mkdir(parents=True, exist_ok=True)
    for name in ("input.json", "design-r1.json", "view.json", "run-1.json"):
        data = json.loads((src / name).read_bytes())
        if name == "view.json":
            data["mesh"]["part_id"] = "p"
        elif name == "run-1.json":
            rec = data["records"][0]
            rec["backend"] = "Chrono"
            if completed:
                rec["initial_alpha_rad_s2"] = 0.0
        (dst / name).write_text(wire(data), encoding="utf-8")

    raw = json.loads((dst / "run-1.json").read_bytes())
    expected = deepcopy(raw)
    if raw["records"][0]["status"] == "cancelled":
        rec = expected["records"][0]
        sim = rec["simulation"]
        dt, steps = sim["step_us"], sim["steps"]
        pose = dict(com_m=[0., 0., 0.], rotation_wxyz=[1., 0., 0., 0.])
        rec["snapshots"] = [dict(pose, time_us=i * dt, omega_rad_s=0., velocity_m_s=[0.] * 3, omega_body_rad_s=[0.] * 3)
                            for i in range(steps + 1)]
        rec["status"] = "completed"
        rec["clock"]["end_us"] = steps * dt
        rec.pop("last_valid_snapshot", None)
        expected["evaluation"]["status"] = "not_checked"
        expected["trajectory"]["status"] = "passed"
        expected["diagnostic"] = ""

    legacy_rows = []
    for row in rows:
        item = dict(row)
        if item["event"] == "ready":
            item.update(api="DX12", wicked="0.72.156", gpu="synthetic", slow_ms=0)
        elif item["event"] == "present":
            item.update(hover="", selected="", width=1440, height=900, dpi=96, target_hz=60)
        legacy_rows.append(item)
    (dst / "events.jsonl").write_text("".join(wire(r) + "\n" for r in legacy_rows), encoding="utf-8")

    bin_dir = dst.parent / "_bin"
    bin_dir.mkdir(exist_ok=True)
    exe = bin_dir / "world_release.exe"
    dll = bin_dir / "world.dll"
    exe.write_bytes(b"stub-cli")
    dll.write_bytes(b"stub-dll")

    monkeypatch.setattr(check_viewer, "reference", lambda _exe, _path: deepcopy(expected))
    monkeypatch.setattr(check_viewer, "check_framing", lambda _row, _view: None)
    monkeypatch.setattr(check_viewer, "projection_errors", lambda _ev, _view, _pose: np.array([0.0, 0.0]))
    monkeypatch.setattr(recheck_m21c, "reference", lambda _exe, _path: deepcopy(expected))
    monkeypatch.setattr(recheck_m21c, "independent_alpha", lambda _data: 0.0)
    return (lambda: check_viewer.audit(dst, exe), lambda: recheck_m21c.audit([dst], exe))


@pytest.mark.parametrize("dt,steps", [(375, 5), (500, 3)])
@pytest.mark.parametrize("entry", ["explicit_history", "match_report", "check_viewer", "recheck_m21c"])
def test_final_slot_requires_primary_finished_across_all_entries(tmp_path, monkeypatch, dt, steps, entry):
    from check_viewer import match_report

    total = steps + 1
    end_us = steps * dt
    src = tmp_path / "src"
    src.mkdir()
    rows = sample(src, dt=dt, steps=steps, completed=True)
    report = json.loads((src / "run-1.json").read_bytes())

    # Legal: non-terminal frame may observe published == N while primary_finished is still False.
    if entry == "explicit_history":
        late_count = [dict(r) for r in rows]
        late_count[2].update(primary_finished=False, published=total)
        assert explicit_history(src, late_count, late_count[0])

    # Legal: terminal frame with primary_finished=True and done=False (half-step still running).
    rows[2].update(time_us=end_us, skipped=steps - 1, published=total, primary_finished=True, done=False)
    rows[3].update(time_us=end_us, skipped=steps - 1)

    def invoke(case_rows, tag):
        if entry == "explicit_history":
            return explicit_history(src, case_rows, case_rows[0])
        if entry == "match_report":
            return match_report(report, report, [case_rows[2]], release=case_rows[3], session="55-1")
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / f"leg-{tag}", case_rows, monkeypatch, completed=True)
        return cv_fn() if entry == "check_viewer" else rc_fn()

    invoke(rows, "ok")

    # Invalid (A): displaying complete final slot while primary_finished=False must be rejected everywhere.
    bad = [dict(r) for r in rows]
    bad[2]["primary_finished"] = False
    with pytest.raises(ValueError, match=r"55-1-1.*event 3.*primary_finished.*True.*False"):
        invoke(bad, "bad")


def test_final_slot_rule_preserves_truncated_and_zero_step_cases(tmp_path):
    # Truncated cancelled prefix displaying its last available snapshot (idx < steps) is NOT the full final slot.
    trunc_dir = tmp_path / "trunc"
    trunc_dir.mkdir()
    rows = sample(trunc_dir, count=4, dt=375, steps=5, completed=False)
    rows[2].update(time_us=3 * 375, published=4, skipped=2, primary_finished=False, done=False)
    rows[3].update(time_us=3 * 375, skipped=2)
    assert explicit_history(trunc_dir, rows, rows[0])[0][1]["status"] == "cancelled"

    # Zero-step run (steps=0, N=1): initial pose time_us=0 must not be mistaken for a read final slot.
    zero_dir = tmp_path / "zero"
    zero_dir.mkdir()
    zrows = sample(zero_dir, count=1, dt=250, steps=0, completed=True)
    zrows[2].update(time_us=0, published=0, skipped=0, primary_finished=False, done=False)
    zrows[3].update(time_us=0, skipped=0)
    assert explicit_history(zero_dir, zrows, zrows[0])[0][1]["status"] == "completed"
    zrows[2]["published"] = 1
    assert explicit_history(zero_dir, zrows, zrows[0])[0][1]["status"] == "completed"


@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_normal_release_cancelled_requires_stopping_state_across_all_entries(tmp_path, monkeypatch, entry):
    src = tmp_path / "src"
    src.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(src, count=4, dt=375, steps=5, completed=False)
    frame = dict(frame, time_us=2 * 375, published=3, skipped=1)
    release = dict(release, time_us=2 * 375, skipped=1, reason="space", done=False)
    waiting = dict(idle, state="stopping", evaluation="incomplete", trajectory="incomplete")
    key_ev = dict(revision=1, generation=2, run=0, event="key_message", message=0x101, vk=32)

    def invoke(case_rows, tag):
        if entry == "explicit_history":
            return explicit_history(src, case_rows, case_rows[0])
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / f"leg-{tag}", case_rows, monkeypatch, completed=False)
        return cv_fn() if entry == "check_viewer" else rc_fn()

    good = sequence([ready, start, frame, release, key_ev, waiting, result, idle, closing, close])
    invoke(good, "ok")

    # Invalid (B): waiting run=0 frame reports state='running' despite space release + cancelled result.
    bad_wait = dict(waiting, state="running")
    bad = sequence([ready, start, frame, release, key_ev, bad_wait, result, idle, closing, close])
    with pytest.raises(ValueError, match=r"event 6.*55-1-1.*state.*stopping.*release event 4.*cancelled.*event 7.*running"):
        invoke(bad, "bad")


def test_normal_release_stopping_boundaries_and_races(tmp_path):
    # Legal race: normal space release reads done=False, but worker finishes as completed.
    race_dir = tmp_path / "race"
    race_dir.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(race_dir, dt=375, steps=5, completed=True)
    for wait_state in ("running", "stopping"):
        wait = dict(idle, state=wait_state, evaluation="incomplete", trajectory="incomplete")
        rows = sequence([ready, start, frame, release, wait, result, idle, closing, close])
        assert explicit_history(race_dir, rows, rows[0])[0][1]["status"] == "completed"
    # Flipping between running and stopping without a state-changing event is still rejected.
    flip = sequence([
        ready, start, frame, release,
        dict(idle, state="running", evaluation="incomplete", trajectory="incomplete"),
        dict(idle, state="stopping", evaluation="incomplete", trajectory="incomplete"),
        result, idle, closing, close,
    ])
    with pytest.raises(ValueError, match=r"event 6.*present\.state"):
        explicit_history(race_dir, flip, flip[0])

    # Revocation after normal space release switches state to 'design' before result.
    rev_dir = tmp_path / "rev"
    rev_dir.mkdir()
    ready, start, frame, release, revoke, result, idle, closing, close = sample(rev_dir, count=4, revoked=True)
    frame = dict(frame, time_us=2 * 375, published=3, skipped=1)
    release = dict(release, time_us=2 * 375, skipped=1)
    wait_stop = dict(idle, state="stopping", evaluation="incomplete", trajectory="incomplete")
    wait_design = dict(idle, state="design", evaluation="incomplete", trajectory="incomplete")
    rows = sequence([ready, start, frame, release, wait_stop, revoke, wait_design, result, idle, closing, close])
    assert explicit_history(rev_dir, rows, rows[0])[0][1]["status"] == "cancelled"

    # Abnormal release (focus) revokes before release and stays 'design', NOT 'stopping'.
    abn_dir = tmp_path / "abn"
    abn_dir.mkdir()
    ready, start, frame, release, revoke, result, idle, closing, close = sample(abn_dir, count=4, revoked=True)
    frame = dict(frame, time_us=2 * 375, published=3, skipped=1)
    abn_revoke = dict(revoke, run=1, generation=1)
    abn_release = dict(release, reason="focus", time_us=2 * 375, skipped=1)
    abn_wait = dict(idle, state="design", evaluation="incomplete", trajectory="incomplete")
    rows = sequence([ready, start, frame, abn_revoke, abn_release, abn_wait, result, idle, closing, close])
    assert explicit_history(abn_dir, rows, rows[0])[0][1]["status"] == "cancelled"
    bad_abn = sequence([ready, start, frame, abn_revoke, abn_release, dict(abn_wait, state="stopping"),
                        result, idle, closing, close])
    with pytest.raises(ValueError, match=r"event 6.*present\.state"):
        explicit_history(abn_dir, bad_abn, bad_abn[0])

    # Late unapplied result from run 1 during run 2's stopping interval must not end run 2's stopping check.
    inter_dir = tmp_path / "inter"
    inter_dir.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(inter_dir, count=4)
    (inter_dir / "run-2.json").write_bytes((inter_dir / "run-1.json").read_bytes())
    frame = dict(frame, time_us=2 * 375, published=3, skipped=1)
    release = dict(release, time_us=2 * 375, skipped=1)
    start2 = dict(start, run=2, generation=3, run_id="55-1-2")
    frame2 = dict(frame, run=2, generation=3)
    release2 = dict(release, run=2, generation=3)
    late1 = dict(result, run=0, generation=4, applied=False, reason="stale")
    wait2 = dict(idle, generation=4, state="stopping", evaluation="incomplete", trajectory="incomplete")
    res2 = dict(result, result_run=2, run_id="55-1-2", result_generation=3, generation=4, applied=True)
    idle2 = dict(idle, generation=4)
    good2 = sequence([ready, start, frame, release, start2, frame2, release2, late1, wait2, res2, idle2,
                      dict(closing, generation=5), dict(close, generation=5)])
    assert len(explicit_history(inter_dir, good2, good2[0])) == 2
    bad2 = sequence([ready, start, frame, release, start2, frame2, release2, late1, dict(wait2, state="running"),
                     res2, idle2, dict(closing, generation=5), dict(close, generation=5)])
    with pytest.raises(ValueError, match=r"event 9.*55-1-2.*state.*stopping.*release event 7.*cancelled.*event 10"):
        explicit_history(inter_dir, bad2, bad2[0])


@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_active_settlement_prevents_flag_regression_across_all_entries(tmp_path, monkeypatch, entry):
    src = tmp_path / "src"
    src.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(src, dt=375, steps=5, completed=True)
    pre_frame = dict(frame, time_us=1875, published=6, skipped=4, primary_finished=True, done=False)
    active_result = dict(result, run=1, generation=1, applied=True)
    post_frame = dict(pre_frame, state="completed", evaluation="not_checked", trajectory="passed",
                      primary_finished=True, done=True)
    post_release = dict(release, time_us=1875, skipped=4, done=True)

    def invoke(case_rows, tag):
        if entry == "explicit_history":
            return explicit_history(src, case_rows, case_rows[0])
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / f"leg-{tag}", case_rows, monkeypatch, completed=True)
        return cv_fn() if entry == "check_viewer" else rc_fn()

    good = sequence([ready, start, pre_frame, active_result, post_frame, post_release, idle, closing, close])
    invoke(good, "ok")

    # Invalid (C): done regresses to False after active run settlement at event 4.
    bad = sequence([ready, start, pre_frame, active_result, dict(post_frame, done=False),
                    post_release, idle, closing, close])
    with pytest.raises(ValueError, match=r"55-1-1.*event 5.*present\.done.*True.*result event 4.*False"):
        invoke(bad, "bad")


def test_active_settlement_failure_and_cross_run_isolation(tmp_path):
    # Computation failure settled while active: primary_finished also cannot regress on subsequent active present.
    fail_dir = tmp_path / "fail"
    fail_dir.mkdir()
    r0, st0, fr0, rel0, res0, id0, cl0, cls0 = sample(fail_dir, count=1)
    rp = fail_dir / "run-1.json"
    rep = json.loads(rp.read_bytes())
    rep["records"][0]["status"] = "computation_failed"
    rep["diagnostic"] = "synthetic solver failure"
    rp.write_text(wire(rep), encoding="utf-8")
    f_res = dict(res0, status="computation_failed", diagnostic="synthetic solver failure", run=1, generation=1)
    f_bad = sequence([r0, st0, f_res,
                      dict(fr0, state="computation_failed", time_us=0, skipped=0, published=1,
                           primary_finished=False, done=True),
                      dict(rel0, time_us=0, skipped=0, done=True), dict(id0, state="computation_failed"), cl0, cls0])
    with pytest.raises(ValueError, match=r"55-1-1.*event 4.*present\.primary_finished.*True.*result event 3.*False"):
        explicit_history(fail_dir, f_bad, f_bad[0])

    # Late result from run 1 arriving during active run 2 must NOT force run 2's done/primary_finished to True.
    bleed_dir = tmp_path / "bleed"
    bleed_dir.mkdir()
    r0, st0, fr0, rel0, res0, id0, cl0, cls0 = sample(bleed_dir, count=4)
    (bleed_dir / "run-2.json").write_bytes((bleed_dir / "run-1.json").read_bytes())
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1)
    rel0 = dict(rel0, time_us=2 * 375, skipped=1)
    st2 = dict(st0, run=2, generation=3, run_id="55-1-2")
    fr2a = dict(fr0, run=2, generation=3, time_us=0, published=1, skipped=0, done=False, primary_finished=False)
    late1 = dict(res0, run=2, generation=3, applied=False, reason="stale")
    fr2b = dict(fr2a, time_us=375, published=2, skipped=0, done=False, primary_finished=False)
    rel2 = dict(rel0, run=2, generation=3, time_us=375, skipped=0, done=False)
    res2 = dict(res0, result_run=2, run_id="55-1-2", result_generation=3, generation=4, applied=True)
    rows2 = sequence([r0, st0, fr0, rel0, st2, fr2a, late1, fr2b, rel2, res2, dict(id0, generation=4),
                      dict(cl0, generation=5), dict(cls0, generation=5)])
    assert len(explicit_history(bleed_dir, rows2, rows2[0])) == 2


@pytest.mark.parametrize("dt,steps", [(375, 5), (500, 7)])
@pytest.mark.parametrize("entry", ["explicit_history", "match_report"])
def test_cancelled_full_primary_publication_lower_bound(tmp_path, dt, steps, entry):
    """Synthetic protocol boundary (D): full primary sequence cancelled after primary_finished=True."""
    from check_viewer import match_report

    total = steps + 1
    rows = sample(tmp_path, count=total, dt=dt, steps=steps, completed=False)
    path = tmp_path / "run-1.json"
    report = json.loads(path.read_bytes())
    rec, = report["records"]
    rec["clock"]["end_us"] = rec["snapshots"][-1]["time_us"]
    rec["backend"] = "Chrono"
    path.write_text(wire(report), encoding="utf-8")

    # Legal N-1 boundary: primary_finished=True before final slot is published.
    rows[2].update(primary_finished=True, done=False, published=total - 1)

    def invoke(case_rows):
        if entry == "explicit_history":
            return explicit_history(tmp_path, case_rows, case_rows[0])[0][1]["status"]
        return match_report(report, report, [case_rows[2]], release=case_rows[3], session="55-1")[0]

    assert invoke(rows) == "cancelled"

    # Invalid N-2: published < N-1 is impossible once final callback set primary_finished=True.
    bad = [dict(r) for r in rows]
    bad[2]["published"] = total - 2
    with pytest.raises(ValueError, match=rf"55-1-1.*event 3.*primary_finished.*published.*{total - 1}.*actual {total - 2}"):
        invoke(bad)


def test_unnumbered_m21_protocol_preserved(tmp_path):
    from check_viewer import check_shutdown, match_report

    rows = sample(tmp_path, completed=True)
    report = json.loads((tmp_path / "run-1.json").read_bytes())
    unnumbered = [{k: v for k, v in r.items() if k not in ("event_number", "sample_mode")} for r in rows]
    check_shutdown(unnumbered)
    assert match_report(report, report, [unnumbered[2]], release=unnumbered[3])[0] == "completed"
