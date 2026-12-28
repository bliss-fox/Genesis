"""Optional cross-model audit for P1b, P1c, P7 and the sliding receiver (MuJoCo 3.17.0).

No package is required by Genesis or its normal test suite. Run this in a
separate Python environment with pytest and mujoco installed. Contact response
is intentionally different from Chrono. Neither model is calibrated.
"""

import argparse
import csv
from itertools import product
import json
from math import hypot, isclose, prod
from pathlib import Path
from tempfile import TemporaryDirectory
import xml.etree.ElementTree as ET

import mujoco as mj
import numpy as np

from test_stage4_automation_ai import run_cli
from verify_handoff_matrix import EXAMPLES, configure_case, read_json, recalculate
from verify_handoff_solvers import cases


def vec(values):
    return " ".join(format(float(x), ".17g") for x in values)


def save(path, data):
    with path.open("x", encoding="utf8") as f:
        json.dump(data, f, ensure_ascii=False, allow_nan=False, separators=(",", ":"))


def read_boxes(request):
    # OCCT computes masses/inertias on the original bodies. STEP re-import
    # supplies placed bounds only, never a substitute material or joint.
    with TemporaryDirectory(prefix="genesis-boxes-") as temp:
        work = str(Path(temp) / "original.genesis.json")
        step = str(Path(temp) / "shape.step")
        run_cli("--save-work", "-", work, stdin_json=request)
        parts = run_cli("--load-work", work)["parts_geometry"]
        run_cli("--export-step", "-", step, stdin_json=request)
        solids = run_cli("--import-step", step)["parts"]
    boxes = {}
    for info, p, s in zip(parts, request["design"]["parts"], solids, strict=True):
        assert info["part_id"] == p["id"] and p["collision_shape"] == "box"
        assert info["brep_valid"] and s["brep_valid"] and info["solid_count"] == 1
        assert p["pose"]["rotation_deg"] == 0
        spans = np.subtract(s["bbox_max_mm"], s["bbox_min_mm"])
        assert isclose(prod(spans), info["volume_mm3"], rel_tol=1e-10)
        np.testing.assert_allclose(s["com_mm"], np.multiply(info["com_m"], 1000), atol=1e-9, rtol=0)
        np.testing.assert_allclose(info["local_com_m"], 0, atol=1e-12, rtol=0)
        inertia = np.array(info["inertia_kg_m2"])
        np.testing.assert_allclose(inertia, np.diag(inertia.diagonal()), atol=1e-15, rtol=0)
        boxes[p["id"]] = (np.array(info["com_m"]), spans / 2000, info["mass_kg"], inertia.diagonal())
    return boxes


def mjcf(request, boxes, tc):
    d = request["design"]
    sim = request["simulation"]
    root = ET.Element("mujoco", model="handoff-audit")
    ET.SubElement(root, "compiler", inertiafromgeom="false", angle="radian")
    ET.SubElement(root, "option", timestep=str(sim["step_us"] / 1e6), gravity=vec(sim["gravity_m_s2"]),
                  integrator="Euler", solver="Newton", cone="elliptic", iterations="100", tolerance="1e-10")
    world = ET.SubElement(root, "worldbody")
    bodies = {}
    parts = {p["id"]: p for p in d["parts"]}
    for key, (position, half, mass, inertia) in boxes.items():
        at_rest = key == "part-table"
        if at_rest:
            body = world
        else:
            is_gate = key == "part-gate"
            offset = position - boxes["part-push"][0] if is_gate else position
            parent = bodies["part-push"] if is_gate else world
            body = ET.SubElement(parent, "body", name=key, pos=vec(offset))
            ET.SubElement(body, "inertial", pos="0 0 0", mass=str(mass), diaginertia=vec(inertia))
            if key == "part-payload":
                ET.SubElement(body, "freejoint", name=key)
            else:
                joint, = [j for j in d["connections"] if j["part_b_id"] == key]
                assert joint["type"] == "prismatic" and joint["axis"] == ([0, 0, 1] if is_gate else [1, 0, 0])
                load, = [v for v in [d["load"], *d.get("loads", [])] if joint["id"] == v["connection_id"]]
                assert load["enabled"]
                k = 0
                if key == "part-push" and "springs" in d:
                    # Collinear, at its rest length when the X slide is at zero.
                    spring, = d["springs"]
                    a = np.add(boxes["part-table"][0] * 1000, spring["local_anchor_a_mm"])
                    b = np.add(position * 1000, spring["local_anchor_b_mm"])
                    np.testing.assert_allclose(b - a, [spring["rest_length_mm"], 0, 0], atol=1e-10)
                    assert spring["damping"] == 0 and spring["type"] == "linear"
                    k = spring["stiffness"]
                ET.SubElement(body, "joint", name=joint["id"], type="slide", axis=vec(joint["axis"]),
                              damping=str(load["damping_n_s_per_m"]), stiffness=str(k), limited="true",
                              range=vec(np.array(joint["limits_mm"]) / 1000))
        bodies[key] = body
        ET.SubElement(body, "geom", name=key, type="box", size=vec(half),
                      pos=vec(position) if at_rest else "0 0 0", contype="0", conaffinity="0")
    contact = ET.SubElement(root, "contact")
    for key in boxes:
        if key == "part-payload":
            continue
        mu = min(parts[name]["contact_material"]["sliding_friction"] for name in [key, "part-payload"])
        ET.SubElement(contact, "pair", geom1=key, geom2="part-payload", condim="3",
                      friction=vec([mu, mu, 0, 0, 0]), solref=vec([tc / 1000, 1]))
    return ET.tostring(root, encoding="unicode")


def simulate(request, xml):
    model = mj.MjModel.from_xml_string(xml)
    data = mj.MjData(model)
    design = request["design"]
    step = request["simulation"]["step_us"]
    count = request["simulation"]["steps"]
    push = design["drive"]
    assert push["enabled"] and push["direction"] == 1
    cutoff = round(push["cutoff_time_s"] * 1e6)
    assert cutoff % step == 0
    gate = "controller" in design
    state = "TRANSFER" if gate else ""
    if gate:
        scan = design["controller"]["scan_period_us"]
        limit_x, limit_z = [s["threshold"] for s in design["sensors"]]
        assert scan % step == 0 and (limit_x, limit_z) == (110, 32)
        assert [s["name"] for s in design["controller"]["states"]] == ["TRANSFER", "OPEN", "CLEAR"]
        assert design["drives"][0]["direction"] == 1 and design["drives"][0]["enabled"]
    samples = []
    payload = data.joint("part-payload")
    x = data.joint("conn-push")
    z = data.joint("conn-gate") if gate else None
    stop = data.joint("conn-catch") if "part-catch" in [p["id"] for p in design["parts"]] else None
    first_motion = None
    max_stroke = 0.0
    opened = cleared = z750 = None
    penetration = 0.0
    for index in range(count + 1):
        us = index * step
        assert isclose(data.time, us * 1e-6, abs_tol=1e-10)
        samples.append(dict(time_us=us, com_mm=(payload.qpos[:3] * 1000).tolist(),
                            velocity_mm_s=(payload.qvel[:3] * 1000).tolist()))
        # Model the example's two switches using this engine's own displacement.
        # Commands are held from the committed sample until the next 2 ms scan.
        if gate and us % scan == 0:
            if state == "TRANSFER" and x.qpos[0] * 1000 >= limit_x:
                state, opened = "OPEN", us
            elif state == "OPEN" and z.qpos[0] * 1000 >= limit_z:
                state, cleared = "CLEAR", us
        if gate and us == 750000:
            z750 = float(z.qpos[0] * 1000)
        if stop is not None:
            if first_motion is None and abs(stop.qvel[0]) * 1000 > 0.01:
                first_motion = us
            max_stroke = max(max_stroke, float(stop.qpos[0]) * 1000)
        if index == count:
            break
        x.qfrc_applied[0] = push["force_n"] if us < cutoff else 0
        if gate:
            z.qfrc_applied[0] = design["drives"][0]["force_n"] if state == "OPEN" else 0
        mj.mj_step(model, data)
        if data.ncon:
            penetration = max(penetration, -float(data.contact.dist.min()) * 1000)
    assert not data.warning.number.any()
    stats = dict(open_us=opened, clear_us=cleared, z750_mm=z750, peak_penetration_mm=penetration)
    if stop is not None:
        stats.update(stop_first_motion_us=first_motion, stop_max_stroke_mm=max_stroke)
    return samples, stats


def audit(output, family, case, step, request, times):
    folder = output / f"{family}-{case}-{step}us"
    folder.mkdir()
    base = folder / "model.json"
    questions = folder / "questions.json"
    save(base, request)
    official = request["target"]["handoff"]
    rules = {"delivery": official["rule"]}
    if family == "catch":
        original = read_json(EXAMPLES / "handoff-catch-questions.json")["questions"]
        assert original["forward_37"] == official["rule"]
        rules["settled"] = original["settled"]
    save(questions, dict(part_id=official["part_id"], questions=rules))
    prediction = run_cli("--study-handoff", str(base), str(questions))
    assert prediction["status"] == "completed" and prediction["original_evaluation"]["physics_status"] == "passed"
    native = prediction["explorations"]["delivery"]["status"]
    assert native in ("passed", "failed")
    boxes = read_boxes(request)
    for tc in times:
        xml = mjcf(request, boxes, tc)
        (folder / f"model-{tc}ms.xml").write_text(xml, encoding="utf8")
        points, gate = simulate(request, xml)
        file = folder / f"external-{tc}ms.json"
        doc = dict(format="genesis.handoff.observations", format_version=1, part_id=official["part_id"],
                   experiment_fingerprint=prediction["experiment_fingerprint"],
                   source=dict(kind="simulation", name=f"MuJoCo {mj.__version__} / {tc} ms",
                               run_id=f"{folder.name}-{tc}ms"),
                   point="world_com", time_zero="trial_start", step_us=step, samples=points)
        save(file, doc)
        comparison = run_cli("--review-handoff", str(base), str(questions), str(file))
        save(folder / f"review-{tc}ms.json", comparison)
        assert comparison["status"] == "completed" and not comparison["source_verified"]
        item = comparison["checks"]["delivery"]
        assert item["model"] == prediction["explorations"]["delivery"] and not item["sampling_sensitive"]
        result = item["external"]
        samples = [(s["time_us"], *s["com_mm"], s["velocity_mm_s"][0], hypot(*s["velocity_mm_s"])) for s in points]
        compact = {**result, **result["window"], "window_status": result["window"]["status"], "status": result["status"]}
        ok = recalculate(samples, step, official["rule"], compact)
        assert (ok == (native == "passed")) == (item["comparison"] == "same")
        if "settled" in rules:
            after = comparison["checks"]["settled"]
            assert after["model"] == prediction["explorations"]["settled"] and not after["sampling_sensitive"]
            check = after["external"]
            converted = {**check, **check["window"], "window_status": check["window"]["status"], "status": check["status"]}
            parked = recalculate(samples, step, rules["settled"], converted)
            assert parked == (check["status"] == "passed")
            local = after["model"]["status"]
            assert local in ("passed", "failed") and (parked == (local == "passed")) == (after["comparison"] == "same")
            rule = rules["settled"]
            window = [s for s in samples if rule["start_us"] <= s[0] <= rule["start_us"] + rule["duration_us"]]
            gate.update(native_settled=local, external_settled=check["status"],
                        native_joint=native == local == "passed", external_joint=ok and parked,
                        hold_x_min_mm=min(s[1] for s in window), hold_x_max_mm=max(s[1] for s in window),
                        hold_max_speed_mm_s=max(s[5] for s in window))
        yield dict(family=family, case=case, step_us=step, contact_ms=tc, native=native, external=result["status"],
                   arrival_ms=result["arrival_us"] / 1000, arrival_delta_ms=item["arrival_delta_us"] / 1000,
                   observation=result["window"]["status"], receipt=result["receive_status"],
                   peak_vx_mm_s=max(s[4] for s in samples), x800_mm=samples[800000 // step][1],
                   x900_mm=samples[900000 // step][1], min_receive_vx_mm_s=min(
                       s[4] for s in samples[800000 // step:900000 // step + 1]), **gate,
                   peak_x_delta_mm=comparison["peak_deltas"]["x_mm"]["delta"],
                   experiment_fingerprint=prediction["experiment_fingerprint"])


def runs(mode):
    if mode == "catch":
        plan = read_json(EXAMPLES / "handoff-catch-plan.json")
        combinations = product(plan["models"], plan["density_pct"], plan["static_friction"], plan["step_us"])
        for i, (model, pct, mu, step) in enumerate(combinations):
            req = configure_case(model, pct, mu, plan["sliding_ratio"], step)
            yield "catch", f"row{i}", step, req, [4, 8]
        return
    if mode == "refine":
        # After the gap study: does the 12 ms setting still overshoot in
        # the fast corner when we refine the 50 us step independently?
        plan = read_json(EXAMPLES / "handoff-short-tolerance.json")
        model, = [m for m in plan["models"] if m["id"] == "S3"]
        for step in [1000, 500, 250, 125, 100, 50, 40, 25, 20]:
            req = configure_case(model, 95, 0.0025, plan["sliding_ratio"], step)
            yield "P1c", "S3", step, req, [12]
        return
    if mode == "selected":
        for family, case, step, solver, request in cases():
            if solver == "chrono_bb":
                yield family, case, step, request, [4, 8]
        return
    for family, name in [("P1b", "trim"), ("P1c", "short"), ("P7", "gate")]:
        if mode == "gap" and family != "P1c":
            continue
        plan = read_json(EXAMPLES / f"handoff-{name}-tolerance.json")
        combinations = product(plan["models"], plan["density_pct"], plan["static_friction"], plan["step_us"])
        for i, (model, pct, mu, step) in enumerate(combinations):
            req = configure_case(model, pct, mu, plan["sliding_ratio"], step)
            if mode == "grid":
                yield family, f"row{i}", step, req, [4, 8]
            elif step == 250:
                # Axial fixture offset, with identical slide travel, stroke,
                # material and workpiece pose. Retain both original end cases.
                d = req["design"]
                push, = [p for p in d["parts"] if p["id"] == "part-push"]
                anchor = d["connections"][0]["local_anchor_a_mm"]
                assert anchor == push["pose"]["position_mm"] and anchor[0] == -75.2
                for x, tag in [(-75.1, "smaller"), (-75.2, "nominal"), (-75.3, "larger")]:
                    anchor[0] = push["pose"]["position_mm"][0] = x
                    yield family, f"row{i}-{tag}", step, req, [4, 6, 8]
            if mode == "gap" and ((model["id"] == "S2" and (pct, mu) == (105, 0.02)) or
                                  (model["id"] == "S3" and (pct, mu) == (95, 0.0025))):
                yield family, f"row{i}-stress", step, configure_case(model, pct, mu, plan["sliding_ratio"], step), [2, 10, 12]


if __name__ == "__main__":
    if not __debug__:
        raise RuntimeError("Assertions must be enabled to verify results")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", required=True, type=Path, help="New directory for model, external samples and reports")
    parser.add_argument("--mode", choices=["selected", "grid", "gap", "refine", "catch"], default="selected")
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    rows = []
    for case in runs(args.mode):
        for row in audit(args.out, *case):
            rows.append(row)
            print(*list(row.values())[:9], flush=True)
    with (args.out / "results.csv").open("x", encoding="utf-8-sig", newline="") as dest:
        writer = csv.DictWriter(dest, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    print(f"MuJoCo {mj.__version__} independently checked {len(rows)} cases")
