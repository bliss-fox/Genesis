"""A passing observation must not hide a reversal during a separate downstream window."""

from copy import deepcopy
from decimal import Decimal
from fractions import Fraction
import json

import pytest

from test_stage4_automation_ai import ROOT, run_cli

EXAMPLES = ROOT / "native/world/examples"
GATE = EXAMPLES / "handoff-gate.json"
QUESTIONS = EXAMPLES / "handoff-release-questions.json"
RELEASE = EXAMPLES / "handoff-release.json"


def gate() -> dict:
    return json.loads(GATE.read_text(encoding="utf8"))


def test_downstream_witnesses_distinguish_upstream_success_and_reversal(tmp_path) -> None:
    plan = json.loads(RELEASE.read_text(encoding="utf8"))
    model, = [m for m in plan["models"] if m["id"] == "P6"]
    plan.update(models=[model], static_friction=[0.005], step_us=[1000, 250])
    for filename in (plan["questions_file"], model["file"]):
        (tmp_path / filename).write_bytes((EXAMPLES / filename).read_bytes())
    path = tmp_path / "plan.json"
    path.write_text(json.dumps(plan), encoding="utf8")
    report = run_cli("--compare-handoffs", str(path))
    summary = report["all_models"]["forward_40"]
    assert summary["received"] == 0 and summary["window_passed"] == 2
    w = summary["witnesses"]
    assert w["first_receive_failure_row"] == 0
    assert w["min_vx_mm_s"]["value"] > 0 > w["receive_min_vx_mm_s"]["value"]
    for name in ["min_vx_mm_s", "x_high_mm"]:
        value, row = min((entry["checks"]["forward_40"]["receive"]["margins"][name], entry["index"])
                         for entry in report["rows"])
        assert w[f"receive_{name}"] == {"row": row, "value": value}


def test_receiving_station_exposes_reversal_without_rewriting_original_exit() -> None:
    report = run_cli("--compare-handoffs", str(RELEASE), "--row", "21")
    q = report["explorations"]
    assert q["late_trigger"]["status"] == report["original_evaluation"]["target_status"] == "passed"
    delivery = q["forward_40"]
    assert delivery["exit_status"] == delivery["window"]["status"] == "passed"
    assert delivery["status"] == delivery["receive_status"] == "failed"
    assert delivery["trigger_search"]["blocked_by"] == "receive_status"
    assert not delivery["trigger_search"]["ranges_mm"]
    first = delivery["receive"]["first_violation"]
    assert first["reason"] == "vx_too_low" and first["time_us"] == 800000
    assert first["velocity_mm_s"][0] < 0
    assert first["com_mm"][0] > 65 > delivery["final"]["com_mm"][0]
    assert q["extended_40"]["receive"]["margins"]["x_low_mm"] < 0


def test_stronger_gate_and_weaker_gate_both_report_clear_but_only_one_delivers() -> None:
    for index, result in ((30, "passed"), (39, "failed")):
        study = run_cli("--compare-handoffs", str(RELEASE), "--row", str(index))
        assert study["plc_final_state"] == "CLEAR"
        assert study["original_evaluation"]["physics_status"] == "passed"
        assert study["original_evaluation"]["target_status"] == result
        q = study["explorations"]
        assert q["late_trigger"]["status"] == "passed"
        assert q["forward_40"]["status"] == q["forward_40"]["receive_status"] == result
        assert q["forward_40"]["trigger_search"]["ranges_mm"] == q["forward_37"]["trigger_search"]["ranges_mm"]


def test_short_pulse_keeps_the_same_question_and_has_a_distinct_trigger_boundary() -> None:
    req = json.loads((EXAMPLES / "handoff-short.json").read_text(encoding="utf8"))
    old = json.loads((EXAMPLES / "handoff-trim.json").read_text(encoding="utf8"))
    assert req["target"] == old["target"] and req["simulation"] == old["simulation"]
    assert req["design"]["bom"] == old["design"]["bom"]
    assert req["design"]["drive"]["cutoff_time_s"] == 0.55
    for index, passes40 in ((23, True), (26, False)):
        study = run_cli("--compare-handoffs", str(EXAMPLES / "handoff-short-tolerance.json"), "--row", str(index))
        q = study["explorations"]
        assert study["original_evaluation"]["target_status"] == q["forward_37"]["status"] == "passed"
        assert (q["forward_40"]["status"] == "passed") == passes40
        assert q["forward_37"]["receive"] == q["forward_40"]["receive"]


def test_extended_study_and_legacy_target_agree_on_every_original_frame() -> None:
    # Observe longer without altering the source conditions or its own target.
    extended = run_cli("--compare-handoffs", str(RELEASE), "--row", "21")
    base = run_cli("--study-handoff", str(EXAMPLES / "handoff-carriage.json"), str(QUESTIONS))
    assert extended["target"] == base["target"]
    assert extended["samples"][:801] == base["samples"]
    assert base["explorations"]["forward_40"]["status"] == "not_checked"
    assert base["explorations"]["forward_40"]["receive_status"] == "not_checked"
    assert base["explorations"]["forward_40"]["required_until_us"] == 900000
    assert base["explorations"]["extended_40"]["required_until_us"] == 1000000
    assert base["explorations"]["forward_40"]["trigger_search"]["status"] == "not_checked"
    assert len(extended["samples"]) == 1001 and len(base["samples"]) == 801


def test_receiver_edits_and_relabelled_v9_work_do_not_reuse_old_results(tmp_path) -> None:
    req = gate()
    archive = tmp_path / "验收.genesis.json"
    assert run_cli("--save-work", str(GATE), str(archive))["format_version"] == 9
    old = run_cli("--assembly", str(archive))
    assert old["evaluation"]["target_status"] == "passed"
    req["target"]["handoff"]["rule"]["receive"]["min_vx_mm_s"] = 500
    new = run_cli("--assembly", "-", stdin_json=req)
    assert new["evaluation"]["target_status"] == "failed"
    assert new["records"][0]["snapshots"] == old["records"][0]["snapshots"]
    assert new["records"][0]["experiment_fingerprint"] != old["records"][0]["experiment_fingerprint"]
    doc = json.loads(archive.read_text(encoding="utf8"))
    doc["target"] = req["target"]
    error = run_cli("--assembly", "-", stdin_json=doc, expect_ok=False)
    assert not error["records"] and "指纹" in error["diagnostic"]


@pytest.mark.parametrize("change", [
    {"start_us": 0}, {"trigger_x_mm": 1}, {"delay_range_us": [0, 1000, 1000]},
    {"duration_us": 1501}, {"receive": {}}, {"exit_at_us": 900000}, {"max_speed_mm_s": 0},
    {"x_mm": [120, 100]}, {"min_vx_mm_s": False},
])
def test_receiver_is_strict_and_cannot_smuggle_a_second_clock(change) -> None:
    req = gate()
    req["target"]["handoff"]["rule"]["receive"].update(change)
    error = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert not error["records"] and error["diagnostic"]


def test_no_exit_or_incomplete_receiver_never_passes() -> None:
    req = gate()
    original = deepcopy(req["target"]["handoff"]["rule"])
    del req["target"]["handoff"]["rule"]["exit_at_us"]
    error = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert "exit_at_us" in error["diagnostic"] and not error["records"]
    req["target"]["handoff"]["rule"] = original
    req["simulation"]["steps"] = 899
    report = run_cli("--assembly", "-", stdin_json=req, expect_ok=False)
    assert report["evaluation"]["physics_status"] == "passed"
    assert report["evaluation"]["target_status"] == "not_checked"
    assert report["evaluation"]["outcome"] == "not_checked"


def test_occt_carriage_mass_centroid_and_inertia_against_rectangular_sections() -> None:
    geometry = run_cli("--compile-part", str(EXAMPLES / "handoff-carriage.json"))["geometry"]
    item, = [g for g in geometry if g["part_id"] == "part-push"]
    assert item["brep_valid"] and item["solid_count"] == 1 and "OCCT" in item["backend"]
    # Subtract the open notch from the outer prism. Both are centred on X=-50.
    sections = [(71, 29, Fraction(11, 2)), (31, 24, Fraction(3))]
    volumes = [width * height * 30 * sign for (width, height, y), sign in zip(sections, [1, -1])]
    centroid_y = sum(v * y for v, (_, _, y) in zip(volumes, sections)) / sum(volumes)
    assert item["volume_mm3"] == pytest.approx(sum(volumes), rel=1e-12)
    assert item["mass_kg"] == pytest.approx(float(Fraction(sum(volumes) * 2700, 10**9)), rel=1e-12)
    assert item["com_m"] == pytest.approx([-0.05, float((centroid_y + Fraction(201, 10)) / 1000), 0], abs=1e-12)
    expected = [Fraction(0)] * 3
    for volume, (width, height, y) in zip(volumes, sections):
        coeff = Fraction(volume * 2700, 12 * 10**15)
        offset = 12 * (y - centroid_y) ** 2
        expected[0] += coeff * (height**2 + 30**2 + offset)
        expected[1] += coeff * (width**2 + 30**2)
        expected[2] += coeff * (height**2 + width**2 + offset)
    for i, row in enumerate(item["inertia_kg_m2"]):
        for j, value in enumerate(row):
            assert value == pytest.approx(float(expected[i]) if i == j else 0, abs=1e-14)


def z_span_mm(body: dict, halves: tuple[int, int, int]) -> tuple[Decimal, Decimal]:
    # Project the actual oriented boxes onto world Z, including workpiece yaw.
    w, x, y, z = [Decimal(str(a)) for a in body["rotation_wxyz"]]
    rz = (2 * (x * z - w * y), 2 * (y * z + w * x), 1 - 2 * (x*x + y*y))
    extent = sum(abs(c) * length for c, length in zip(rz, halves))
    centre = Decimal(str(body["com_m"][2])) * 1000
    return centre - extent, centre + extent


@pytest.mark.parametrize("force,damping", [(3, 6), (2.7, 6.6), (3.3, 5.4)])
def test_gate_clears_the_body_before_return_and_stays_clear(force, damping) -> None:
    req = gate()
    req["design"]["drives"][0]["force_n"] = force
    req["design"]["loads"][0]["damping_n_s_per_m"] = damping
    report = run_cli("--assembly", "-", stdin_json=req)
    assert report["evaluation"]["target_status"] == "passed"
    frames = report["records"][0]["snapshots"]
    assert frames[749]["drive"]["actual_force_n"] == 4.3 and frames[750]["drive"]["actual_force_n"] == 0
    for s in frames[750:]:
        g = z_span_mm(s["bodies"]["part-gate"], (10, 9, 15))
        p = z_span_mm(s["bodies"]["part-payload"], (15, 10, 15))
        assert g[0] - p[1] > 3
