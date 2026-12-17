"""Third independent audit. The complete two-session byte mutations are in check_m22_replay."""
import json
from pathlib import Path
import sys

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))


def trial(*, after_release=True, revoke=False):
    session = "100-33"
    target = dict(work_id="work-" + session, run_id=session + "-1", part_id="part-01",
                  geometry_revision=1, geometry_key="geometry", experiment_fingerprint="experiment")
    rows = []

    def add(kind, run, generation, **extra):
        rows.append(dict(event=kind, event_number=len(rows)+1, wall_ms=len(rows), revision=1,
                         run=run, generation=generation, **extra))

    add("ready", 0, 0, session=session, work_id=target["work_id"])
    add("start", 1, 1, source="Chrono", **target)

    def result():
        refs = {"result_" + k: v for k, v in target.items() if k not in ("work_id", "run_id")}
        add("result", int(not after_release), 1 + int(after_release), result_revision=1,
            result_generation=1, result_run=1, work_id=target["work_id"], run_id=target["run_id"],
            applied=not revoke, **refs, **({"reason": "focus"} if revoke else {}))

    if not after_release:
        result()
    add("release", 1, 1, reason="space")
    if revoke:
        add("result_revoke", 0, 2, reason="focus", result_run=1, result_generation=1)
    add("assist_invalidate", 0, 2, reason="resize")
    if after_release:
        result()
    add("closing_begin", 0, 3)
    add("close", 0, 3)
    return rows


@pytest.mark.parametrize("after_release,revoke", [(False, False), (True, False), (True, True)])
def test_trial_authority_controls(after_release, revoke):
    from check_viewer import check_shutdown

    check_shutdown(trial(after_release=after_release, revoke=revoke))


@pytest.mark.parametrize("after_release,kind,field,value,cause", [
    (False, "result", "generation", 3, "generation"),
    (True, "result", "generation", 3, "generation"),
    (True, "result", "result_generation", 5, "result generation"),
    (True, "result", "wall_ms", 999, "ordering"),
    (False, "result", "wall_ms", 999, "ordering"),
    (True, "release", "reason", "focus", "revocation"),
    (True, "result", "applied", 1, "applied"),
    (True, "result", "result_run", True, "result_run"),
    (True, "result", "revision", True, "revision"),
    (True, "result", "event_number", 5.0, "event_number"),
    (True, "result", "run_id", "old", "run_id"),
])
def test_trial_authority_rejects_single_change(after_release, kind, field, value, cause):
    from check_viewer import check_shutdown

    rows = trial(after_release=after_release)
    next(event for event in rows if event["event"] == kind)[field] = value
    with pytest.raises(ValueError, match=cause):
        check_shutdown(rows)


def test_trial_never_regains_rights_after_focus_revocation():
    from check_viewer import check_shutdown

    rows = trial(revoke=True)
    next(event for event in rows if event["event"] == "result")["applied"] = True
    with pytest.raises(ValueError, match="stale application"):
        check_shutdown(rows)


@pytest.mark.parametrize("status", ["completed", "cancelled", "computation_failed"])
@pytest.mark.parametrize("field,value", [
    ("time_us", False), ("time_us", 0.0), ("rotation_wxyz", [True, 0.0, 0.0, 0.0]),
    ("rotation_wxyz", [1.0, 0.0, 0.0]), ("omega_rad_s", False),
])
def test_raw_report_rejects_json_type_or_dimension(tmp_path, status, field, value):
    from audit_m22 import check_report

    st, result = [event for event in trial() if event["event"] in ("start", "result")]
    diag = "" if status == "completed" else "stopped"
    result.update(evaluation="incomplete", trajectory="incomplete", diagnostic=diag, status=status)
    view = dict(design={}, geometry={"revision": 1}, revision=1, simulation={"step_us": 250, "steps": 0},
                design_fingerprint="d", simulation_fingerprint="s", frame="world_xy_midplane_z0")
    frame = dict(time_us=0, rotation_wxyz=[1., 0., 0., 0.], omega_rad_s=0., velocity_m_s=[0.] * 3,
                 omega_body_rad_s=[0.] * 3, com_m=[0.] * 3)
    record = dict(view, status=status, snapshots=[frame], clock={"end_us": 0})
    if diag:
        record["last_valid_snapshot"] = frame
    outcome = dict(status="incomplete", revision=1)
    report = dict(records=[record], diagnostic=diag, evaluation=outcome, trajectory=outcome)
    path = tmp_path / "run-1.json"
    path.write_text(json.dumps(report))
    check_report(tmp_path, st, result, view)
    frame[field] = value
    path.write_text(json.dumps(report))
    with pytest.raises(ValueError, match=field):
        check_report(tmp_path, st, result, view)


def test_discovery_counts_orphan_reports_and_runtime_only(tmp_path):
    import replay_m22_runs

    for i, item in enumerate(("run-3.json", "runtime.json", "events.jsonl", "design-r1.json",
                              "input-2.json", "view-2.json", "session.json", "posted-inputs.json")):
        folder = tmp_path / str(i)
        folder.mkdir()
        (folder / item).write_text("{}")
    assert set(replay_m22_runs.discover([tmp_path])) == set(tmp_path.iterdir())
    with pytest.raises(ValueError, match="duplicate session"):
        replay_m22_runs.discover([tmp_path, tmp_path / "0"])


def test_trial_cannot_start_before_ready():
    from check_viewer import check_shutdown

    rows = trial()
    rows[0], rows[1] = rows[1], rows[0]
    for index, row in enumerate(rows, 1):
        row.update(event_number=index, wall_ms=index)
    with pytest.raises(ValueError, match="before ready"):
        check_shutdown(rows)


def test_malformed_events_preserve_inventory(tmp_path):
    from replay_m22_runs import inventory

    (tmp_path / "events.jsonl").write_text('{"event":')
    (tmp_path / "design-r1.json").write_text('{"work_id":"work-100-33"}')
    for n in (1, 2):
        (tmp_path / f"run-{n}.json").write_text("{}")
    info = inventory(tmp_path)
    assert info["unassigned"] == info["required"] == ["100-33-1", "100-33-2"]
    assert "invalid events.jsonl" in info["error"]


def test_reject_runtime_provider_from_another_version(tmp_path):
    from replay_m22_runs import check_runtime

    files = {"Genesis.exe": "a", "world.dll": "b"}
    meta = dict(hwnd=1, pid=33, paths={name: "C:\\test\\" + name for name in files}, sha256=files)
    (tmp_path / "runtime.json").write_text(json.dumps(meta))
    version = dict(sha256=files, model_id="current")
    ready = dict(session="100-33", hwnd=1, assist_mode="model", provider="current")
    check_runtime(tmp_path, ready, version, "unused")
    with pytest.raises(ValueError, match="model identity"):
        check_runtime(tmp_path, dict(ready, provider="old"), version, "unused")


def test_model_drag_coordinate_encoding():
    import audit_m22 as audit

    def compare(document, event, committed=None):
        binding = dict(pivot_mm=document, hinge_id="pin")
        edit = dict(pivot_mm=event, hinge_id="pin")
        commit = dict(pivot_mm=event if committed is None else committed)
        audit.check_drag_binding(edit, binding, commit)

    for design in ([220, 169, 0], [20, 30, 0], [13.625, 17.1875, 0]):
        compare(design, list(map(float, design)))
    for pivot, event in (
        ([True, 30, 0], [1.0, 30.0, 0.0]),
        ([1, 30, False], [1.0, 30.0, 0.0]),
        ([1, 30, 0], [1.0, 30.0, False]),
        ([1, 30, 0], [1.0, 30.0, 0]),
        ([1, 30, 0], [1.0, 30.0, 1e-16]),
        ([1, 30], [1.0, 30.0]),
        ((1, 30, 0), [1.0, 30.0, 0.0]),
        ([2**53+1, 30, 0], [float(2**53+1), 30.0, 0.0]),
        ([float("inf"), 30, 0], [float("inf"), 30.0, 0.0]),
    ):
        with pytest.raises(ValueError, match="pivot_mm"):
            compare(pivot, event)
    with pytest.raises(ValueError, match="pivot_mm"):
        compare([1, 30, 0], [1.0, 30.0, 0.0], [1.0, 30.0, False])
    with pytest.raises(ValueError, match="revision"):
        audit.same({"revision": 1.0}, {"revision": 1}, ("revision",), "trial")


def test_replay_checks_event_types_before_filtering_or_truth_tests(tmp_path):
    from audit_m22 import SIMULATION, audit_history
    from check_viewer import check_shutdown

    rows = trial()
    for row in rows[1:]:
        row["revision"] += 1
        row["generation"] += 1
        if row["event"] == "result":
            row.update(result_revision=2, result_generation=2)
    rows[1:1] = [
        dict(event="sketch_point", run=0, revision=1, generation=0, index=0, point_mm=[0.0, 0.0, 0.0]),
        dict(event="sketch_closed", run=0, revision=1, generation=0,
             outline_mm=[[0.0, 0.0], [120.0, 0.0], [0.0, 90.0]]),
        dict(event="build_begin", run=0, revision=1, generation=0, job_id=1),
        dict(event="commit", run=0, revision=2, generation=1, base_revision=1),
        dict(event="build_result", run=0, revision=2, generation=1, job_id=1, applied=True),
    ]
    rows[7:7] = [dict(event="present", run=1, revision=2, generation=2, time_us=t,
                      primary_finished=False) for t in (250, 499000, 750000)]
    for i, row in enumerate(rows, 1):
        row.update(event_number=i, wall_ms=i)
    check_shutdown(rows)
    accepted = []
    for index, field, value in (
        (1, "point_mm", [0.0, 0.0, False]), (1, "index", False),
        (2, "outline_mm", [[False, 0.0], [120.0, 0.0], [0.0, 90.0]]),
        (3, "job_id", True), (4, "base_revision", True),
        (5, "applied", 1), (8, "primary_finished", 0),
    ):
        altered = rows.copy()
        altered[index] = dict(rows[index], **{field: value})
        try:
            check_shutdown(altered)
        except ValueError as exc:
            assert field in str(exc)
        else:
            accepted.append(field)

    ready = dict(rows[0], sample_mode=False, design_state="empty")
    shutdown = [dict(event=kind, event_number=i, wall_ms=i, run=0, revision=1, generation=1)
                for i, kind in enumerate(("closing_begin", "close"), 2)]
    (tmp_path / "events.jsonl").write_text("\n".join(map(json.dumps, [ready, *shutdown])))
    from audit_m22 import hash_text

    design = dict(
        revision=1, state="empty", work_id=ready["work_id"], sample_mode=False,
        design={}, simulation=SIMULATION,
        design_fingerprint=hash_text("{}"),
        simulation_fingerprint=hash_text(json.dumps(SIMULATION, separators=(",", ":"))),
        experiment_fingerprint=hash_text(json.dumps({"design": {}, "simulation": SIMULATION}, separators=(",", ":"))),
    )
    initial = tmp_path / "design-r1.json"
    initial.write_text(json.dumps(design))
    assert audit_history(tmp_path, allow_edits=True) == []
    design["simulation"] = dict(SIMULATION, gravity_m_s2=[False, -9.81, 0])
    initial.write_text(json.dumps(design))
    try:
        audit_history(tmp_path, allow_edits=True)
    except ValueError as exc:
        assert "simulation" in str(exc)
    else:
        accepted.append("gravity_m_s2")
    assert not accepted


def test_legacy_sample_flag_structured_evaluation_and_ledger_guards():
    import check_m22_replay

    eval_fn = check_m22_replay.evaluate_replay_result
    expected_ids = ["r-1", "r-2", "r-3", "h-1", "h-2", "h-3"]
    good_idx = {
        "complete": False,
        "first_mismatch": (
            "session 17974106551758303-23500 1-d09_heptagon_regression event 7: "
            "explicit sample session (sample_mode=True) ready.design_state expected "
            "'hinged' or 'invalid', actual 'empty'"
        ),
        "required": expected_ids,
        "verified": ["r-1", "r-2", "r-3"],
        "unverified": ["h-1", "h-2", "h-3"],
        "unassigned": [],
    }
    expectation = check_m22_replay.sample_flag_expectation(7)
    assert eval_fn(1, good_idx, expected_ids, expectation=expectation,
                   expected_verified=["r-1", "r-2", "r-3"], expected_unverified=["h-1", "h-2", "h-3"]) is True
    # Wrong event number (event 70 must not match event 7).
    bad_ev = dict(good_idx, first_mismatch=good_idx["first_mismatch"].replace("event 7:", "event 70:"))
    assert eval_fn(1, bad_ev, expected_ids, expectation=expectation,
                   expected_verified=["r-1", "r-2", "r-3"], expected_unverified=["h-1", "h-2", "h-3"]) is False
    # Unrelated sample_mode error must NOT pass.
    bad_msg = dict(good_idx, first_mismatch="session 1 x event 7: present.sample_mode expected False, actual True")
    assert eval_fn(1, bad_msg, expected_ids, expectation=expectation,
                   expected_verified=["r-1", "r-2", "r-3"], expected_unverified=["h-1", "h-2", "h-3"]) is False
    # Arbitrary exit 1 without matching diagnostic must NOT pass.
    assert eval_fn(1, dict(good_idx, first_mismatch="KeyError: 'x'"), expected_ids, expectation=expectation,
                   expected_verified=["r-1", "r-2", "r-3"], expected_unverified=["h-1", "h-2", "h-3"]) is False
    # Corrupted multi-run ledger (failed run entered verified) must NOT pass.
    bad_ledger = dict(good_idx, verified=["r-1", "r-2", "r-3", "h-1"], unverified=["h-2", "h-3"])
    assert eval_fn(1, bad_ledger, expected_ids, expectation=expectation,
                   expected_verified=["r-1", "r-2", "r-3"], expected_unverified=["h-1", "h-2", "h-3"]) is False



