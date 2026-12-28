"""From arbitrary pin graphs to independent dynamics and comparable observations."""

from decimal import Decimal
import json
import math
import subprocess

import pytest

from physics_reference import CLI_EXE, ROOT, rk4_four_bar_driven


EXAMPLES = ROOT / "native/world/examples"


def example(name="ink"):
    return json.loads((EXAMPLES / f"linkage-{name}.json").read_bytes())


def cli(payload, *args, mode="--linkage", ok=True):
    p = subprocess.run(
        [CLI_EXE, mode, "-", *args],
        input=payload if isinstance(payload, bytes) else json.dumps(payload).encode(),
        capture_output=True, timeout=120,
    )
    doc = json.loads(p.stdout)
    assert p.returncode == (0 if ok else 1), doc.get("diagnostic", str(doc)[:200])
    return doc


def question(tmp_path, data):
    path = tmp_path / "新问题.json"
    path.write_text(json.dumps(data), encoding="utf-8")
    return path


def prism(sketch, edge):
    """Independently derive the extruded-rectangle properties from the pins."""
    (x1, y1), (x2, y2) = [[Decimal(str(c)) for c in sketch["pins_mm"][i]] for i in edge]
    width, depth, rho = [Decimal(str(sketch[k])) for k in ("width_mm", "thickness_mm", "density_kg_m3")]
    length = ((x2 - x1)**2 + (y2 - y1)**2).sqrt() + width
    volume = length * width * depth
    mass = volume * rho / 10**9
    return dict(
        volume_mm3=float(volume), mass_kg=float(mass),
        iz_com_kg_m2=float(mass * (length**2 + width**2) / (12 * 10**6)),
        com_world_m=(float((x1+x2)/2000), float((y1+y2)/2000)),
    )


def reference(sketch, subdiv):
    return rk4_four_bar_driven(
        *(prism(sketch, edge) for edge in sketch["bars"]),
        *((x/1000, y/1000) for x, y in sketch["pins_mm"]),
        g_m_s2=(0, sketch["gravity_y_m_s2"]), torque_nm=sketch["torque_nm"],
        direction=1, drive_enabled=True, cutoff_s=None,
        damping_out=sketch["damping_nm_s_per_rad"], load_enabled=True,
        step_s=sketch["step_us"] * 1e-6, steps=sketch["steps"], subdiv=subdiv,
    )


@pytest.fixture(scope="module")
def study():
    return cli(example(), "--samples", "--measure", EXAMPLES / "linkage-measure.json")


def test_compiles_occt_geometry_and_example_bom(study):
    assert study["backend"]["name"] == "Project Chrono"
    assert study["backend"]["solver"] == "SparseQR"
    assert study["topology"]["instantaneous_dof"] == 1
    assert study["topology"]["independent_loop_count"] == 1
    assert study["bom"]["project"]["total_instance_count"] == 0
    machined, standard = study["bom"]["example"]["groups"]
    assert (machined["category"], machined["kind_count"], machined["planned_qty_total"]) == ("加工件", 4, 4)
    assert (standard["category"], standard["kind_count"], standard["instance_count"]) == ("标准件", 0, 0)
    for i, row in enumerate(machined["rows"], 1):
        assert row["part_number"] == f"LK-{i:02d}" and row["is_example"] and row["name"]
        assert row["instance_count"] == row["planned_qty"] == 1
    for geom, edge in zip(study["parts_geometry"][1:], example()["bars"], strict=True):
        exact = prism(example(), edge)
        assert geom["backend"].startswith("OCCT") and geom["brep_valid"]
        for key in ("volume_mm3", "mass_kg"):
            assert geom[key] == pytest.approx(exact[key], rel=1e-10)
        assert geom["inertia_kg_m2"][2][2] == pytest.approx(exact["iz_com_kg_m2"], rel=1e-10)
        assert geom["com_m"][:2] == pytest.approx(exact["com_world_m"], abs=1e-12)


def test_all_samples_against_independent_lagrange_rk4(study):
    s = example()
    assert study["sample_count"] == s["steps"]+1
    for i, (sample, ref) in enumerate(zip(study["samples"], reference(s, 5), strict=True)):
        assert sample["time_us"] == i*s["step_us"]
        assert abs(sample["input_deg"] - math.degrees(ref["thetas"][0])) < 0.06
        assert abs(sample["output_deg"] - math.degrees(ref["thetas"][2])) < 0.012
        assert abs(sample["absorbed_j"] - ref["load_work_j"]) < 4e-5
        assert abs(sample["input_j"] - ref["input_work_j"]) < 3e-5
        for j, (a, b) in enumerate(sample["bars_mm"]):
            # Compare each body independently, including both sides of a shared axis.
            for k in (0, 1):
                assert abs((a[k]+b[k])/2 - 1000*ref["coms"][j][k]) < 0.04
            if j:
                assert math.dist(sample["bars_mm"][j-1][1], a) < 0.01


def test_target_failure_survives_new_measurements(study):
    assert study["status"] == "completed"
    ev = study["original_evaluation"]
    assert ev["target_status"] == "failed" and ev["physics_status"] == "passed"
    assert ev["target_evaluation"]["checks"]["min_output_swing_deg"]["actual"] == pytest.approx(38.092, abs=.001)
    timing = study["measurement"]["passages"]
    assert timing["status"] == "measured" and len(timing["pairs"]) == 3
    for pair in timing["pairs"]:
        lo, hi = pair["increasing_over_decreasing"]
        assert pair["status"] == "increasing_slower" and 2.4 < lo < hi < 2.7
    for p in timing["passes"]:
        d0, d1 = p["depart_us"]
        a0, a1 = p["arrive_us"]
        assert p["duration_us"] == [a0-d1, a1-d0]
        angles = [study["samples"][time//400]["output_deg"] for time in (d0,d1,a0,a1)]
        if p["direction"] == "decreasing":
            angles.reverse()
        assert angles[0] <= 10 <= angles[1] and angles[2] <= 35 <= angles[3]
    marker = study["measurement"]["tracer"]
    assert marker["status"] == "measured"
    for p, frame in zip(marker["samples"], study["samples"], strict=True):
        a, b = frame["bars_mm"][1]
        x, y = p["xy_mm"]
        dx, dy = b[0]-a[0], b[1]-a[1]
        assert p["time_us"] == frame["time_us"]
        assert (dx*(x-a[0])+dy*(y-a[1])) / (dx*dx+dy*dy) == pytest.approx(.55)
        assert (dx*(y-a[1])-dy*(x-a[0])) / math.hypot(dx, dy) == pytest.approx(30)


def test_targets_and_pen_do_not_drive_motion(study):
    s = example()
    s.update(min_swing_deg=30, min_input_rotation_deg=720)
    changed = cli(s, "--samples")
    assert changed["samples"] == study["samples"]
    assert changed["original_evaluation"]["target_status"] == "passed"
    assert changed["experiment_fingerprint"] != study["experiment_fingerprint"]
    assert changed["bom"] == study["bom"]


def test_first_pass_does_not_speak_for_all_passes(tmp_path):
    s = example("start")
    one = cli(s, "--measure", question(tmp_path, {"band_deg": [10, 35]}))
    timing = one["measurement"]["passages"]
    assert [p["status"] for p in timing["pairs"]] == [
        "increasing_slower", "decreasing_slower", "decreasing_slower",
    ]
    another = cli(s, "--measure", question(tmp_path, {"band_deg": [10, 40]}))
    assert one["experiment_fingerprint"] == another["experiment_fingerprint"]
    pairs = another["measurement"]["passages"]["pairs"]
    assert len(pairs) == 3 and all(p["status"] == "increasing_slower" for p in pairs)
    skipped = cli(s, "--measure", question(tmp_path, {"band_deg": [10, 35], "from_us": 1_050_000}))
    assert skipped["measurement"]["passages"]["status"] == "not_checked"


def test_passive_branched_chain_and_shared_axis():
    sketch = example("branch")
    sketch["example"] = False
    result = cli(sketch, "--samples")
    assert result["topology"]["instantaneous_dof"] == 4
    assert result["original_evaluation"]["drive_behavior"] == "powered_off"
    assert result["original_evaluation"]["target_status"] == "not_checked"
    assert result["bom"]["project"]["total_instance_count"] == 5
    assert result["bom"]["example"]["total_instance_count"] == 0
    for frame in result["samples"]:
        ab, bc, bd, de = frame["bars_mm"]
        assert frame["input_j"] == 0
        assert math.dist(ab[1], bc[0]) < .01 and math.dist(ab[1], bd[0]) < .01
        assert math.dist(bd[1], de[0]) < .01
    assert result["trajectory"]["load_summary"]["absorbed_work_j"] > 0


def test_editable_work_round_trip(study, tmp_path):
    path = tmp_path / "自由试作.genesis.json"
    saved = cli(example(), path, "--work-id", "pin-test", mode="--save-work")
    assert saved["format_version"] == 8 and saved["part_count"] == 4
    work = json.loads(path.read_bytes())
    assert work["design"]["bom"]["version"] == study["bom"]["bom_version"]
    assert work["work_id"] == "pin-test"
    ref = cli(work, mode="--assembly")
    assert ref["evaluation"] == study["original_evaluation"]
    assert ref["trajectory"] == study["trajectory"]


def test_matched_loads_and_horizons(study):
    d = cli(example(), EXAMPLES / "linkage-probe.json", mode="--challenge-linkage")
    assert d["attempted"] == d["measured"] == 8
    assert d["status"] == "completed"
    early, late = d["windows"]
    assert early["reference"]["experiment_fingerprint"] == study["experiment_fingerprint"]
    assert [w["duration_us"] for w in (early, late)] == [1_300_000, 2_600_000]
    assert early["moves"][0]["finding"] == "reversal"
    assert late["moves"][0]["finding"] == "larger_both"
    for w, expected in [(early, (6.562, -3.124)), (late, (6.562, 6.562))]:
        move = w["moves"][0]
        assert move["position_mm"] == [180, -65]
        for key, delta in zip(("reference", "alternate"), expected):
            row = move[key]
            assert row["original_evaluation"]["target_status"] == "failed"
            assert row["span_deg"] - w[key]["span_deg"] == pytest.approx(delta, abs=.002)
            assert row["half_step_delta_deg"] == pytest.approx(delta, abs=.002)
            assert row["delta_deg"] == pytest.approx(delta, abs=.002)


def test_invalid_trial_is_retained_and_cannot_win(tmp_path):
    s = dict(example(), steps=200)
    q = dict(example("probe"), double_duration=False, offsets_mm=[[-200, 85], [1, 0]], minimum_change_deg=100)
    d = cli(s, question(tmp_path, q), mode="--challenge-linkage", ok=False)
    assert d["status"] == "partial" and d["attempted"] == 6 and d["measured"] == 4
    bad, weak = d["windows"][0]["moves"]
    assert bad["finding"] == "not_checked" and "diagnostic" in bad["reference"]
    assert "span_deg" not in bad["alternate"] and "delta_deg" not in bad["alternate"]
    assert weak["finding"] == "unresolved"


def test_no_fake_result_on_failure(tmp_path):
    query = question(tmp_path, {"band_deg": [10, 35], "tracer": {"bar": 0, "fraction": .4, "normal_mm": 0}})
    tiny = dict(example(), pins_mm=[[0,0],[100,0]], bars=[[0,1]], fixed=[0], input=0, output=0,
                steps=500, step_us=500, torque_nm=1e-5, min_swing_deg=.01)
    for sketch, outcome in [(tiny, "insufficient_power"),
                            (dict(example(), step_us=500, steps=5200), "tolerance_exceeded")]:
        r = cli(sketch, "--samples", "--measure", query, ok=False)
        assert r["original_evaluation"]["outcome"] == outcome
        assert r["status"] == r["original_evaluation"]["target_status"] == "not_checked"
        assert not r["samples"] and r["diagnostic"]
        assert r["measurement"]["passages"]["status"] == "not_checked"
        assert not r["measurement"]["tracer"]["samples"]
    assert "convergence.angle_diff_deg" in r["diagnostic"]


@pytest.mark.parametrize("changes", [
    {"fixed": []}, {"fixed": [0, 0]}, {"fixed": [0, 1]}, {"bars": [[0, 1], [1, 0]]},
    {"bars": [[0, 1], [1, 2], [2, 3], [2, 2]]}, {"input": True}, {"output": -1},
    {"pins_mm": [[0,0],[100,0],[200,0],[300,0]]}, {"pins_mm": [[0,0],[100,0],[100,0],[200,10]]},
    {"bars": [[0,1],[2,3]], "fixed": [0], "output": 0},
    {"format_version": 2}, {"example": "true"}, {"step_us": 0}, {"steps": 20001},
    {"width_mm": -1}, {"torque_nm": 0, "min_input_rotation_deg": 1}, {"min_swing_deg": 0},
    {"motor_speed_rpm": 500}, {"damping_nm_s_per_rad": -1}, {"unknown": None},
])
def test_rejects_unsupported_or_invalid_sketch(changes):
    r = cli(dict(example(), **changes), ok=False)
    assert r["diagnostic"] and r["status"] == r["evaluation"]["target_status"] == "not_checked"


@pytest.mark.parametrize("q", [
    {"tracer": {"bar": 3, "fraction": 0, "normal_mm": 0}},
    {"band_deg": [10, 10]}, {"from_us": 100}, {"band_deg": [0, 20], "from_us": 42},
    {"band_deg": [1, 2], "set_torque": 5},
])
def test_measurement_is_strict(tmp_path, q):
    r = cli(dict(example(), steps=150), "--measure", question(tmp_path, q), ok=False)
    assert r["status"] == "not_checked" and "measurement" not in r


@pytest.mark.parametrize("q", [
    {"pin": -1}, {"pin": 1.5}, {"offsets_mm": []}, {"offsets_mm": [[0,0]]},
    {"offsets_mm": [[1,1],[1,1]]}, {"offsets_mm": [[i,0] for i in range(1,10)]},
    {"test_damping_nm_s_per_rad": 0.026}, {"test_damping_nm_s_per_rad": -0.5},
    {"double_duration": 1}, {"minimum_change_deg": -1}, {"torque_nm": 0},
])
def test_counterexperiment_is_strict(tmp_path, q):
    r = cli(example(), question(tmp_path, dict(example("probe"), **q)), mode="--challenge-linkage", ok=False)
    assert r["status"] == "not_checked" and "windows" not in r


def test_duplicate_keys_rejected():
    bad = b'{"torque_nm": 10, ' + json.dumps(example()).encode()[1:]
    assert cli(bad, ok=False)["status"] == "not_checked"


def test_desktop_canvas_and_worker(study, tmp_path):
    viewer = ROOT / "build/world_viewer"
    p = subprocess.run([viewer / "viewer_linkage_contract.exe", viewer / "examples", tmp_path],
                       capture_output=True, timeout=60)
    assert p.returncode == 0, p.stderr.decode("utf-8", errors="replace")
    assert json.loads(p.stdout) == {"ok": True}
    assert json.loads((tmp_path / "drawing.json").read_bytes()) == example()
    report = json.loads((tmp_path / "readings.json").read_bytes())
    assert report["samples"] == study["samples"]
    assert report["measurement"]["tracer"] != study["measurement"]["tracer"]
    assert report["measurement"]["passages"] == study["measurement"]["passages"]
