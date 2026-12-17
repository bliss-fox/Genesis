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
    hinge = dict(id="h", part_id="p", pivot_mm=[0, 1, 0], axis=[0, 0, 1])
    design = dict(part=part, hinge=hinge)
    simulation = dict(step_us=dt, steps=steps)
    inp = dict(design=design, simulation=simulation)
    fingerprints = dict(design_fingerprint=hash_text(wire(design)), simulation_fingerprint=hash_text(wire(simulation)),
                        experiment_fingerprint=hash_text(wire(inp)))
    key = hash_text(wire([part, geometry, [], []]))
    mesh = dict(vertices_mm=[], indices=[], geometry_key=key)
    view = dict(**inp, **fingerprints, revision=1, geometry=geometry, frame="world_xy_midplane_z0")
    doc = dict(**view, sample_mode=True, state="hinged", work_id="work-55-1",
               geometry_key=key, geometry_revision=1, hinge_outside_part=False)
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
                 geometry_revision=1, geometry_key=key, design_state="hinged", hinge_outside_part=False)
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
    doc = dict(
        work_id="work-55-1", sample_mode=False, state="empty", revision=1, design={}, simulation=SIMULATION,
        design_fingerprint=hash_text(wire({})),
        simulation_fingerprint=hash_text(wire(SIMULATION)),
        experiment_fingerprint=hash_text(wire({"design": {}, "simulation": SIMULATION})),
    )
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


def _prepare_legacy_case(src, dst, rows, monkeypatch, *, completed=False, fill_window_fields=True, version_product=None):
    """Prepare an offline copy of a synthetic sample for check_viewer.audit and recheck_m21c.audit."""
    from copy import deepcopy
    import numpy as np
    import check_viewer
    import recheck_m21c

    dst.mkdir(parents=True, exist_ok=True)
    for name in ("input.json", "design-r1.json", "view.json", "run-1.json"):
        if not (src / name).exists():
            continue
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

    ready_sm = next((r["sample_mode"] for r in rows if r.get("event") == "ready" and "sample_mode" in r), None)
    legacy_rows = []
    for row in rows:
        item = dict(row)
        if item.get("event") == "ready":
            item.setdefault("api", "DX12")
            item.setdefault("wicked", "0.72.156")
            item.setdefault("gpu", "synthetic")
            item.setdefault("slow_ms", 0)
            if fill_window_fields:
                item.setdefault("delay_result_ms", 0)
        elif item.get("event") == "start":
            if fill_window_fields and ready_sm is not None:
                item.setdefault("design_state", "hinged")
        elif item.get("event") == "present":
            item.setdefault("hover", "")
            item.setdefault("selected", "")
            item.setdefault("width", 1440)
            item.setdefault("height", 900)
            item.setdefault("dpi", 96)
            item.setdefault("target_hz", 60)
            if fill_window_fields and ready_sm is not None:
                item.setdefault("sample_mode", ready_sm)
        legacy_rows.append(item)
    (dst / "events.jsonl").write_text("".join(wire(r) + "\n" for r in legacy_rows), encoding="utf-8")

    bin_dir = dst / "_bin"
    bin_dir.mkdir(exist_ok=True)
    exe = bin_dir / "world_release.exe"
    dll = bin_dir / "world.dll"
    exe.write_bytes(b"stub-cli")
    dll.write_bytes(b"stub-dll")
    if version_product is not None:
        (bin_dir / "version.json").write_text(wire({"product": version_product}), encoding="utf-8")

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


def _m21_fixture(folder, *, dt=375, steps=5):
    """Build a genuine unnumbered M2.1c session strictly matching frozen 1560d69 schema."""
    pose = dict(com_m=[0., 0., 0.], rotation_wxyz=[1., 0., 0., 0.])
    geometry = dict(revision=1, com_m=pose["com_m"], local_com_m=[0., 0., 0.], origin_mm=[0., 0., 0.],
                    mass_kg=0.1, inertia_kg_m2=[[1., 0., 0.], [0., 1., 0.], [0., 0., 1.]], backend="OCCT")
    part = dict(id="p")
    hinge = dict(id="h", pivot_mm=[0, 1, 0])
    design = dict(part=part, hinge=hinge)
    simulation = dict(step_us=dt, steps=steps)
    inp = dict(design=design, simulation=simulation)
    fingerprints = dict(design_fingerprint=hash_text(wire(design)), simulation_fingerprint=hash_text(wire(simulation)),
                        experiment_fingerprint=hash_text(wire(inp)))
    key = hash_text(wire([part, geometry, [], []]))
    mesh = dict(part_id="p", vertices_mm=[], indices=[], geometry_key=key)
    view = dict(**inp, **fingerprints, revision=1, geometry=geometry, frame="world_xy_midplane_z0", mesh=mesh)
    snaps = [dict(pose, time_us=i * dt, omega_rad_s=0., velocity_m_s=[0.] * 3, omega_body_rad_s=[0.] * 3)
             for i in range(steps + 1)]
    clock = dict(actual_step_us=dt, requested_step_us=dt, end_us=steps * dt)
    rec = dict(**inp, **fingerprints, revision=1, geometry=geometry, frame="world_xy_midplane_z0",
               clock=clock, status="completed", snapshots=snaps, backend="Chrono", initial_alpha_rad_s2=0.0)
    report = dict(records=[rec], diagnostic="",
                  evaluation=dict(status="not_checked", revision=1),
                  trajectory=dict(status="passed", revision=1))
    folder.mkdir(parents=True, exist_ok=True)
    for name, data in (("input", inp), ("view", view), ("run-1", report)):
        (folder / (name + ".json")).write_text(wire(data), encoding="utf-8")

    # Frozen 1560d69 M2.1c events: no event_number, sample_mode, design_state, closing_begin,
    # geometry_revision, result_part_id, result_geometry_*, result_experiment_fingerprint, etc.
    base_present = dict(
        pose, event="present", revision=1, hover="", selected="",
        target_hz=60, width=1440, height=900, dpi=96,
        mouse_px=[0, 0], assist_mode="off", suggestion_id="", edit_mode="idle", edit_error="",
        pivot_mm=[0., 1., 0.], draft_id=0, seq=0, overlays=[],
    )
    rows = [
        dict(event="ready", run=0, generation=0, revision=1, wall_ms=1,
             session="55-1", work_id="work-55-1", hwnd=1001, wicked="0.72.156",
             assist_mode="off", provider="off", test_drag=False, gpu="synthetic",
             api="DX12", vsync=False, slow_ms=0, delay_result_ms=0, input_error=""),
        dict(event="start", run=1, generation=1, revision=1, wall_ms=2,
             source="Chrono", run_id="55-1-1", work_id="work-55-1", part_id="p", hinge_id="h",
             geometry_key=key, pivot_mm=[0., 1., 0.], **fingerprints),
        dict(base_present, run=1, generation=1, wall_ms=3, state="running",
             evaluation="incomplete", trajectory="incomplete",
             time_us=dt * steps, published=steps + 1, skipped=steps - 1,
             done=True, primary_finished=True),
        dict(event="release", run=1, generation=1, revision=1, wall_ms=4,
             reason="space", done=True, time_us=dt * steps, skipped=steps - 1),
        dict(event="result", run=0, generation=2, revision=1, wall_ms=5,
             result_run=1, status="completed", diagnostic="",
             result_revision=1, result_generation=1, applied=True,
             evaluation="not_checked", trajectory="passed"),
        dict(base_present, run=0, generation=2, wall_ms=6, state="completed",
             evaluation="not_checked", trajectory="passed",
             time_us=0, published=0, skipped=0, done=False, primary_finished=False),
        dict(event="close", run=0, generation=2, revision=1, wall_ms=7),
    ]
    return rows, report


def test_unnumbered_m21_protocol_preserved(tmp_path, monkeypatch):
    """Genuine frozen M2.1c unnumbered records continue to pass compatibility checks."""
    from check_viewer import check_shutdown, is_numbered_session, match_report

    src = tmp_path / "m21_src"
    rows, report = _m21_fixture(src)
    assert is_numbered_session(rows) is False
    check_shutdown(rows, "m21")
    assert match_report(report, report, [rows[2]], release=rows[3])[0] == "completed"

    cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / "m21_leg", rows, monkeypatch,
                                        completed=True, fill_window_fields=False,
                                        version_product="Genesis M2.1c-fix")
    cv_fn()
    summary = rc_fn()
    assert summary["counts"] == {"completed": 1}


@pytest.mark.parametrize("regress_done", [False, True])
@pytest.mark.parametrize("entry", ["is_numbered_session", "check_shutdown", "match_report", "check_viewer", "recheck_m21c"])
def test_broken_m22_stripped_cannot_downgrade_to_m21(tmp_path, monkeypatch, entry, regress_done):
    """R7-1: Stripping event_number & sample_mode from an M2.2 log must be rejected, not downgraded."""
    from check_viewer import check_shutdown, is_numbered_session, match_report

    src = tmp_path / "src"
    src.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(src, dt=375, steps=5, completed=True)
    pre_frame = dict(frame, time_us=1875, published=6, skipped=4, primary_finished=True, done=False)
    active_result = dict(result, run=1, generation=1, applied=True)
    post_frame = dict(pre_frame, state="completed", evaluation="not_checked", trajectory="passed",
                      primary_finished=True, done=not regress_done)
    post_release = dict(release, time_us=1875, skipped=4, done=True)
    numbered = sequence([ready, start, pre_frame, active_result, post_frame, post_release, idle, closing, close])
    stripped = [{k: v for k, v in r.items() if k not in ("event_number", "sample_mode")} for r in numbered]
    report = json.loads((src / "run-1.json").read_bytes())

    if entry == "is_numbered_session":
        with pytest.raises(ValueError, match=r"M2\.2|event_number|protocol"):
            is_numbered_session(stripped)
    elif entry == "check_shutdown":
        with pytest.raises(ValueError, match=r"M2\.2|event_number|protocol"):
            check_shutdown(stripped, "stripped")
    elif entry == "match_report":
        with pytest.raises(ValueError, match=r"M2\.2|event_number|protocol"):
            match_report(report, report, [stripped[2], stripped[4]], release=stripped[5])
    else:
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / "leg", stripped, monkeypatch,
                                            completed=True, fill_window_fields=False,
                                            version_product="Genesis M2.2")
        with pytest.raises(ValueError, match=r"M2\.2|event_number|protocol"):
            cv_fn() if entry == "check_viewer" else rc_fn()


@pytest.mark.parametrize("entry", ["check_viewer", "recheck_m21c"])
def test_m22_protocol_contradictions_and_window_fields(tmp_path, monkeypatch, entry):
    """R7-1: Client/folder/event protocol contradictions and missing window sample_mode are rejected."""
    from check_viewer import check_shutdown

    # 1. Genuine M2.1 log paired with M2.2 client version.json -> contradiction.
    m21_src = tmp_path / "m21_src"
    m21_rows, _ = _m21_fixture(m21_src)
    cv_fn, rc_fn = _prepare_legacy_case(m21_src, tmp_path / "m21_vs_m22_cli", m21_rows, monkeypatch,
                                        completed=True, fill_window_fields=False,
                                        version_product="Genesis M2.2")
    with pytest.raises(ValueError, match=r"M2\.2|event_number|protocol"):
        cv_fn() if entry == "check_viewer" else rc_fn()

    # 2. Genuine M2.1 log inside a folder carrying M2.2 design-r1.json artifact -> contradiction.
    m21_with_design = tmp_path / "m21_dir_contradiction"
    cv_fn, rc_fn = _prepare_legacy_case(m21_src, m21_with_design, m21_rows, monkeypatch,
                                        completed=True, fill_window_fields=False,
                                        version_product=None)
    (m21_with_design / "design-r1.json").write_text("{}", encoding="utf-8")
    with pytest.raises(ValueError, match=r"M2\.2|event_number|protocol"):
        cv_fn() if entry == "check_viewer" else rc_fn()

    # 3. M2.2 numbered log paired with M2.1 client version.json -> contradiction.
    m22_src = tmp_path / "m22_src"
    m22_src.mkdir()
    m22_rows = sample(m22_src, dt=375, steps=5, completed=True)
    m22_rows[2].update(time_us=1875, published=6, skipped=4, primary_finished=True, done=False)
    m22_rows[3].update(time_us=1875, skipped=4)
    cv_fn, rc_fn = _prepare_legacy_case(m22_src, tmp_path / "m22_vs_m21_cli", m22_rows, monkeypatch,
                                        completed=True, version_product="Genesis M2.1c-fix")
    with pytest.raises(ValueError, match=r"contradiction|M2\.1|M2\.2|protocol"):
        cv_fn() if entry == "check_viewer" else rc_fn()

    # 4. Numbered M2.2 window log with valid ready.delay_result_ms=0 but missing sample_mode on warmup present #1 ->
    # first mismatch must hit event 1 present.sample_mode (never delay_result_ms).
    warmup_present = dict(m22_rows[2], run=0, generation=0, state="design", evaluation="", trajectory="",
                          time_us=0, published=0, skipped=0, done=False, primary_finished=False)
    warmup_rows = [warmup_present, dict(m22_rows[0], delay_result_ms=0), dict(m22_rows[1], design_state="hinged"),
                   dict(m22_rows[2], sample_mode=True), m22_rows[3], m22_rows[4],
                   dict(m22_rows[5], sample_mode=True), m22_rows[6], m22_rows[7]]
    warmup_rows = sequence(warmup_rows)
    warmup_rows[0].pop("sample_mode", None)
    cv_fn, rc_fn = _prepare_legacy_case(m22_src, tmp_path / "m22_missing_sm", warmup_rows, monkeypatch,
                                        completed=True, fill_window_fields=False,
                                        version_product="Genesis M2.2")
    with pytest.raises(ValueError, match=r"event 1.*present\.sample_mode"):
        cv_fn() if entry == "check_viewer" else rc_fn()

    # 5. sample_mode on an event other than ready/present -> rejected by check_shutdown.
    bad_sm = [dict(r) for r in m22_rows]
    bad_sm[1]["sample_mode"] = True
    with pytest.raises(ValueError, match=r"sample_mode"):
        check_shutdown(bad_sm, "bad_sm")

    # 6. Unnumbered log with unknown event kind -> never silently downgraded to M2.1.
    bad_kind = [dict(r) for r in m21_rows]
    bad_kind.insert(-1, dict(event="mystery_event", run=0, generation=2, revision=1, wall_ms=6.5))
    with pytest.raises(ValueError, match=r"mystery_event|unknown|protocol"):
        check_shutdown(bad_kind, "bad_kind")


@pytest.mark.parametrize("delay_ms", [1, 900])
@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_positive_delay_forbids_active_settlement_across_all_entries(tmp_path, monkeypatch, delay_ms, entry):
    """R7-2: Positive ready.delay_result_ms cannot settle an active run before release."""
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

    # Zero delay active settlement remains legal.
    ok_rows = sequence([dict(ready, delay_result_ms=0), start, pre_frame, active_result,
                        post_frame, post_release, idle, closing, close])
    invoke(ok_rows, "ok")

    # Positive delay active settlement must fail at the result event citing ready's delay_result_ms.
    bad_rows = sequence([dict(ready, delay_result_ms=delay_ms), start, pre_frame, active_result,
                         post_frame, post_release, idle, closing, close])
    with pytest.raises(ValueError, match=rf"55-1-1.*event 4.*delay_result_ms={delay_ms}|55-1-1.*event 4.*event 1.*delay_result_ms"):
        invoke(bad_rows, "bad")


def test_delay_result_ms_contract_and_legal_delayed_paths(tmp_path, monkeypatch):
    """R7-2: Strict integer/range check on ready.delay_result_ms, while preserving legal delayed paths."""
    src = tmp_path / "src"
    src.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(src, dt=375, steps=5, completed=True)

    # 1. Invalid types/values for ready.delay_result_ms must be rejected strictly (bool is not int).
    for bad_val in (True, False, -1, 60001, 1.0, "1", None):
        bad_rows = sequence([dict(ready, delay_result_ms=bad_val), start, frame, release, result, idle, closing, close])
        with pytest.raises(ValueError, match=r"event 1.*delay_result_ms"):
            explicit_history(src, bad_rows, bad_rows[0])

    # 2. Missing ready.delay_result_ms in a full-window audit must be rejected.
    win_rows = sequence([ready, start, dict(frame, time_us=1875, published=6, skipped=4, primary_finished=True),
                         dict(release, time_us=1875, skipped=4), result, idle, closing, close])
    for r in win_rows:
        if r["event"] == "present":
            r["sample_mode"] = True
    cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / "no_delay_field", win_rows, monkeypatch,
                                        completed=True, fill_window_fields=False)
    with pytest.raises(ValueError, match=r"delay_result_ms"):
        cv_fn()
    with pytest.raises(ValueError, match=r"delay_result_ms"):
        rc_fn()

    # 3. Legal positive delay (900 ms) settled AFTER release with reachable steady_clock interval (>= 900 ms).
    retired_ok = sequence([dict(ready, delay_result_ms=900), start, frame, release, result, idle, closing, close])
    retired_ok[3]["wall_ms"] = 100.0
    retired_ok[4]["wall_ms"] = 1000.0
    retired_ok[5]["wall_ms"] = 1001.0
    retired_ok[6]["wall_ms"] = 1002.0
    retired_ok[7]["wall_ms"] = 1003.0
    assert len(explicit_history(src, retired_ok, retired_ok[0])) == 1

    # 4. Legal positive delay (900 ms) revoked on focus + release -> cancelled retired result (applied=False, >= 900 ms).
    rev_dir = tmp_path / "rev"
    rev_dir.mkdir()
    r0, st0, fr0, rel0, rev0, res0, id0, cl0, cls0 = sample(rev_dir, count=4, revoked=True)
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1)
    rel0 = dict(rel0, reason="focus", time_us=2 * 375, skipped=1)
    rev_active = dict(rev0, run=1, generation=1)
    rev_rows = sequence([dict(r0, delay_result_ms=900), st0, fr0, rev_active, rel0, res0, id0, cl0, cls0])
    rev_rows[4]["wall_ms"] = 4340.1437
    rev_rows[5]["wall_ms"] = 5240.5802
    rev_rows[6]["wall_ms"] = 5250.0
    rev_rows[7]["wall_ms"] = 5273.4416
    rev_rows[8]["wall_ms"] = 5273.7279
    assert len(explicit_history(rev_dir, rev_rows, rev_rows[0])) == 1

    # 5. Legal positive delay (900 ms) late retired run 1 arriving during active run 2 (>= 900 ms for each run).
    late_dir = tmp_path / "late"
    late_dir.mkdir()
    r0, st0, fr0, rel0, res0, id0, cl0, cls0 = sample(late_dir, count=4)
    (late_dir / "run-2.json").write_bytes((late_dir / "run-1.json").read_bytes())
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1)
    rel0 = dict(rel0, time_us=2 * 375, skipped=1)
    st2 = dict(st0, run=2, generation=3, run_id="55-1-2")
    fr2 = dict(fr0, run=2, generation=3, time_us=0, published=1, skipped=0)
    late1 = dict(res0, run=2, generation=3, applied=False, reason="stale")
    rel2 = dict(rel0, run=2, generation=3, time_us=0, skipped=0)
    res2 = dict(res0, result_run=2, run_id="55-1-2", result_generation=3, generation=4, applied=True)
    late_rows = sequence([dict(r0, delay_result_ms=900), st0, fr0, rel0, st2, fr2, late1, rel2, res2,
                          dict(id0, generation=4), dict(cl0, generation=5), dict(cls0, generation=5)])
    for row, wall in zip(late_rows, [10.0, 20.0, 30.0, 100.0, 200.0, 210.0, 1000.25, 1100.0, 2000.5, 2010.0, 2020.0, 2021.0]):
        row["wall_ms"] = wall
    assert len(explicit_history(late_dir, late_rows, late_rows[0])) == 2

    # 6. Legal positive delay (900 ms) cleaned up on window close (closing_begin -> revoke -> release -> result -> close).
    close_dir = tmp_path / "close_clean"
    close_dir.mkdir()
    r0, st0, fr0, rel0, rev0, res0, _id0, cl0, cls0 = sample(close_dir, count=4, revoked=True)
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1)
    close_rows = sequence([
        dict(r0, delay_result_ms=900), st0, fr0,
        dict(cl0, run=1, generation=2, reason="close"),
        dict(rev0, run=1, generation=2, reason="close"),
        dict(rel0, run=1, generation=2, reason="close", time_us=2 * 375, skipped=1),
        dict(res0, run=0, generation=3, applied=False, reason="close"),
        dict(cls0, run=0, generation=3),
    ])
    assert len(explicit_history(close_dir, close_rows, close_rows[0])) == 1


@pytest.mark.parametrize("dt,steps", [(375, 5), (500, 4)])
@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_active_completed_settlement_requires_final_slot_across_all_entries(tmp_path, monkeypatch, dt, steps, entry):
    """R7-3: After active completed settlement is applied, subsequent active presents must show final slot."""
    total = steps + 1
    penult_us = (steps - 1) * dt
    final_us = steps * dt
    src = tmp_path / "src"
    src.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(src, dt=dt, steps=steps, completed=True)
    ready = dict(ready, delay_result_ms=0)
    pre = dict(frame, time_us=penult_us, published=steps, skipped=max(0, steps - 2),
               primary_finished=True, done=False)
    settled = dict(result, run=1, generation=1, applied=True)
    post_ok = dict(pre, state="completed", evaluation="not_checked", trajectory="passed",
                   time_us=final_us, published=total, done=True, primary_finished=True)
    rel = dict(release, time_us=final_us, skipped=pre["skipped"], done=True)

    def invoke(case_rows, tag):
        if entry == "explicit_history":
            return explicit_history(src, case_rows, case_rows[0])
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / f"leg-{tag}", case_rows, monkeypatch, completed=True)
        return cv_fn() if entry == "check_viewer" else rc_fn()

    good = sequence([ready, start, pre, settled, post_ok, post_ok, rel, idle, closing, close])
    invoke(good, "ok")

    lag = sequence([ready, start, pre, settled, dict(post_ok, time_us=penult_us), post_ok, rel, idle, closing, close])
    with pytest.raises(ValueError, match=rf"55-1-1.*event 5.*time_us.*{final_us}.*result event 4.*{penult_us}"):
        invoke(lag, "lag")


def test_active_settlement_final_slot_boundaries_and_preservations(tmp_path):
    """R7-3: First present after settlement must also show final slot; preserve non-settled/failure/cross-run paths."""
    # 1. Active completed settlement with no prior active present: first present showing 0 must be rejected.
    no_prior_dir = tmp_path / "no_prior"
    no_prior_dir.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(no_prior_dir, dt=375, steps=5, completed=True)
    ready = dict(ready, delay_result_ms=0)
    settled = dict(result, run=1, generation=1, applied=True)
    post_zero = dict(frame, state="completed", evaluation="not_checked", trajectory="passed",
                     time_us=0, published=6, skipped=0, done=True, primary_finished=True)
    rel_zero = dict(release, time_us=0, skipped=0, done=True)
    bad_first = sequence([ready, start, settled, post_zero, rel_zero, idle, closing, close])
    with pytest.raises(ValueError, match=r"55-1-1.*event 4.*time_us.*1875.*result event 3.*0"):
        explicit_history(no_prior_dir, bad_first, bad_first[0])

    # 2. Non-terminal present observing done=True and published=N BEFORE any result event (read-then-sample race).
    race_dir = tmp_path / "race"
    race_dir.mkdir()
    ready, start, frame, release, result, idle, closing, close = sample(race_dir, dt=375, steps=5, completed=True)
    ready = dict(ready, delay_result_ms=0)
    race_frame = dict(frame, time_us=1500, published=6, skipped=3, primary_finished=True, done=True)
    race_rel = dict(release, time_us=1500, skipped=3, done=True)
    race_rows = sequence([ready, start, race_frame, race_rel, result, idle, closing, close])
    assert len(explicit_history(race_dir, race_rows, race_rows[0])) == 1

    # 3. Zero-step (steps=0) active completed settlement: final_us=0 passes.
    zero_dir = tmp_path / "zero"
    zero_dir.mkdir()
    r0, st0, fr0, rel0, res0, id0, cl0, cls0 = sample(zero_dir, count=1, dt=250, steps=0, completed=True)
    r0 = dict(r0, delay_result_ms=0)
    z_rows = sequence([r0, st0, dict(res0, run=1, generation=1, applied=True),
                       dict(fr0, state="completed", evaluation="not_checked", trajectory="passed",
                            time_us=0, published=1, skipped=0, done=True, primary_finished=True),
                       dict(rel0, time_us=0, skipped=0, done=True), id0, cl0, cls0])
    assert len(explicit_history(zero_dir, z_rows, z_rows[0])) == 1

    # 4. Run 2 after run 1 had active completed settlement must NOT inherit run 1's final-slot requirement.
    two_dir = tmp_path / "two_runs"
    two_dir.mkdir()
    r0, st0, fr0, rel0, res0, id0, cl0, cls0 = sample(two_dir, dt=375, steps=5, completed=True)
    (two_dir / "run-2.json").write_bytes((two_dir / "run-1.json").read_bytes())
    r0 = dict(r0, delay_result_ms=0)
    pre1 = dict(fr0, time_us=1500, published=5, skipped=3, primary_finished=True, done=False)
    res1 = dict(res0, run=1, generation=1, applied=True)
    post1 = dict(pre1, state="completed", evaluation="not_checked", trajectory="passed",
                 time_us=1875, published=6, done=True, primary_finished=True)
    rel1 = dict(rel0, time_us=1875, skipped=3, done=True)
    st2 = dict(st0, run=2, generation=3, run_id="55-1-2")
    fr2 = dict(fr0, run=2, generation=3, time_us=0, published=0, skipped=0, primary_finished=False, done=False)
    rel2 = dict(rel0, run=2, generation=3, time_us=0, skipped=0, done=False)
    res2 = dict(res0, result_run=2, run_id="55-1-2", result_generation=3, generation=4, applied=True)
    two_rows = sequence([r0, st0, pre1, res1, post1, rel1, id0, st2, fr2, rel2, res2,
                         dict(id0, generation=4), dict(cl0, generation=5), dict(cls0, generation=5)])
    assert len(explicit_history(two_dir, two_rows, two_rows[0])) == 2


def _strict_sample_rows(folder, *, completed=True, delay_ms=0, include_warmup=True):
    """Build a strict-window M2.2 sample event stream with valid design_state and sample_mode on every native event."""
    rows = sample(folder, dt=375, steps=5, completed=completed)
    ready, start, frame, release, result, idle, closing, close = rows
    ready = dict(ready, delay_result_ms=delay_ms)
    start = dict(start, design_state="hinged")
    frame = dict(frame, sample_mode=True, time_us=1875, published=6, skipped=4, primary_finished=True, done=False)
    release = dict(release, time_us=1875, skipped=4)
    idle = dict(idle, sample_mode=True)
    seq = []
    if include_warmup:
        seq.append(dict(idle, generation=0, state="design", evaluation="", trajectory=""))
    seq.extend([ready, start, frame, release, result, idle, closing, close])
    out = sequence(seq)
    if delay_ms > 0:
        rel_idx = next(i for i, r in enumerate(out) if r["event"] == "release")
        out[rel_idx]["wall_ms"] = 100.0
        for offset, r in enumerate(out[rel_idx + 1:], 0):
            r["wall_ms"] = 100.0 + delay_ms + offset
    return out


@pytest.mark.parametrize("mutation", ["absent", "empty", "part_only", "invalid", "int", "bool", "none"])
@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_r8_1_start_requires_explicit_hinged_design_state_across_all_entries(tmp_path, monkeypatch, mutation, entry):
    """R8-1: Strict M2.2 start must explicitly declare string design_state='hinged' across all real entries."""
    src = tmp_path / "src"
    src.mkdir()
    base = _strict_sample_rows(src, completed=True)
    rows = [dict(r) for r in base]
    st_idx = next(i for i, r in enumerate(rows) if r["event"] == "start")
    ev_num = rows[st_idx]["event_number"]
    if mutation == "absent":
        rows[st_idx].pop("design_state", None)
        expected_frag = r"<missing>|None"
    elif mutation == "int":
        rows[st_idx]["design_state"] = 1
        expected_frag = r"1"
    elif mutation == "bool":
        rows[st_idx]["design_state"] = True
        expected_frag = r"True"
    elif mutation == "none":
        rows[st_idx]["design_state"] = None
        expected_frag = r"None"
    else:
        rows[st_idx]["design_state"] = mutation
        expected_frag = rf"'{mutation}'"

    if entry == "explicit_history":
        with pytest.raises(ValueError, match=rf"55-1-1.*event {ev_num}.*R1.*start\.design_state.*hinged.*{expected_frag}"):
            explicit_history(src, rows, rows[1], strict_window=True)
    else:
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / "leg", rows, monkeypatch,
                                            completed=True, fill_window_fields=False,
                                            version_product="Genesis M2.2")
        with pytest.raises(ValueError, match=rf"55-1-1.*event {ev_num}.*R1.*start\.design_state.*hinged.*{expected_frag}"):
            cv_fn() if entry == "check_viewer" else rc_fn()


def test_r8_1_start_and_edit_state_transitions_and_revision_boundaries(tmp_path):
    """R8-1 sibling boundaries: start/edit_begin cannot run on empty/part_only/invalid or wrong revision; valid R2 works."""
    from check_viewer import check_shutdown

    # 1. Valid multi-revision explicit sample: R1 hinged -> commit move R2 hinged -> edit_begin -> start R2.
    multi = tmp_path / "multi"
    multi.mkdir()
    base = _strict_sample_rows(multi, completed=True, include_warmup=False)
    doc1 = json.loads((multi / "design-r1.json").read_bytes())
    doc2 = dict(doc1, revision=2)
    (multi / "design-r2.json").write_text(wire(doc2), encoding="utf-8")
    r_ready, r_start, r_frame, r_rel, r_res, r_idle, r_closing, r_close = base
    commit_r2 = dict(
        r_start, event="commit", run=0, revision=2, generation=1, base_revision=1,
        action="move", source="manual", request_id=0, draft_id=1, design_state="hinged",
        hinge_outside_part=False,
    )
    commit_r2.pop("source", None)
    commit_r2.pop("run_id", None)
    commit_r2["source"] = "manual"
    eb_r2 = dict(
        r_start, event="edit_begin", run=0, revision=2, generation=1, draft_id=2, mode="numeric",
        design_state="hinged",
    )
    eb_r2.pop("source", None)
    eb_r2.pop("run_id", None)
    st_r2 = dict(r_start, revision=2, generation=2, design_state="hinged")
    fr_r2 = dict(r_frame, revision=2, generation=2)
    rel_r2 = dict(r_rel, revision=2, generation=2)
    res_r2 = dict(r_res, revision=2, generation=3, result_revision=2, result_generation=2)
    idle_r2 = dict(r_idle, revision=2, generation=3)
    cl_r2 = dict(r_closing, revision=2, generation=4)
    cls_r2 = dict(r_close, revision=2, generation=4)
    ok_r2 = sequence([r_ready, commit_r2, eb_r2, st_r2, fr_r2, rel_r2, res_r2, idle_r2, cl_r2, cls_r2])
    check_shutdown(ok_r2, "multi_ok", folder=multi, require_m22=True, strict_window=True)

    # 2. Wrong revision on start (claims R1 after commit moved to R2) -> rejected at start.
    wrong_rev = [dict(r) for r in ok_r2]
    wrong_rev[3]["revision"] = 1
    with pytest.raises(ValueError, match=r"event 4.*R1.*revision|start\.revision"):
        check_shutdown(wrong_rev, "wrong_rev", folder=multi, require_m22=True, strict_window=True)

    # 3. Blank-stage R1 empty -> commit R2 part_only -> start falsely claiming design_state='hinged' -> rejected!
    part_dir = tmp_path / "part_only_start"
    part_dir.mkdir()
    d1 = dict(
        work_id="work-55-1", revision=1, state="empty", sample_mode=False, design={}, simulation=SIMULATION,
        design_fingerprint=hash_text(wire({})),
        simulation_fingerprint=hash_text(wire(SIMULATION)),
        experiment_fingerprint=hash_text(wire({"design": {}, "simulation": SIMULATION})),
    )
    d2 = dict(
        work_id="work-55-1", revision=2, state="part_only", sample_mode=False,
        design={"part": {"id": "p"}}, simulation=SIMULATION,
        geometry_revision=1, geometry_key=doc1["geometry_key"],
        design_fingerprint=doc1["design_fingerprint"],
        simulation_fingerprint=doc1["simulation_fingerprint"],
        experiment_fingerprint=doc1["experiment_fingerprint"],
    )
    (part_dir / "design-r1.json").write_text(wire(d1), encoding="utf-8")
    (part_dir / "design-r2.json").write_text(wire(d2), encoding="utf-8")
    po_commit = dict(
        event="commit", run=0, revision=2, generation=1, base_revision=1,
        work_id="work-55-1", design_state="part_only", part_id="p", hinge_id="",
        hinge_outside_part=False,
        geometry_revision=1, geometry_key=doc1["geometry_key"],
        design_fingerprint=doc1["design_fingerprint"],
        simulation_fingerprint=doc1["simulation_fingerprint"],
        experiment_fingerprint=doc1["experiment_fingerprint"],
        action="create_part", source="creation", request_id=0, draft_id=1,
    )
    po_rows = sequence([
        dict(r_ready, sample_mode=False, design_state="empty"),
        po_commit,
        dict(st_r2, revision=2, generation=2, design_state="hinged"),
        dict(rel_r2, revision=2, generation=2),
        dict(res_r2, revision=2, generation=3, result_revision=2, result_generation=2),
        dict(cl_r2, revision=2, generation=4),
        dict(cls_r2, revision=2, generation=4),
    ])
    with pytest.raises(ValueError, match=r"event 3.*R2.*hinged.*part_only"):
        check_shutdown(po_rows, "po_start", folder=part_dir, require_m22=True, strict_window=True)

    # 4. edit_begin on part_only or with missing design_state -> rejected!
    eb_bad = [dict(r) for r in ok_r2]
    eb_bad[2].pop("design_state", None)
    with pytest.raises(ValueError, match=r"event 3.*edit_begin\.design_state"):
        check_shutdown(eb_bad, "eb_missing", folder=multi, require_m22=True, strict_window=True)

    # 5. Invalid design session attempting start -> rejected!
    inv_dir = tmp_path / "invalid_start"
    inv_dir.mkdir()
    inv_rows = sequence([
        dict(r_ready, revision=0, design_state="invalid", input_error="bad input", sample_mode=True),
        dict(r_start, revision=0, generation=1, design_state="hinged"),
        dict(r_rel, revision=0, generation=1),
        dict(r_res, revision=0, generation=2, result_revision=0, result_generation=1),
        dict(r_closing, revision=0, generation=3),
        dict(r_close, revision=0, generation=3),
    ])
    with pytest.raises(ValueError, match=r"event 2.*hinged.*invalid"):
        check_shutdown(inv_rows, "inv_start", folder=inv_dir, require_m22=True, strict_window=True)


@pytest.mark.parametrize("bad_value", [False, 1, 0, "true", None, "<absent>"])
@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_r8_2_design_artifact_sample_mode_conflict_rejected_across_all_entries(tmp_path, monkeypatch, bad_value, entry):
    """R8-2: design-r1.json sample_mode conflict or invalid type must be rejected by P, V, and L alike."""
    src = tmp_path / "src"
    src.mkdir()
    rows = _strict_sample_rows(src, completed=True)
    doc = json.loads((src / "design-r1.json").read_bytes())
    if bad_value == "<absent>":
        doc.pop("sample_mode", None)
    else:
        doc["sample_mode"] = bad_value
    (src / "design-r1.json").write_text(wire(doc), encoding="utf-8")

    if entry == "explicit_history":
        with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*sample_mode"):
            explicit_history(src, rows, rows[1], strict_window=True)
    else:
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / "leg", rows, monkeypatch,
                                            completed=True, fill_window_fields=False,
                                            version_product="Genesis M2.2")
        with pytest.raises(ValueError, match=r"design-r1\.json.*R1.*sample_mode"):
            cv_fn() if entry == "check_viewer" else rc_fn()


def test_r8_2_sample_mode_boundaries_invalid_input_and_missing_artifact(tmp_path):
    """R8-2 boundaries: non-bool sample_mode, invalid input without design-r1, missing design-r1 no downgrade."""
    from check_viewer import check_shutdown

    # 1. Valid invalid-input session (sample_mode=True, design_state='invalid', revision=0, no design-r1.json) passes.
    inv_dir = tmp_path / "inv_ok"
    inv_dir.mkdir()
    inv_rows = sequence([
        dict(event="present", run=0, generation=0, revision=0, sample_mode=True, design_state="invalid",
             state="invalid", evaluation="incomplete", trajectory="incomplete",
             time_us=0, published=0, skipped=0, done=False, primary_finished=False),
        dict(event="ready", run=0, generation=0, revision=0, session="55-1", work_id="work-55-1",
             sample_mode=True, design_state="invalid", delay_result_ms=0, input_error="missing density"),
        dict(event="closing_begin", run=0, generation=1, revision=0, reason="close"),
        dict(event="close", run=0, generation=1, revision=0),
    ])
    assert check_shutdown(inv_rows, "inv_ok", folder=inv_dir, require_m22=True, strict_window=True) == "m22"

    # 2. Invalid-input session with stray design-r1.json -> rejected!
    (inv_dir / "design-r1.json").write_text(wire({"work_id": "work-55-1", "revision": 1, "state": "empty", "sample_mode": False, "design": {}}), encoding="utf-8")
    with pytest.raises(ValueError, match=r"design-r1\.json|invalid"):
        check_shutdown(inv_rows, "inv_stray", folder=inv_dir, require_m22=True, strict_window=True)

    # 3. Missing design-r1.json in a strict M2.2 valid session -> rejected explicitly (never downgraded to M2.1).
    miss_dir = tmp_path / "miss_design"
    miss_dir.mkdir()
    rows = _strict_sample_rows(miss_dir, completed=True)
    (miss_dir / "design-r1.json").unlink()
    with pytest.raises(ValueError, match=r"missing.*design-r1\.json|R1"):
        check_shutdown(rows, "miss_design", folder=miss_dir, require_m22=True, strict_window=True)

    # 4. Integer/string sample_mode on ready or present -> rejected strictly.
    bad_dir = tmp_path / "bad_sm_type"
    bad_dir.mkdir()
    ok_rows = _strict_sample_rows(bad_dir, completed=True)
    for bad_val in (1, 0, "true", None):
        r_bad = [dict(r) for r in ok_rows]
        r_bad[1]["sample_mode"] = bad_val
        with pytest.raises(ValueError, match=r"ready\.sample_mode"):
            check_shutdown(r_bad, "bad_ready_sm", folder=bad_dir, require_m22=True, strict_window=True)
        p_bad = [dict(r) for r in ok_rows]
        p_bad[0]["sample_mode"] = bad_val
        with pytest.raises(ValueError, match=r"event 1.*present\.sample_mode"):
            check_shutdown(p_bad, "bad_present_sm", folder=bad_dir, require_m22=True, strict_window=True)


@pytest.mark.parametrize("entry", ["explicit_history", "check_viewer", "recheck_m21c"])
def test_r8_3_retired_delay_lower_bound_exact_repro_across_all_entries(tmp_path, monkeypatch, entry):
    """R8-3: Retired settlement earlier than ready.delay_result_ms after release must be rejected with exact numbers."""
    src = tmp_path / "src"
    src.mkdir()
    r0, st0, fr0, rel0, rev0, res0, id0, cl0, cls0 = sample(src, count=4, revoked=True)
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1, sample_mode=True)
    rel0 = dict(rel0, reason="focus", time_us=2 * 375, skipped=1)
    rev_active = dict(rev0, run=1, generation=1)
    id0 = dict(id0, sample_mode=True)
    st0 = dict(st0, design_state="hinged")

    def build_rows(delay_ms, res_wall):
        seq = sequence([dict(r0, delay_result_ms=delay_ms), st0, fr0, rev_active, rel0, res0, id0, cl0, cls0])
        seq[0]["wall_ms"] = 3374.8872
        seq[1]["wall_ms"] = 4290.2041
        seq[2]["wall_ms"] = 4310.0
        seq[3]["wall_ms"] = 4340.1259
        seq[4]["wall_ms"] = 4340.1437
        seq[5]["wall_ms"] = res_wall
        seq[6]["wall_ms"] = res_wall + 10.0
        seq[7]["wall_ms"] = res_wall + 32.8614
        seq[8]["wall_ms"] = res_wall + 33.1477
        return seq

    def invoke(case_rows, tag):
        if entry == "explicit_history":
            return explicit_history(src, case_rows, case_rows[0], strict_window=True)
        cv_fn, rc_fn = _prepare_legacy_case(src, tmp_path / f"leg-{tag}", case_rows, monkeypatch,
                                            completed=False, fill_window_fields=False,
                                            version_product="Genesis M2.2")
        return cv_fn() if entry == "check_viewer" else rc_fn()

    # Legal 900 ms (elapsed 900.4365 ms) passes.
    invoke(build_rows(900, 5240.5802), "ok900")

    # Mutated 990 ms (elapsed 900.4365 ms, shortfall 89.5635 ms) rejected at result event 6 referencing release 5 & ready 1.
    with pytest.raises(ValueError, match=r"event 6.*990.*event 1.*event 5.*900\.4365.*89\.5635"):
        invoke(build_rows(990, 5240.5802), "bad990")


def test_r8_3_delay_boundaries_critical_early_late_cross_run_and_close(tmp_path):
    """R8-3 adjacent boundaries: exact equality, 0.0001 ms early, queued late, cross-run isolation, real close cleanup."""
    src = tmp_path / "src"
    src.mkdir()
    base = _strict_sample_rows(src, completed=True, delay_ms=900, include_warmup=False)

    def with_gap(gap_ms):
        rows = [dict(r) for r in base]
        rows[3]["wall_ms"] = 4340.1437
        rows[4]["wall_ms"] = float(4340.1437 + gap_ms)
        rows[5]["wall_ms"] = rows[4]["wall_ms"] + 1.0
        rows[6]["wall_ms"] = rows[4]["wall_ms"] + 2.0
        rows[7]["wall_ms"] = rows[4]["wall_ms"] + 3.0
        return rows

    # Exact equality (900.0 ms) and queued late (1350.5 ms) pass.
    assert len(explicit_history(src, with_gap(900.0), base[0], strict_window=True)) == 1
    assert len(explicit_history(src, with_gap(1350.5), base[0], strict_window=True)) == 1

    # Slightly early by 0.0001 ms (100 ns) -> rejected (no empirical slack).
    early = [dict(r) for r in base]
    early[3]["wall_ms"] = 4340.1437
    early[4]["wall_ms"] = 5240.1436
    early[5]["wall_ms"] = 5241.0
    early[6]["wall_ms"] = 5242.0
    early[7]["wall_ms"] = 5243.0
    with pytest.raises(ValueError, match=r"event 5.*900.*899\.9999.*0\.0001"):
        explicit_history(src, early, early[0], strict_window=True)

    # Cross-run isolation: Run 2 settling 100 ms after Run 2 release must fail even if > 900 ms after Run 1 release!
    cross = tmp_path / "cross"
    cross.mkdir()
    r0, st0, fr0, rel0, res0, id0, cl0, cls0 = sample(cross, count=4)
    (cross / "run-2.json").write_bytes((cross / "run-1.json").read_bytes())
    st0 = dict(st0, design_state="hinged")
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1, sample_mode=True)
    rel0 = dict(rel0, time_us=2 * 375, skipped=1)
    id0 = dict(id0, sample_mode=True)
    st2 = dict(st0, run=2, generation=3, run_id="55-1-2")
    fr2 = dict(fr0, run=2, generation=3, time_us=0, published=1, skipped=0)
    late1 = dict(res0, run=2, generation=3, applied=False, reason="stale")
    rel2 = dict(rel0, run=2, generation=3, time_us=0, skipped=0)
    res2 = dict(res0, result_run=2, run_id="55-1-2", result_generation=3, generation=4, applied=True)
    cross_rows = sequence([dict(r0, delay_result_ms=900), st0, fr0, rel0, st2, fr2, late1, rel2, res2,
                           dict(id0, generation=4), dict(cl0, generation=5), dict(cls0, generation=5)])
    # Run 1 releases at 100, settles at 1000 (900 ms OK). Run 2 releases at 1100, settles at 1200 (100 ms < 900 ms!).
    for row, wall in zip(cross_rows, [10.0, 20.0, 30.0, 100.0, 200.0, 210.0, 1000.0, 1100.0, 1200.0, 1210.0, 1220.0, 1221.0]):
        row["wall_ms"] = wall
    with pytest.raises(ValueError, match=r"55-1-2.*event 9.*900.*event 8.*100.*800"):
        explicit_history(cross, cross_rows, cross_rows[0], strict_window=True)

    # Genuine close cleanup AFTER closing_begin is exempt even when released prior to close with < 900 ms elapsed.
    pre_close = tmp_path / "pre_close"
    pre_close.mkdir()
    r0, st0, fr0, rel0, rev0, res0, _id0, cl0, cls0 = sample(pre_close, count=4, revoked=True)
    st0 = dict(st0, design_state="hinged")
    fr0 = dict(fr0, time_us=2 * 375, published=3, skipped=1, sample_mode=True)
    rel_space = dict(rel0, reason="space", time_us=2 * 375, skipped=1)
    pc_rows = sequence([
        dict(r0, delay_result_ms=900), st0, fr0, rel_space,
        dict(cl0, run=0, generation=3, reason="close"),
        dict(rev0, run=0, generation=3, reason="close"),
        dict(res0, run=0, generation=3, applied=False, reason="close"),
        dict(cls0, run=0, generation=3),
    ])
    for row, wall in zip(pc_rows, [10.0, 20.0, 30.0, 100.0, 200.0, 201.0, 202.0, 203.0]):
        row["wall_ms"] = wall
    assert len(explicit_history(pre_close, pc_rows, pc_rows[0], strict_window=True)) == 1

