"""Audit native Genesis session directories against a fresh run of the same world.dll.

Rates measure returned Present calls, not monitor scan-out. Camera cross-checks are
against projected entity vertices, not a claim about screen-capture pixel colours.
"""

import argparse
from decimal import Decimal
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess
import unicodedata

from recheck_m22 import decode, identical

ROOT = Path(__file__).resolve().parents[1]
CASES = ROOT / "apps/world_viewer/cases"
PIXEL_LIMIT = 2.0
VERDICTS = {
    "start": ("not_checked", "passed"),
    "tee": ("not_checked", "not_checked"),
    "shifted": ("not_checked", "passed"),
    "zero-g": ("not_checked", "incomplete"),
    "wrong-target": ("failed", "passed"),
    "coarse": ("passed", "failed"),
}
FAILURES = {"missing-density": "density", "wrong-pin": "part_id", "zero-axis": "axis",
            "bad-solver": "solver", "extreme-density": "residual"}


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def read(path):
    return decode(path.read_bytes())


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def reference(exe, path):
    proc = subprocess.run([exe, "-"], input=path.read_bytes(), capture_output=True, timeout=90)
    report = decode(proc.stdout)
    require(proc.returncode == int("diagnostic" in report), "headless exit/report mismatch")
    return report


def projection_errors(event, view, pose):
    """Pinhole projection in physical pixels, independent of the renderer's matrices."""
    import numpy as np
    from scipy.spatial.transform import Rotation

    geometry = view["geometry"]
    origin = np.array(geometry["origin_mm"])
    pin = (np.array(view["design"]["hinge"]["pivot_mm"]) - origin) / 1000
    vertices = view["mesh"]["vertices_mm"]
    index = event["vertex_index"]
    require(0 <= index < len(vertices), "invalid feature vertex")
    vertex = np.array(vertices[index]) / 1000
    w, x, y, z = pose["rotation_wxyz"]
    offset = Rotation.from_quat([x, y, z, w]).apply(vertex - geometry["local_com_m"])
    point = np.array(pose["com_m"]) - origin / 1000 + offset

    # Reflect Z into the left-handed camera basis. 'at' is a direction.
    def unit(vector):
        return vector / np.linalg.norm(vector)

    forward = unit(np.array(event["at"]))
    right = unit(np.cross(event["up"], forward))
    up = np.cross(forward, right)
    size = np.array([event["width"], event["height"]])
    focal = size[1] / (2 * math.tan(event["fov"] / 2))
    delta = np.array([pin, point]) * [1, 1, -1] - event["eye"]
    depth = delta @ forward
    require(np.all(depth > 0), "feature behind camera")
    pixels = size / 2 + focal * (delta @ np.array([right, -up]).T) / depth[:, None]
    measured = np.array([event["pin_px"], event["vertex_px"]])
    errors = np.linalg.norm(pixels - measured, axis=1)
    require(np.all(errors <= PIXEL_LIMIT), f"projection error {errors} px at {event['wall_ms']} ms")
    return errors


def _expect(row, where, name, expected):
    actual = row.get(name)
    require(identical(actual, expected),
            f"{where} {row['event']}.{name} expected {expected!r}, actual {actual!r}")


M21_COMMON_KEYS = frozenset({"event", "run", "generation", "revision", "wall_ms"})
M21_EVENT_KEYS = {
    "ready": M21_COMMON_KEYS | {
        "session", "work_id", "hwnd", "wicked", "assist_mode", "provider",
        "test_drag", "gpu", "api", "vsync", "slow_ms", "delay_result_ms", "input_error",
    },
    "start": M21_COMMON_KEYS | {
        "source", "run_id", "work_id", "part_id", "hinge_id", "geometry_key",
        "design_fingerprint", "simulation_fingerprint", "experiment_fingerprint", "pivot_mm",
    },
    "release": M21_COMMON_KEYS | {"reason", "done", "time_us", "skipped"},
    "result": M21_COMMON_KEYS | {
        "result_run", "status", "diagnostic", "result_revision", "result_generation",
        "applied", "evaluation", "trajectory",
    },
    "present": M21_COMMON_KEYS | {
        "time_us", "done", "primary_finished", "published", "skipped", "target_hz",
        "width", "height", "dpi", "state", "mouse_px", "hover", "selected",
        "evaluation", "trajectory", "assist_mode", "suggestion_id", "suggestion_mm",
        "suggestion_px", "edit_mode", "edit_error", "pivot_mm", "draft_id", "seq",
        "draft_mm", "draft_px", "request_id", "received_moves", "free_marker_bounds",
        "free_readout_rect", "suggestion_rect", "candidate_marker_bounds",
        "origin_label_rect", "fixed_hud_rects", "layout_ms", "layout_avoided",
        "candidate_visible", "candidate_occluded", "candidate_acceptable",
        "suppression_reason", "field", "buffer", "composing", "com_m", "rotation_wxyz",
        "at", "axis_px", "com_px", "eye", "fov", "gravity_px", "overlays", "pin_px",
        "up", "vertex_index", "vertex_px",
    },
    "close": M21_COMMON_KEYS,
    "pick": M21_COMMON_KEYS | {"x", "y", "id"},
    "pointer_up": M21_COMMON_KEYS | {"x", "y", "grabbed"},
    "edit_begin": M21_COMMON_KEYS | {
        "work_id", "part_id", "hinge_id", "geometry_key", "design_fingerprint",
        "simulation_fingerprint", "experiment_fingerprint", "pivot_mm",
        "draft_id", "mode", "grab_mm", "x", "y", "normal",
    },
    "preview": M21_COMMON_KEYS | {"draft_id", "seq", "input_ms", "x", "y", "draft_mm", "injected"},
    "edit_cancel": M21_COMMON_KEYS | {"draft_id", "reason"},
    "edit_reject": M21_COMMON_KEYS | {"draft_id", "reason"},
    "commit": M21_COMMON_KEYS | {
        "work_id", "part_id", "hinge_id", "geometry_key", "design_fingerprint",
        "simulation_fingerprint", "experiment_fingerprint", "pivot_mm",
        "action", "source", "request_id", "base_revision", "draft_id",
    },
    "key_message": M21_COMMON_KEYS | {"message", "vk", "scan", "count", "repeat", "ime_vk", "layout"},
    "text_message": M21_COMMON_KEYS | {"message", "value", "flags"},
    "assist_mode": M21_COMMON_KEYS | {"assist_mode"},
    "assist_preference": M21_COMMON_KEYS | {"draft_id", "preference"},
    "assist_request": M21_COMMON_KEYS | {
        "work_id", "part_id", "hinge_id", "geometry_key", "design_fingerprint",
        "simulation_fingerprint", "experiment_fingerprint", "assist_mode", "base_revision",
        "candidate_version", "candidates", "context", "context_fingerprint", "draft_id",
        "interaction_generation", "provider", "request_id", "seq", "stable_ms", "timeout_ms",
    },
    "assist_reply": M21_COMMON_KEYS | {
        "request_id", "status", "provider", "raw", "model_intent", "inference_ms", "elapsed_ms",
    },
    "assist_visible": M21_COMMON_KEYS | {
        "request_id", "candidate_id", "latency_ms", "request_to_present_ms",
    },
    "assist_invalidate": M21_COMMON_KEYS | {"request_id", "reason", "visible", "pending"},
}
M22_ONLY_EVENT_KINDS = frozenset({
    "closing_begin", "result_revoke", "result_held", "assist_held",
    "build_begin", "build_delivery", "build_result", "build_cancel", "build_held", "build_pickable",
    "gpu_stage", "gpu_retire",
    "creation_begin", "creation_cancel", "creation_reject",
    "sketch_hover", "sketch_point", "sketch_preview", "sketch_pop", "sketch_closed", "sketch_reopen",
    "extrude_preview", "extrude_fields", "material_select",
    "thickness_drag_begin", "thickness_motion", "thickness_drag_end", "thickness_drag_revert",
    "hinge_place_begin", "hinge_preview",
})
M22_SHARED_EXTRA_KEYS = {
    "ready": frozenset({"design_state", "event_number", "sample_mode", "startup_ms"}),
    "start": frozenset({"design_state", "event_number", "geometry_revision"}),
    "commit": frozenset({
        "design_state", "event_number", "formal_part_count", "geometry_revision",
        "hinge_outside_part", "scene_object_count",
    }),
    "edit_begin": frozenset({"design_state", "event_number", "geometry_revision"}),
    "result": frozenset({
        "event_number", "reason", "result_experiment_fingerprint", "result_geometry_key",
        "result_geometry_revision", "result_part_id", "run_id", "work_id",
    }),
    "present": frozenset({
        "body_buffer_bytes", "body_entity", "body_layer", "body_renderable",
        "can_redo", "can_undo", "creation_density_confirmed", "creation_density_kg_m3",
        "creation_density_source", "creation_draft_id", "creation_numeric",
        "creation_points", "creation_received_moves", "creation_seq", "creation_stage",
        "creation_thickness_mm", "design_state", "event_number", "formal_part_count",
        "frame_timing", "geometry_key", "geometry_revision", "hinge_face_side",
        "hinge_id", "hinge_outside_part", "hinge_pinned", "hinge_preview_mm",
        "hinge_readout_rect", "part_id", "sample_mode", "scene_material_count",
        "scene_mesh_count", "scene_object_count", "scene_origin_mm", "status_notice",
        "transient_hud_rects",
    }),
}
M22_BREP_GEOMETRY_KEYS = frozenset({"brep_valid", "solid_count", "volume_mm3"})
VALID_DESIGN_STATES = frozenset({"empty", "part_only", "hinged", "invalid"})
VALID_COMMIT_STATES = frozenset({"empty", "part_only", "hinged"})
FINGERPRINT_KEYS = ("design_fingerprint", "simulation_fingerprint", "experiment_fingerprint")
_SHA256_HEX_RE = re.compile(r"^[0-9a-f]{64}$")
# Matches ICU UCHAR_DEFAULT_IGNORABLE_CODE_POINT + U+2800 check in native/world/src/experiment.cpp:42-97.
_DEFAULT_IGNORABLE_SINGLE = frozenset({
    0x00AD, 0x034F, 0x061C, 0x115F, 0x1160, 0x17B4, 0x17B5, 0x180B, 0x180C, 0x180D, 0x180E, 0x180F,
    0x200B, 0x200C, 0x200D, 0x200E, 0x200F, 0x202A, 0x202B, 0x202C, 0x202D, 0x202E, 0x2060, 0x2061,
    0x2062, 0x2063, 0x2064, 0x2065, 0x2066, 0x2067, 0x2068, 0x2069, 0x206A, 0x206B, 0x206C, 0x206D,
    0x206E, 0x206F, 0x2800, 0x3164, 0xFEFF, 0xFFA0,
})


def _fmt_actual(row, key):
    return "<missing>" if key not in row else repr(row[key])


def _is_sha256_hex(value):
    return type(value) is str and _SHA256_HEX_RE.fullmatch(value) is not None


def _is_default_ignorable(cp):
    return (
        cp in _DEFAULT_IGNORABLE_SINGLE
        or 0xFE00 <= cp <= 0xFE0F
        or 0xFFF0 <= cp <= 0xFFF8
        or 0x1BCA0 <= cp <= 0x1BCA3
        or 0x1D173 <= cp <= 0x1D17A
        or 0xE0000 <= cp <= 0xE0FFF
    )


def _is_valid_native_text(value):
    """Match native/world/src/experiment.cpp validate_utf8_text / visible_base rules."""
    if type(value) is not str or not value:
        return False
    has_visible = False
    for ch in value:
        cp = ord(ch)
        if cp < 0x20 or cp == 0x7F or 0x80 <= cp <= 0x9F or 0xD800 <= cp <= 0xDFFF:
            return False
        cat = unicodedata.category(ch)
        if cat[0] in ("L", "N", "P", "S") and cat not in ("Lm", "Sk") and not _is_default_ignorable(cp):
            has_visible = True
    return has_visible


def _is_finite_vec3(value, *, non_zero=False):
    if not (type(value) is list and len(value) == 3
            and all(type(x) in (int, float) and math.isfinite(x) for x in value)):
        return False
    if non_zero:
        length = math.hypot(value[0], value[1], value[2])
        return math.isfinite(length) and length > 0.0
    return True


def _check_pivot_mm(source, actual, where):
    require(type(source) is list and type(actual) is list and len(source) == len(actual) == 3
            and all(type(x) in (int, float) and type(y) is float and math.isfinite(y) and x == y
                    for x, y in zip(source, actual)),
            f"{where}: pivot_mm mismatch, expected {source!r} as doubles, actual {actual!r}")


def validate_design_artifact(doc, rev, *, path_name, work_id, session_sample_mode, expected_state, where):
    """Layers 1 & 2: Validate an M2.2 design-rN.json schema, fingerprints, and internal referential integrity."""
    require(isinstance(doc, dict), f"{where}: {path_name} R{rev} expected JSON object")
    require(type(doc.get("work_id")) is str and doc["work_id"] == work_id,
            f"{where}: {path_name} R{rev} work_id expected {work_id!r}, actual {_fmt_actual(doc, 'work_id')}")
    require(type(doc.get("revision")) is int and doc["revision"] == rev and rev >= 1,
            f"{where}: {path_name} R{rev} revision expected {rev!r}, actual {_fmt_actual(doc, 'revision')}")
    require("sample_mode" in doc and type(doc["sample_mode"]) is bool
            and (session_sample_mode is None or doc["sample_mode"] is session_sample_mode),
            f"{where}: {path_name} R{rev} sample_mode expected {session_sample_mode!r}, "
            f"actual {_fmt_actual(doc, 'sample_mode')}")
    require("state" in doc and type(doc["state"]) is str and doc["state"] in VALID_COMMIT_STATES
            and (expected_state is None or doc["state"] == expected_state),
            f"{where}: {path_name} R{rev} state expected {expected_state!r}, actual {_fmt_actual(doc, 'state')}")
    for key in FINGERPRINT_KEYS:
        if key not in doc:
            raise ValueError(
                f"{where}: {path_name} R{rev} missing required {key} "
                f"(expected 64-hex SHA-256 string, actual <missing>)"
            )
        require(_is_sha256_hex(doc[key]),
                f"{where}: {path_name} R{rev} {key} expected 64-hex SHA-256 string, actual {doc[key]!r}")
    design_obj = doc.get("design")
    require(isinstance(design_obj, dict), f"{where}: {path_name} R{rev} design expected JSON object")
    sim_obj = doc.get("simulation")
    require(isinstance(sim_obj, dict), f"{where}: {path_name} R{rev} simulation expected JSON object")
    state = doc["state"]
    if state == "empty":
        require(design_obj == {}, f"{where}: {path_name} R{rev} empty state cannot carry design payload")
        require("geometry_revision" not in doc and "geometry_key" not in doc
                and "hinge_outside_part" not in doc and "raw_input" not in doc,
                f"{where}: {path_name} R{rev} empty state cannot carry geometry, raw_input or hinge metadata")
    else:
        part = design_obj.get("part")
        require(isinstance(part, dict) and _is_valid_native_text(part.get("id")),
                f"{where}: {path_name} R{rev} design.part.id expected valid non-blank native ID string, "
                f"actual {_fmt_actual(part, 'id') if isinstance(part, dict) else '<missing>'}")
        part_id = part["id"]
        require(type(doc.get("geometry_revision")) is int and 1 <= doc["geometry_revision"] <= rev,
                f"{where}: {path_name} R{rev} geometry_revision expected int in 1..{rev}, "
                f"actual {_fmt_actual(doc, 'geometry_revision')}")
        require(_is_sha256_hex(doc.get("geometry_key")),
                f"{where}: {path_name} R{rev} geometry_key expected 64-hex SHA-256 string, "
                f"actual {_fmt_actual(doc, 'geometry_key')}")
        if state == "part_only":
            require(set(design_obj.keys()) == {"part"} and "hinge_outside_part" not in doc,
                    f"{where}: {path_name} R{rev} part_only state cannot carry hinge or unexpected design keys")
        else:
            require(set(design_obj.keys()) == {"part", "hinge"},
                    f"{where}: {path_name} R{rev} hinged state design keys expected ['hinge', 'part'], "
                    f"actual {sorted(design_obj.keys())}")
            hinge = design_obj.get("hinge")
            require(isinstance(hinge, dict), f"{where}: {path_name} R{rev} hinged state requires design.hinge object")
            require(_is_valid_native_text(hinge.get("id")),
                    f"{where}: {path_name} R{rev} design.hinge.id expected valid non-blank native ID string, "
                    f"actual {_fmt_actual(hinge, 'id')}")
            require(hinge["id"] != part_id,
                    f"{where}: {path_name} R{rev} duplicate hinge and part id: "
                    f"design.hinge.id={hinge['id']!r} equals design.part.id={part_id!r}")
            require("part_id" in hinge and _is_valid_native_text(hinge["part_id"]) and hinge["part_id"] == part_id,
                    f"{where}: {path_name} R{rev} design.hinge.part_id expected {part_id!r} (design.part.id), "
                    f"actual {_fmt_actual(hinge, 'part_id')}")
            require(_is_finite_vec3(hinge.get("pivot_mm")),
                    f"{where}: {path_name} R{rev} design.hinge.pivot_mm expected 3 finite numbers, "
                    f"actual {_fmt_actual(hinge, 'pivot_mm')}")
            require(_is_finite_vec3(hinge.get("axis"), non_zero=True),
                    f"{where}: {path_name} R{rev} design.hinge.axis expected 3 finite non-zero numbers, "
                    f"actual {_fmt_actual(hinge, 'axis')}")
            require("hinge_outside_part" in doc and type(doc["hinge_outside_part"]) is bool,
                    f"{where}: {path_name} R{rev} hinge_outside_part expected bool, "
                    f"actual {_fmt_actual(doc, 'hinge_outside_part')}")
    return doc


def _load_design_artifact(folder, rev, *, work_id, session_sample_mode, expected_state, where, require_exists):
    path = Path(folder) / f"design-r{rev}.json"
    if not path.is_file():
        if require_exists:
            raise ValueError(f"{where}: missing design artifact {path.name} for revision R{rev}")
        return None
    doc = read(path)
    return validate_design_artifact(
        doc, rev, path_name=path.name, work_id=work_id,
        session_sample_mode=session_sample_mode, expected_state=expected_state, where=where,
    )


def check_design_matches_view(doc, view, rev, where):
    """Verify a validated M2.2 design-rN.json agrees with its compiled view artifact."""
    path_name = f"design-r{rev}.json"
    for key in ("revision", "state", "design", "simulation", *FINGERPRINT_KEYS):
        require(key in doc and key in view and identical(doc[key], view[key]),
                f"{where}: {path_name} R{rev} {key} mismatch against compiled view")
    if doc["state"] != "empty":
        require(identical(doc["geometry_revision"], view["geometry"]["revision"]),
                f"{where}: {path_name} R{rev} geometry_revision mismatch against compiled view")
        require(doc["geometry_key"] == view["mesh"]["geometry_key"],
                f"{where}: {path_name} R{rev} geometry_key mismatch against compiled view")


def _check_event_against_design_doc(row, kind, rev, doc, where, *, strict_window):
    """Layer 3: Verify start, commit, and edit_begin events against their bound design-rN.json."""
    if doc is None:
        return
    if strict_window or "work_id" in row:
        require(row.get("work_id") == doc["work_id"],
                f"{where}: {kind}.work_id expected {doc['work_id']!r}, actual {_fmt_actual(row, 'work_id')}")
    if "design_state" in row:
        require(row["design_state"] == doc["state"],
                f"{where}: {kind}.design_state expected {doc['state']!r} from design-r{rev}.json, "
                f"actual {row['design_state']!r}")
    for key in FINGERPRINT_KEYS:
        if strict_window or key in row:
            require(key in row and _is_sha256_hex(row[key]) and row[key] == doc[key],
                    f"{where}: {kind}.{key} expected {doc[key]!r} from design-r{rev}.json R{rev}, "
                    f"actual {_fmt_actual(row, key)}")
    state = doc["state"]
    if kind == "commit":
        expected_outside = False if state in ("empty", "part_only") else doc["hinge_outside_part"]
        if strict_window or "hinge_outside_part" in row:
            require("hinge_outside_part" in row and type(row["hinge_outside_part"]) is bool
                    and row["hinge_outside_part"] is expected_outside,
                    f"{where}: commit.hinge_outside_part expected {expected_outside!r} from design-r{rev}.json R{rev}, "
                    f"actual {_fmt_actual(row, 'hinge_outside_part')}")
    if state == "empty":
        if strict_window:
            require(row.get("part_id", "") == "" and row.get("hinge_id", "") == ""
                    and "geometry_revision" not in row and "geometry_key" not in row and "pivot_mm" not in row,
                    f"{where}: {kind} in empty R{rev} cannot carry part, geometry or hinge fields")
        return
    part_id = doc["design"]["part"]["id"]
    if strict_window or "part_id" in row:
        require(row.get("part_id") == part_id,
                f"{where}: {kind}.part_id expected {part_id!r}, actual {_fmt_actual(row, 'part_id')}")
    if strict_window or "geometry_revision" in row:
        require(identical(row.get("geometry_revision"), doc["geometry_revision"]),
                f"{where}: {kind}.geometry_revision expected {doc['geometry_revision']!r}, "
                f"actual {_fmt_actual(row, 'geometry_revision')}")
    if strict_window or "geometry_key" in row:
        require(row.get("geometry_key") == doc["geometry_key"],
                f"{where}: {kind}.geometry_key mismatch against design-r{rev}.json")
    if state == "part_only":
        if strict_window:
            require(row.get("hinge_id", "") == "" and "pivot_mm" not in row,
                    f"{where}: {kind} in part_only R{rev} cannot carry hinge fields")
        return
    hinge = doc["design"]["hinge"]
    if strict_window or "hinge_id" in row:
        require(row.get("hinge_id") == hinge["id"],
                f"{where}: {kind}.hinge_id expected {hinge['id']!r}, actual {_fmt_actual(row, 'hinge_id')}")
    if strict_window or "pivot_mm" in row:
        _check_pivot_mm(hinge["pivot_mm"], row.get("pivot_mm"), f"{where} {kind}")


def _check_present_against_design_doc(row, rev, current_state, session_sample_mode, doc, where, *, strict_window):
    """Layer 3: Verify present frame (including pre-ready warmup frames) against its bound revision."""
    require(row["revision"] == rev,
            f"{where}: present.revision expected R{rev}, actual R{row['revision']}")
    if strict_window:
        require("sample_mode" in row and type(row["sample_mode"]) is bool
                and row["sample_mode"] is session_sample_mode,
                f"{where}: present.sample_mode expected {session_sample_mode!r}, "
                f"actual {_fmt_actual(row, 'sample_mode')}")
        require("design_state" in row and type(row["design_state"]) is str
                and row["design_state"] == current_state,
                f"{where}: present.design_state expected {current_state!r}, "
                f"actual {_fmt_actual(row, 'design_state')}")
    else:
        if "sample_mode" in row:
            require(type(row["sample_mode"]) is bool
                    and (session_sample_mode is None or row["sample_mode"] is session_sample_mode),
                    f"{where}: present.sample_mode expected {session_sample_mode!r}, "
                    f"actual {row['sample_mode']!r}")
        if "design_state" in row:
            require(type(row["design_state"]) is str and row["design_state"] in VALID_DESIGN_STATES
                    and (current_state is None or row["design_state"] == current_state),
                    f"{where}: present.design_state expected {current_state!r}, "
                    f"actual {row['design_state']!r}")
    if current_state in ("empty", "part_only", "invalid"):
        require("hinge_outside_part" not in row,
                f"{where}: present in {current_state} R{rev} cannot carry hinge_outside_part, "
                f"actual {row.get('hinge_outside_part')!r}")
    elif current_state == "hinged":
        if strict_window or "hinge_outside_part" in row:
            require("hinge_outside_part" in row and type(row["hinge_outside_part"]) is bool,
                    f"{where}: present.hinge_outside_part expected bool, "
                    f"actual {_fmt_actual(row, 'hinge_outside_part')}")
            if doc is not None:
                expected_outside = doc["hinge_outside_part"]
                require(row["hinge_outside_part"] is expected_outside,
                        f"{where}: present.hinge_outside_part expected {expected_outside!r} "
                        f"from design-r{rev}.json R{rev}, actual {row['hinge_outside_part']!r}")
    if current_state in ("empty", "invalid"):
        if "part_id" in row:
            require(type(row["part_id"]) is str and row["part_id"] == "",
                    f"{where}: present.part_id expected '' in {current_state} R{rev}, actual {row['part_id']!r}")
        if "hinge_id" in row:
            require(type(row["hinge_id"]) is str and row["hinge_id"] == "",
                    f"{where}: present.hinge_id expected '' in {current_state} R{rev}, actual {row['hinge_id']!r}")
        require("geometry_revision" not in row and "geometry_key" not in row and "pivot_mm" not in row,
                f"{where}: present in {current_state} R{rev} cannot carry geometry or pivot fields")
        return
    if current_state == "part_only":
        if "hinge_id" in row:
            require(type(row["hinge_id"]) is str and row["hinge_id"] == "",
                    f"{where}: present.hinge_id expected '' in part_only R{rev}, actual {row['hinge_id']!r}")
        require("pivot_mm" not in row,
                f"{where}: present in part_only R{rev} cannot carry pivot_mm")
    if doc is None or current_state is None:
        return
    part_id = doc["design"]["part"]["id"]
    if strict_window or "part_id" in row:
        require(row.get("part_id") == part_id,
                f"{where}: present.part_id expected {part_id!r} from design-r{rev}.json R{rev}, "
                f"actual {_fmt_actual(row, 'part_id')}")
    if strict_window or "geometry_revision" in row:
        require(identical(row.get("geometry_revision"), doc["geometry_revision"]),
                f"{where}: present.geometry_revision expected {doc['geometry_revision']!r} from design-r{rev}.json R{rev}, "
                f"actual {_fmt_actual(row, 'geometry_revision')}")
    if strict_window or "geometry_key" in row:
        require(row.get("geometry_key") == doc["geometry_key"],
                f"{where}: present.geometry_key mismatch against design-r{rev}.json R{rev}")
    if current_state == "hinged":
        hinge = doc["design"]["hinge"]
        if strict_window or "hinge_id" in row:
            require(row.get("hinge_id") == hinge["id"],
                    f"{where}: present.hinge_id expected {hinge['id']!r} from design-r{rev}.json R{rev}, "
                    f"actual {_fmt_actual(row, 'hinge_id')}")
        if strict_window or "pivot_mm" in row:
            _check_pivot_mm(hinge["pivot_mm"], row.get("pivot_mm"), f"{where} present")


def _check_delay_lower_bound(row_wall_ms, rel, delay_result_ms, ready_event_number, where, *, subject):
    rel_ms = Decimal(str(rel["wall_ms"]))
    res_ms = Decimal(str(row_wall_ms))
    elapsed = res_ms - rel_ms
    required = Decimal(delay_result_ms)
    # Only allow exact IEEE-754 binary64 ulp rounding from Client::elapsed_ms(Clock::time_point).
    ulp_tol = Decimal(str(math.ulp(float(rel_ms)))) + Decimal(str(math.ulp(float(res_ms))))
    if elapsed + ulp_tol < required:
        shortfall = required - elapsed
        raise ValueError(
            f"{where}: {subject} before delay_result_ms={delay_result_ms} ms "
            f"(configured at ready event {ready_event_number}) after release event {rel['event_number']}: "
            f"elapsed {elapsed:f} ms < {delay_result_ms} ms (shortfall {shortfall:f} ms)"
        )


def _client_protocol(exe, label):
    if exe is None:
        return None, None
    version_path = Path(exe).with_name("version.json")
    if not version_path.is_file():
        return None, None
    version = read(version_path)
    product = version.get("product")
    if product == "Genesis M2.2":
        return "m22", f"client version.json product={product!r}"
    if isinstance(product, str) and product.startswith("Genesis M2.1"):
        return "m21", f"client version.json product={product!r}"
    raise ValueError(f"{label}: unsupported client product {product!r} in {version_path}")


def _folder_m22_markers(folder):
    if folder is None:
        return []
    folder = Path(folder)
    markers = []
    if any(folder.glob("design-r*.json")):
        markers.append("design-r*.json")
    for name in ("runtime.json", "source.json"):
        if (folder / name).is_file():
            markers.append(name)
    for vp in sorted(folder.glob("view*.json")):
        if vp.name == "view.json" or (vp.name.startswith("view-") and vp.name.endswith(".json")):
            view = read(vp)
            if "state" in view or (M22_BREP_GEOMETRY_KEYS & set(view.get("geometry", {}))):
                markers.append(f"{vp.name}(M2.2 metadata)")
                break
    return markers


def session_protocol(events, *, folder=None, exe=None, label="session"):
    """Make one consistent protocol classification ('m22' or 'm21') per session.

    Uses trusted client version metadata, session folder artifacts, and exact frozen
    M2.1 vs M2.2 event schemas. Damaged or contradictory M2.2 sessions are rejected
    explicitly rather than downgraded to the unnumbered M2.1 compatibility path.
    """
    require(isinstance(events, (list, tuple)) and events, f"{label}: empty or invalid event stream")
    client_proto, client_note = _client_protocol(exe, label)
    folder_markers = _folder_m22_markers(folder)

    event_markers = []
    seen_markers = set()
    missing_event_number = None

    def mark(tag):
        if tag not in seen_markers:
            seen_markers.add(tag)
            event_markers.append(tag)

    for idx, row in enumerate(events, 1):
        require(isinstance(row, dict) and type(row.get("event")) is str and row["event"],
                f"{label}: invalid event row {idx}")
        kind = row["event"]
        if kind in M22_ONLY_EVENT_KINDS:
            mark(f"event:{kind}")
        elif kind not in M21_EVENT_KEYS:
            raise ValueError(f"{label}: unknown event kind {kind!r} at row {idx}; cannot classify protocol")
        else:
            extra = set(row.keys()) - M21_EVENT_KEYS[kind]
            if extra:
                allowed_m22 = M22_SHARED_EXTRA_KEYS.get(kind, frozenset()) | {"event_number"}
                unknown = extra - allowed_m22
                require(not unknown,
                        f"{label}: unexpected field(s) {sorted(unknown)} on {kind} event at row {idx}; "
                        "cannot downgrade to M2.1")
                for key in sorted(extra):
                    mark(f"{kind}.{key}")
        if "event_number" not in row and missing_event_number is None:
            missing_event_number = (idx, kind)

    m22_markers = []
    if client_proto == "m22":
        m22_markers.append(client_note)
    m22_markers.extend(f"folder:{m}" for m in folder_markers)
    m22_markers.extend(event_markers)

    if client_proto == "m21" and m22_markers:
        raise ValueError(
            f"{label}: protocol contradiction between {client_note} and M2.2 markers "
            f"({', '.join(m22_markers[:6])})"
        )
    if m22_markers:
        if missing_event_number is not None:
            row_idx, row_kind = missing_event_number
            raise ValueError(
                f"{label}: broken M2.2 protocol ({', '.join(m22_markers[:6])}): "
                f"missing event_number at row {row_idx} ({row_kind}); cannot downgrade to M2.1"
            )
        return "m22"

    # Genuine unnumbered M2.1 session: verify core frozen M2.1 structure before accepting compatibility.
    readies = [row for row in events if row["event"] == "ready"]
    require(len(readies) == 1 and type(readies[0].get("session")) is str and readies[0]["session"]
            and type(readies[0].get("work_id")) is str and readies[0]["work_id"],
            f"{label}: invalid M2.1 ready event")
    require(events[-1]["event"] == "close", f"{label}: incomplete M2.1 session without terminal close")
    for idx, row in enumerate(events, 1):
        require(M21_COMMON_KEYS <= row.keys(),
                f"{label}: incomplete M2.1 event at row {idx} ({row['event']})")
        for key in ("run", "generation", "revision"):
            require(type(row[key]) is int,
                    f"{label}: invalid M2.1 {key} at row {idx}, actual {row[key]!r}")
        stamp = row["wall_ms"]
        require(type(stamp) in (int, float) and math.isfinite(stamp) and stamp >= 0,
                f"{label}: invalid M2.1 wall_ms at row {idx}, actual {stamp!r}")
    return "m21"


def is_numbered_session(events, *, folder=None, exe=None, label="session"):
    return session_protocol(events, folder=folder, exe=exe, label=label) == "m22"


def check_release(row, record, done, where):
    require(type(row.get("done")) is bool and (not done or row["done"]),
            f"{where}: release.done expected monotone bool, actual {row.get('done')!r}")
    # The only stop request follows release and is conditional on a second !done load.
    if record["status"] == "cancelled":
        require(not row["done"], f"{where}: release.done expected False for cancelled, actual True")


def check_present_tick(row, record, prior, where, *, settled_result_event=None):
    """The UI reads the slot, primary_finished, done and published in that order."""
    frames = record["snapshots"]
    sim = record["simulation"]
    step, steps = sim["step_us"], sim["steps"]
    require(type(step) is int and step > 0 and type(steps) is int and steps >= 0,
            f"{where}: invalid simulation step_us={step!r}, steps={steps!r}")
    total = steps + 1
    require(type(frames) is list and 0 < len(frames) <= total,
            f"{where}: invalid report snapshots count")
    require(type(frames[0].get("time_us")) is int and frames[0]["time_us"] == 0,
            f"{where}: report snapshot 0 time_us expected 0, actual {frames[0].get('time_us')!r}")
    previous = prior["time_us"] if prior else 0
    published = prior["published"] if prior else 0
    n, t = row.get("published"), row.get("time_us")
    require(type(n) is int and published <= n,
            f"{where}: present.published expected integer >= {published}, actual {n!r}")
    require(n <= len(frames),
            f"{where}: present.published requires report frames expected >= {n}, actual {len(frames)}, "
            f"displayed time_us={t!r}, report end={frames[-1]['time_us']}")
    require(type(t) is int and previous <= t <= frames[-1]["time_us"]
            and t % step == 0 and (t == 0 or t // step < n),
            f"{where}: present.time_us expected published tick {previous}..{frames[-1]['time_us']} "
            f"step {step} published={n}, actual {t!r}")
    idx = t // step
    frame = frames[idx]
    require(type(frame.get("time_us")) is int and frame["time_us"] == idx * step,
            f"{where}: report snapshot {idx} time_us expected {idx * step}, actual {frame.get('time_us')!r}")
    for key in ("time_us", "rotation_wxyz", "com_m"):
        if not identical(row.get(key), frame[key]):
            raise ValueError(f"{where}: full record mismatch, present.{key} "
                             f"expected {frame[key]!r}, actual {row.get(key)!r}")
    for key in ("primary_finished", "done"):
        require(type(row.get(key)) is bool, f"{where}: present.{key} expected bool, actual {row.get(key)!r}")
    if prior:
        # The current count can lead this pose, but the previous count preceded read_latest().
        earliest = frames[0]["time_us"] + max(0, published - 1) * step
        require(t >= earliest, f"{where}: present.time_us expected >= {earliest}, actual {t}, "
                f"previous event {prior['event_number']} published={published}")

    if settled_result_event is not None:
        # main.cpp calls harvest(false) before active->read_latest(frame), and trial.hpp publishes
        # all steps+1 slots with release semantics before setting done=true.
        final_us = steps * step
        require(t == final_us,
                f"{where}: present.time_us expected final slot {final_us} "
                f"after active completed result event {settled_result_event}, actual {t!r}")

    # trial.hpp sets primary_finished=true before publishing slot N-1, and main.cpp calls
    # read_latest() before sampling primary_finished. Exclude truncated reports and steps==0.
    if len(frames) == total and total > 1 and idx == total - 1:
        require(row["primary_finished"],
                f"{where}: present.primary_finished expected True after displaying final slot "
                f"{idx}/{total - 1} (time_us={t}, published={n}/{total}), actual False")

    if record["status"] == "completed":
        # The final callback sets primary_finished before publishing its slot.
        for flag, minimum in (("primary_finished", total - 1), ("done", total)):
            require(not row[flag] or n >= minimum,
                    f"{where}: present.{flag}=True, published expected >= {minimum}, actual {n}")
    elif record["status"] == "cancelled":
        require(not row["done"], f"{where}: present.done expected False for cancelled run, actual True")
        if len(frames) < total:
            require(not row["primary_finished"],
                    f"{where}: present.primary_finished expected False for cancelled prefix "
                    f"{len(frames)}/{total}, actual True")
        else:
            # Entering the final primary callback requires all prior N-1 slots to be published.
            require(not row["primary_finished"] or n >= total - 1,
                    f"{where}: present.primary_finished=True for full-length cancelled run "
                    f"({len(frames)}/{total}), published expected >= {total - 1}, actual {n}")


def check_trial_chronology(rows, records, *, on_present=None):
    """Single shared trial-chronology audit for numbered M2.2 sessions."""
    ready, = (e for e in rows if e["event"] == "ready")
    session = ready["session"]
    starts, releases, revokes, results = {}, {}, {}, {}
    for row in rows:
        kind = row["event"]
        if kind == "start":
            rid = row["run"]
            require(rid not in starts, f"session {session}: duplicate start run {rid}")
            starts[rid] = row
        elif kind == "release":
            rid = row["run"]
            require(rid not in releases, f"session {session}: duplicate release run {rid}")
            releases[rid] = row
        elif kind == "result_revoke":
            rid = row["result_run"]
            require(rid not in revokes, f"session {session}: duplicate result_revoke run {rid}")
            revokes[rid] = row
        elif kind == "result":
            rid = row["result_run"]
            require(rid not in results, f"session {session}: duplicate result run {rid}")
            results[rid] = row
    require(starts.keys() == releases.keys() == results.keys() == records.keys(),
            f"session {session}: incomplete run bindings "
            f"(starts={sorted(starts)}, releases={sorted(releases)}, "
            f"results={sorted(results)}, records={sorted(records)})")

    for rid, rec in records.items():
        st, res = starts[rid], results[rid]
        where = f"session {session} run_id {st['run_id']} result event {res['event_number']}"
        require(rec["status"] == res["status"],
                f"{where}: report status {rec['status']!r} disagrees with result status {res['status']!r}")
        sim = rec["simulation"]
        step, steps = sim["step_us"], sim["steps"]
        require(type(step) is int and step > 0 and type(steps) is int and steps >= 0,
                f"{where}: invalid simulation step_us={step!r}, steps={steps!r}")
        total = steps + 1
        frames = rec["snapshots"]
        require(type(frames) is list and 0 < len(frames) <= total, f"{where}: invalid report snapshots count")
        if rec["status"] == "completed":
            require(len(frames) == total, f"{where}: truncated completed report {len(frames)}/{total}")
        for i, item in enumerate(frames):
            require(type(item.get("time_us")) is int and item["time_us"] == i * step,
                    f"{where}: snapshot {i} time_us expected {i * step}, actual {item.get('time_us')!r}")

    design = ready["design_state"]
    state = "design" if design == "hinged" else design
    evaluation = trajectory = "incomplete" if design == "invalid" else ""
    verdict_run = None
    stop_context = None
    runs = {}

    for row in rows:
        kind, rid = row["event"], row["run"]
        if kind == "commit":
            design = row["design_state"]
            state = "design" if design == "hinged" else design
            evaluation = trajectory = ""
            verdict_run = None
            stop_context = None
        elif kind == "start":
            start_where = f"session {session} run_id {starts[rid]['run_id']} event {row['event_number']} run {rid} R{row['revision']}"
            require(design == "hinged",
                    f"{start_where}: start requires hinged design_state, current design_state is {design!r}")
            if "design_state" in row:
                require(type(row["design_state"]) is str and row["design_state"] == "hinged",
                        f"{start_where}: start.design_state expected 'hinged', actual {row['design_state']!r}")
            runs[rid] = {
                "prior": None,
                "skipped": 0,
                "primary_finished": False,
                "done": False,
                "primary_finished_src": None,
                "done_src": None,
                "active_completed_result_event": None,
            }
            state = "running"
            evaluation = trajectory = "incomplete"
            verdict_run = rid
            stop_context = None
        elif kind == "result_revoke":
            state = "design"
            verdict_run = None
            stop_context = None
        elif kind == "result":
            target = row["result_run"]
            # finish() only runs after worker set done=true (and primary_finished=true).
            # Update only target's state so late results never bleed into a newer active run.
            tstate = runs[target]
            if not tstate["done"]:
                tstate["done"] = True
                tstate["done_src"] = ("result", row["event_number"])
            if not tstate["primary_finished"]:
                tstate["primary_finished"] = True
                tstate["primary_finished_src"] = ("result", row["event_number"])
            if rid == target and row["applied"] is True and row["status"] == "completed":
                tstate["active_completed_result_event"] = row["event_number"]
            if row["applied"]:
                state, evaluation, trajectory = row["status"], row["evaluation"], row["trajectory"]
                stop_context = None
        if kind not in ("present", "release"):
            continue

        scope = f"session {session}"
        if rid:
            scope += f" run_id {starts[rid]['run_id']}"
        where = f"{scope} event {row['event_number']}"
        if kind == "release":
            rstate = runs[rid]
            prior = rstate["prior"]
            _expect(row, where, "time_us", prior["time_us"] if prior else 0)
            _expect(row, where, "skipped", rstate["skipped"])
            check_release(row, records[rid], rstate["done"], where)
            if row["done"] and not rstate["done"]:
                rstate["done"] = True
                rstate["done_src"] = ("release", row["event_number"])
            # Normal Space release executes request_stop() and state="stopping" when !active->done.
            # A cancelled final status proves request_stop() ran here; otherwise the worker may have
            # finished between logging release.done=False and checking !active->done.
            if row.get("reason") == "space" and state == "running" and not row["done"]:
                if records[rid]["status"] == "cancelled":
                    state = "stopping"
                    stop_context = {
                        "run": rid,
                        "run_id": starts[rid]["run_id"],
                        "release_event": row["event_number"],
                        "result_event": results[rid]["event_number"],
                    }
                else:
                    state = ("running", "stopping")
                    stop_context = None
            else:
                stop_context = None
            continue

        _expect(row, where, "design_state", design)
        verdict_where = (where if rid or not verdict_run else
                         f"{where} verdict context run_id {starts[verdict_run]['run_id']}")
        _expect(row, verdict_where, "evaluation", evaluation)
        _expect(row, verdict_where, "trajectory", trajectory)
        states = state if isinstance(state, tuple) else (state,)
        if row.get("state") not in states:
            if stop_context is not None:
                raise ValueError(
                    f"{verdict_where}: present.state expected 'stopping' after space release event "
                    f"{stop_context['release_event']} leading to cancelled result event "
                    f"{stop_context['result_event']}, actual {row.get('state')!r}"
                )
            raise ValueError(f"{verdict_where}: present.state expected {states}, actual {row.get('state')!r}")
        if isinstance(state, tuple):
            state = row["state"]

        if rid:
            rstate = runs[rid]
            record = records[rid]
            step = record["simulation"]["step_us"]
            prior = rstate["prior"]
            check_present_tick(
                row, record, prior, where,
                settled_result_event=rstate["active_completed_result_event"],
            )
            previous = prior["time_us"] if prior else 0
            rstate["skipped"] += max(0, (row["time_us"] - previous) // step - 1)
            _expect(row, where, "skipped", rstate["skipped"])
            for key in ("done", "primary_finished"):
                if rstate[key] and not row[key]:
                    src_kind, src_ev = rstate[key + "_src"]
                    raise ValueError(
                        f"{where}: present.{key} expected True (monotone after {src_kind} event {src_ev}), "
                        f"actual {row.get(key)!r}"
                    )
            if row["primary_finished"] and not rstate["primary_finished"]:
                rstate["primary_finished"] = True
                rstate["primary_finished_src"] = ("present", row["event_number"])
            if row["done"] and not rstate["done"]:
                rstate["done"] = True
                rstate["done_src"] = ("present", row["event_number"])
            rstate["prior"] = row
        else:
            for key in ("time_us", "published", "skipped", "done", "primary_finished"):
                _expect(row, where, key, False if key in ("done", "primary_finished") else 0)
        if on_present is not None:
            on_present(row, design, rid, where)


def match_report(raw, expected, displayed, *, release=None, session=None):
    record, = raw["records"]
    if record["status"] == "cancelled":
        require(all(raw[k]["status"] == "incomplete" for k in ("evaluation", "trajectory")),
                "cancelled run carries a verdict")
        sample = record["snapshots"]
        require(sample and identical(sample, expected["records"][0]["snapshots"][:len(sample)]),
                "cancelled run diverged from primary trajectory")
        require(identical(record.get("last_valid_snapshot"), sample[-1]),
                "cancelled at an invalid primary state")
        for field in ("design_fingerprint", "simulation_fingerprint", "simulation", "geometry", "backend"):
            require(identical(record[field], expected["records"][0][field]), f"cancelled run changed {field}")
    else:
        # Full ordered records, including every velocity, time, event and both verdicts.
        require(identical(raw, expected), "window report differs from the fresh CLI report")

    def location(row):
        run = row["run"]
        scope = f"session {session} run_id {session}-{run}" if session else f"run {run}"
        return f"{scope} event {row['event_number']}"

    trace_rows = [*displayed, *([release] if release is not None else [])]
    if trace_rows:
        m22_trace = bool(M22_BREP_GEOMETRY_KEYS & set(record.get("geometry", {})))
        for row in trace_rows:
            require(isinstance(row, dict) and type(row.get("event")) is str, "invalid trace row in match_report")
            kind = row["event"]
            if kind in M21_EVENT_KEYS:
                extra = set(row.keys()) - M21_EVENT_KEYS[kind]
                if extra:
                    allowed = M22_SHARED_EXTRA_KEYS.get(kind, frozenset()) | {"event_number"}
                    unknown = extra - allowed
                    require(not unknown, f"unexpected field(s) {sorted(unknown)} on {kind} event in match_report")
                    m22_trace = True
            else:
                require(kind in M22_ONLY_EVENT_KINDS, f"unknown event kind {kind!r} in match_report")
                m22_trace = True
        if m22_trace:
            for row in trace_rows:
                require("event_number" in row and type(row["event_number"]) is int,
                        f"broken M2.2 protocol in match_report: missing or invalid event_number on {row['event']}")
            prior = None
            for row in displayed:
                check_present_tick(row, record, prior, location(row))
                prior = row
            if release is not None:
                check_release(release, record, prior is not None and prior["done"], location(release))
    if record["status"] == "cancelled":
        require(not displayed or displayed[-1]["time_us"] <= sample[-1]["time_us"],
                "displayed beyond cancellation")
    return record["status"], raw["evaluation"]["status"], raw["trajectory"]["status"]


def check_event_types(row, where):
    """Validate every event before filtering applied jobs or sampling running frames."""
    def vector(value, size):
        # Both numeric and pointer input emit double coordinates on the event wire.
        return (type(value) is list and len(value) == size
                and all(type(x) is float and math.isfinite(x) for x in value))

    kind = row["event"]
    if kind == "sketch_point":
        require(type(row.get("index")) is int, f"{where}: sketch_point.index must be integer")
        require(vector(row.get("point_mm"), 3),
                f"{where}: sketch_point.point_mm must contain three finite doubles, actual {row.get('point_mm')!r}")
    elif kind == "sketch_closed":
        outline = row.get("outline_mm")
        require(type(outline) is list and all(vector(xy, 2) for xy in outline),
                f"{where}: sketch_closed.outline_mm must contain pairs of finite doubles")
    elif kind in ("build_begin", "build_result"):
        require(type(row.get("job_id")) is int, f"{where}: {kind}.job_id must be integer")
        if kind == "build_result":
            require(type(row.get("applied")) is bool,
                    f"{where}: build_result.applied must be boolean, actual {row.get('applied')!r}")
    elif kind == "commit":
        require(type(row.get("base_revision")) is int, f"{where}: commit.base_revision must be integer")
    elif kind == "present":
        require(type(row.get("primary_finished")) is bool,
                f"{where}: present.primary_finished must be boolean, actual {row.get('primary_finished')!r}")


def check_authority(events, label, *, folder=None, strict_window=False):
    """Replay generation, design-state, sample-mode, and delay authority rules.

    Normal Space release grants just one final settlement. Positive delay_result_ms
    blocks active settlement and enforces the steady_clock lower bound on normal
    (non-closing) retired settlements against the matched release of each result_run.
    """
    starts, releases, revoked, results = {}, {}, {}, set()
    design_docs = {}
    active = generation = 0
    closing = False
    readies = [r for r in events if r["event"] == "ready"]
    require(len(readies) == 1, f"{label}: expected exactly one ready event, actual {len(readies)}")
    ready = readies[0]
    ready_idx = events.index(ready)
    ready_event_number = ready_idx + 1
    session = ready.get("session")
    require(type(session) is str and session, f"{label}: invalid session")
    parts = session.split("-")
    require(len(parts) == 2 and all(p.isascii() and p.isdecimal() for p in parts), f"{label}: invalid session")
    require(ready.get("work_id") == "work-" + session, f"{label}: work_id")
    ready_where = f"session {session} {label} event {ready_event_number}"
    revision = ready.get("revision")
    require(type(revision) is int and revision >= 0,
            f"{ready_where}: ready.revision expected non-negative int, actual {_fmt_actual(ready, 'revision')}")
    for pre_idx, pre_row in enumerate(events[:ready_idx], 1):
        require(pre_row["event"] == "present",
                f"session {session} {label} event {pre_idx}: unexpected {pre_row['event']} event before ready")

    if "sample_mode" in ready or strict_window:
        require("sample_mode" in ready and type(ready["sample_mode"]) is bool,
                f"{ready_where}: ready.sample_mode expected bool, actual {_fmt_actual(ready, 'sample_mode')}")
        session_sample_mode = ready["sample_mode"]
    else:
        session_sample_mode = None

    if "design_state" in ready or strict_window:
        require("design_state" in ready and type(ready["design_state"]) is str
                and ready["design_state"] in VALID_DESIGN_STATES,
                f"{ready_where}: ready.design_state expected one of {sorted(VALID_DESIGN_STATES)}, "
                f"actual {_fmt_actual(ready, 'design_state')}")
        current_design_state = ready["design_state"]
    else:
        current_design_state = None

    if current_design_state is not None:
        if session_sample_mode is False:
            require(current_design_state == "empty",
                    f"{ready_where}: blank-stage session (sample_mode=False) ready.design_state expected 'empty', "
                    f"actual {current_design_state!r}")
            require(revision == 1,
                    f"{ready_where}: ready.revision expected 1 for design_state='empty', actual {revision!r}")
            if strict_window or "input_error" in ready:
                require(type(ready.get("input_error")) is str and ready["input_error"] == "",
                        f"{ready_where}: ready.input_error expected '' for design_state='empty', "
                        f"actual {_fmt_actual(ready, 'input_error')}")
        elif session_sample_mode is True:
            require(current_design_state in ("hinged", "invalid"),
                    f"{ready_where}: explicit sample session (sample_mode=True) ready.design_state expected "
                    f"'hinged' or 'invalid', actual {current_design_state!r}")
            if current_design_state == "invalid":
                require(revision == 0,
                        f"{ready_where}: ready.revision expected 0 for design_state='invalid', actual {revision!r}")
                if strict_window or "input_error" in ready:
                    require(type(ready.get("input_error")) is str and bool(ready["input_error"]),
                            f"{ready_where}: ready.input_error expected non-empty string for design_state='invalid', "
                            f"actual {_fmt_actual(ready, 'input_error')}")
            else:
                require(revision == 1,
                        f"{ready_where}: ready.revision expected 1 for design_state='hinged', actual {revision!r}")
                if strict_window or "input_error" in ready:
                    require(type(ready.get("input_error")) is str and ready["input_error"] == "",
                            f"{ready_where}: ready.input_error expected '' for design_state='hinged', "
                            f"actual {_fmt_actual(ready, 'input_error')}")
        else:
            if current_design_state == "invalid":
                require(revision == 0,
                        f"{ready_where}: ready.revision expected 0 for design_state='invalid', actual {revision!r}")
            else:
                require(revision >= 1,
                        f"{ready_where}: ready.revision expected >= 1 for design_state={current_design_state!r}, "
                        f"actual {revision!r}")

    artifact_where = f"session {session} work_id {ready['work_id']} {label}"
    if folder is not None:
        if current_design_state == "invalid":
            stray = sorted(p.name for p in Path(folder).glob("design-r*.json"))
            require(not stray,
                    f"{artifact_where}: invalid design_state cannot have design artifacts {stray}")
        else:
            init_doc = _load_design_artifact(
                folder, revision, work_id=ready["work_id"],
                session_sample_mode=session_sample_mode,
                expected_state=current_design_state, where=artifact_where,
                require_exists=strict_window,
            )
            if init_doc is not None:
                design_docs[revision] = init_doc

    delay_result_ms = 0
    for i, row in enumerate(events, 1):
        kind = row["event"]
        owner = row.get("result_run", row.get("run"))
        scope = f"session {session}" + (f" run_id {session}-{owner}" if owner else "")
        where = f"{scope} {label} event {i}"
        check_event_types(row, where)
        for key in ("event_number", "run", "revision", "generation", "result_run", "result_generation",
                    "result_revision", "result_geometry_revision", "geometry_revision", "time_us"):
            if key in row:
                require(type(row[key]) is int, f"{where}: {key} must be an integer, actual {row[key]!r}")
        require(row.get("event_number") == i, f"{where}: event order/gap, actual {row.get('event_number')!r}")
        if kind == "ready":
            if "delay_result_ms" in row or strict_window:
                val = row.get("delay_result_ms")
                require(type(val) is int and 0 <= val <= 60000,
                        f"{where}: ready.delay_result_ms expected integer 0..60000, actual {val!r}")
                delay_result_ms = val
        elif kind == "present":
            _check_present_against_design_doc(
                row, revision, current_design_state, session_sample_mode,
                design_docs.get(revision), where, strict_window=strict_window,
            )
        else:
            require("sample_mode" not in row,
                    f"{where}: unexpected sample_mode field on {kind} event")
        stamp = row["wall_ms"]
        require(type(stamp) in (int, float) and math.isfinite(stamp) and stamp >= 0, f"{where}: wall_ms")
        if i > 1 and stamp < events[i - 2]["wall_ms"]:
            prev = events[i - 2]
            raise ValueError(f"{where}: {prev['event']} ordering, clock regressed after event {i - 1}, "
                             f"wall_ms expected >= {prev['wall_ms']}, actual {stamp}, previous run_id {prev.get('run_id')}")
        rid = row["run"]
        if kind == "close":
            require(i == len(events) and closing, f"{where}: unexpected close")
        if kind == "start":
            start_where = f"{where} run {rid} R{row['revision']}"
            require(not active and not closing and rid == len(starts) + 1, f"{start_where}: run order")
            require(row.get("source") == "Chrono" and row.get("run_id") == f"{session}-{rid}",
                    f"{start_where}: run_id")
            require(row.get("work_id") == ready["work_id"], f"{start_where}: work_id mismatch")
            require(row["revision"] == revision,
                    f"{start_where}: start.revision expected current revision R{revision}, actual R{row['revision']}")
            require(current_design_state is None or current_design_state == "hinged",
                    f"{start_where}: start requires hinged design_state, current R{revision} design_state is "
                    f"{current_design_state!r}")
            if strict_window:
                require("design_state" in row and type(row["design_state"]) is str
                        and row["design_state"] == "hinged",
                        f"{start_where}: start.design_state expected 'hinged', "
                        f"actual {_fmt_actual(row, 'design_state')}")
            elif "design_state" in row:
                require(type(row["design_state"]) is str and row["design_state"] == "hinged",
                        f"{start_where}: start.design_state expected 'hinged', actual {row['design_state']!r}")
            _check_event_against_design_doc(
                row, "start", revision, design_docs.get(revision), start_where, strict_window=strict_window
            )
            starts[rid] = row
            active = rid
            generation += 1
        elif kind == "edit_begin":
            eb_where = f"{where} R{row['revision']}"
            require(not active and not closing, f"{eb_where}: edit_begin outside idle edit state")
            require(row["revision"] == revision,
                    f"{eb_where}: edit_begin.revision expected current revision R{revision}, actual R{row['revision']}")
            require(current_design_state is None or current_design_state == "hinged",
                    f"{eb_where}: edit_begin requires hinged design_state, current R{revision} design_state is "
                    f"{current_design_state!r}")
            if strict_window:
                require("design_state" in row and type(row["design_state"]) is str
                        and row["design_state"] == "hinged",
                        f"{eb_where}: edit_begin.design_state expected 'hinged', "
                        f"actual {_fmt_actual(row, 'design_state')}")
            elif "design_state" in row:
                require(type(row["design_state"]) is str and row["design_state"] == "hinged",
                        f"{eb_where}: edit_begin.design_state expected 'hinged', actual {row['design_state']!r}")
            _check_event_against_design_doc(
                row, "edit_begin", revision, design_docs.get(revision), eb_where, strict_window=strict_window
            )
        elif kind == "closing_begin":
            require(not closing, f"{where}: duplicate closing_begin")
            closing = True
            generation += 1
        elif kind == "build_cancel":
            generation += 1
        elif kind == "commit":
            commit_where = f"{where} R{row['revision']}"
            require(not active and not closing, f"{commit_where}: commit outside edit")
            require(current_design_state != "invalid", f"{commit_where}: commit cannot run on invalid design")
            require(row["base_revision"] == revision, f"{commit_where}: commit.base_revision "
                    f"expected {revision}, actual {row['base_revision']}")
            require(row["revision"] == revision + 1, f"{commit_where}: commit.revision "
                    f"expected {revision + 1}, actual {row['revision']}")
            if strict_window:
                require("design_state" in row and type(row["design_state"]) is str
                        and row["design_state"] in VALID_COMMIT_STATES,
                        f"{commit_where}: commit.design_state expected one of {sorted(VALID_COMMIT_STATES)}, "
                        f"actual {_fmt_actual(row, 'design_state')}")
                next_design_state = row["design_state"]
            elif "design_state" in row:
                require(type(row["design_state"]) is str and row["design_state"] in VALID_COMMIT_STATES,
                        f"{commit_where}: commit.design_state expected one of {sorted(VALID_COMMIT_STATES)}, "
                        f"actual {row['design_state']!r}")
                next_design_state = row["design_state"]
            else:
                next_design_state = current_design_state
            if strict_window or "work_id" in row:
                require(row.get("work_id") == ready["work_id"],
                        f"{commit_where}: commit.work_id expected {ready['work_id']!r}, "
                        f"actual {_fmt_actual(row, 'work_id')}")
            revision += 1
            generation += 1
            current_design_state = next_design_state
            doc = None
            if folder is not None:
                doc = _load_design_artifact(
                    folder, revision, work_id=ready["work_id"],
                    session_sample_mode=session_sample_mode,
                    expected_state=current_design_state, where=artifact_where,
                    require_exists=strict_window,
                )
                if doc is not None:
                    design_docs[revision] = doc
                    _check_event_against_design_doc(
                        row, "commit", revision, doc, commit_where, strict_window=strict_window
                    )
            if doc is None and (strict_window or "hinge_outside_part" in row):
                require("hinge_outside_part" in row and type(row["hinge_outside_part"]) is bool,
                        f"{commit_where}: commit.hinge_outside_part expected bool, "
                        f"actual {_fmt_actual(row, 'hinge_outside_part')}")
                if current_design_state in ("empty", "part_only"):
                    require(row["hinge_outside_part"] is False,
                            f"{commit_where}: commit.hinge_outside_part expected False in {current_design_state} "
                            f"R{revision}, actual {row['hinge_outside_part']!r}")
        elif kind == "gpu_retire" and row["revision"] == revision + 1:
            # Atomic swaps publish new handles immediately before retirement and commit logging.
            require(i < len(events) and events[i]["event"] == "commit" and
                    row["generation"] == generation + 1 and rid == active, f"{where}: unmatched retirement")
            continue
        if kind == "result":
            target = row["result_run"]
            where = f"{scope} event {i} {label} run {target} R{row['result_revision']}"
            require(target in starts and target not in results, f"{where}: orphan result")
            if row.get("status") == "cancelled":
                require(target != active, f"{where}: cancelled result expected after release, actual still active")
            if delay_result_ms > 0 and target == active:
                raise ValueError(
                    f"{where}: active run {target} cannot settle before release while "
                    f"ready event {ready_event_number} configured delay_result_ms={delay_result_ms}"
                )
            source = starts[target]
            for key in ("work_id", "run_id"):
                require(row[key] == source[key], f"{where}: {key} mismatch")
            for key in ("generation", "revision", "part_id", "geometry_key", "geometry_revision",
                        "experiment_fingerprint"):
                require(row["result_" + key] == source[key], f"{where}: result {key}")
            if target != active:
                require(target in releases, f"{where}: retired run {target} missing prior release")
                rel = releases[target]
                require(rel["run"] == target and rel["run_id"] == row["run_id"]
                        and rel["work_id"] == row["work_id"]
                        and rel["revision"] == row["result_revision"]
                        and rel["start_generation"] == row["result_generation"],
                        f"{where}: release identity mismatch for run {target}")
                if delay_result_ms > 0 and not closing:
                    _check_delay_lower_bound(
                        row["wall_ms"], rel, delay_result_ms, ready_event_number, where,
                        subject=f"retired run {target} settled",
                    )
            require(row["generation"] == generation, f"{where}: stale application generation "
                    f"expected {generation}, actual {row['generation']}")
            if closing and target == len(starts) and source["revision"] == revision:
                require(target in revoked, f"{where}: missing close revocation")
            applicable = (not closing and target not in revoked and target == len(starts)
                          and source["revision"] == revision
                          and generation == source["generation"] + int(active != target))
            require(row["applied"] is applicable, f"{where}: stale application or wrong applied flag, "
                    f"expected {applicable}, actual {row['applied']!r}")
            reason = None if applicable else "close" if closing else revoked.get(target, "stale")
            require(row.get("reason") == reason, f"{where}: result reason")
            results.add(target)
        elif kind == "result_held":
            target = row.get("result_run")
            require(type(target) is int and target in starts and target not in results
                    and target != active and target in releases and not closing,
                    f"{where}: invalid result_held")
            if delay_result_ms > 0:
                _check_delay_lower_bound(
                    row["wall_ms"], releases[target], delay_result_ms, ready_event_number, where,
                    subject=f"retired run {target} held",
                )
        elif kind == "result_revoke":
            target = row["result_run"]
            require(target in starts and target == len(starts) and target not in revoked and target not in results
                    and row["result_generation"] == starts[target]["generation"]
                    and revision == starts[target]["revision"]
                    and row["reason"] in {"focus", "cancelmode", "minimize", "close"}
                    and (row["reason"] == "close") == closing, f"{where}: invalid revocation")
            revoked[target] = row["reason"]
        require(row["revision"] == revision and row["generation"] == generation and rid == active,
                f"{where}: inactive run, revision or generation")
        if kind == "release":
            reason = row["reason"]
            require(active and active not in releases
                    and reason in {"space", "focus", "cancelmode", "minimize", "close"}
                    and (reason == "close") == closing, f"{where}: invalid release")
            if active not in results:
                require(revoked.get(active, "space") == reason, f"{where}: release without matching revocation, "
                        f"reason expected {revoked.get(active, 'space')}, actual {reason}")
            releases[active] = {
                "event_number": i,
                "wall_ms": row["wall_ms"],
                "run": active,
                "run_id": starts[active]["run_id"],
                "work_id": starts[active]["work_id"],
                "start_generation": starts[active]["generation"],
                "release_generation": row["generation"],
                "revision": row["revision"],
                "reason": reason,
            }
            active = 0
            generation += 1
    require(not active and results == starts.keys() and releases.keys() == starts.keys(),
            f"{label}: missing release or result")
    if folder is not None and strict_window:
        found_designs = sorted(p.name for p in Path(folder).glob("design-r*.json"))
        expected_designs = [] if current_design_state == "invalid" else sorted(f"design-r{r}.json" for r in design_docs)
        require(found_designs == expected_designs,
                f"session {session} {label}: design artifact set mismatch, "
                f"expected {expected_designs}, actual {found_designs}")


def check_shutdown(events, label="session", *, folder=None, exe=None, protocol=None,
                   require_m22=False, strict_window=False):
    """New logs give the exact close boundary, including synchronous WM_CLOSE."""
    if protocol is None:
        protocol = session_protocol(events, folder=folder, exe=exe, label=label)
    if require_m22:
        require(protocol == "m22", f"{label}: expected M2.2 numbered protocol, got {protocol}")
    if protocol == "m21":
        return protocol  # verified genuine unnumbered M2.1 session
    check_authority(events, label, folder=folder, strict_window=strict_window)
    closing_indices = [i for i, r in enumerate(events) if r["event"] == "closing_begin"]
    require(len(closing_indices) == 1,
            f"{label}: expected exactly one closing_begin event, actual {len(closing_indices)}")
    first = closing_indices[0]
    require(first and events[first]["generation"] == events[first-1]["generation"] + 1 +
            int(events[first-1]["event"] == "release"),
            "close did not revoke the current generation")
    require(events[-1]["event"] == "close", "missing close")
    for row in events[first+1:]:
        require(row["revision"] == events[first]["revision"] and
                row["event"] in {"result_revoke", "release", "result", "assist_invalidate", "assist_reply",
                                 "edit_cancel", "creation_cancel", "build_cancel", "build_delivery",
                                 "build_result", "thickness_drag_revert", "close"}, "business action after close")
        if row["event"] in ("result", "build_result"):
            require(row["applied"] is False and row["reason"] == "close", "application after close")
        if row["event"] == "assist_reply":
            require(row["status"] == "stale", "late reply not archived")
    return protocol


def check_framing(row, view):
    import numpy as np

    forward = np.asarray(row["at"])
    right = np.cross([0.,1.,0.],forward)
    right /= np.linalg.norm(right)
    up = np.cross(forward,right)
    delta = np.array(view["mesh"]["vertices_mm"]) * [.001,.001,-.001] - row["eye"]
    y = .5 - (delta @ up)/(delta @ forward)/(2*math.tan(row["fov"]/2))
    require(y.min() > .10 and y.max() < .90,
            f"initial mesh touches the toolbar area: y range {y.min():.3f}..{y.max():.3f}")


def metrics(frames, start_ms, end_us):
    import numpy as np

    if not frames:
        return "no active Present"
    # A held terminal frame must not lengthen the measured swing.
    count = next((i + 1 for i, f in enumerate(frames) if f["time_us"] == end_us), len(frames))
    active = frames[:count]
    wall = np.array([f["wall_ms"] for f in frames])
    span = wall[count - 1] - start_ms
    require(span > 0 and np.all(np.diff(wall) > 0), "non-increasing Present times")
    active_rate = count * 1000 / span
    live = sum(0 < f["time_us"] < end_us and not f["primary_finished"] for f in active)
    interval = np.diff(wall[:count])
    p95 = f"{np.percentile(interval, 95):.3f}" if interval.size else "n/a"
    steady = f"{1000 / np.mean(interval):.3f}" if interval.size else "n/a"
    # Starts at the accepted Space event, ends at the first Present carrying
    # a nonzero main tick. Does not measure keyboard or display hardware.
    first_tick = next((f"{f['wall_ms'] - start_ms:.3f}" for f in active if f["time_us"] > 0), "n/a")
    # Separate, fixed 1 s window after the first active Present, only if covered.
    one_second = int(np.sum((wall > wall[0]) & (wall <= wall[0] + 1000))) if wall[-1] - wall[0] >= 1000 else "n/a"
    return (f"target={frames[0]['target_hz']} active={active_rate:.3f}Hz ({count}/{span:.3f}ms) "
            f"interval_hz={steady} next_1s={one_second} p95_ms={p95} skipped={active[-1]['skipped']} live={live} "
            f"first_tick_ms={first_tick} display_end_us={active[-1]['time_us']}")


def audit(folder, exe):
    import numpy as np

    data = read(folder / "input.json")
    fixture = next((p.stem for p in CASES.glob("*.json") if read(p) == data), "custom")
    expected = reference(exe, folder / "input.json")
    events = [decode(line) for line in (folder / "events.jsonl").read_bytes().splitlines() if line.strip()]
    protocol = check_shutdown(events, folder.name, folder=folder, exe=exe, strict_window=True)
    numbered = protocol == "m22"
    require(any(row["event"] == "present" for row in events), "no recorded Present")
    require(events[-1]["event"] == "close", "incomplete session")
    require(np.all(np.diff([row["wall_ms"] for row in events]) >= 0), "event time regressed")
    ready, = [row for row in events if row["event"] == "ready"]
    require(ready["api"] == "DX12" and ready["wicked"] and ready["gpu"], "unknown display backend")
    print(folder, fixture, ready["gpu"], ready["api"], ready["wicked"], f"slow_ms={ready['slow_ms']}", flush=True)
    verdict = expected["evaluation"]["status"], expected["trajectory"]["status"]
    if fixture in VERDICTS:
        require(verdict == VERDICTS[fixture], "wrong fixture verdict")
    if fixture in FAILURES:
        require(verdict == ("incomplete", "incomplete") and FAILURES[fixture] in expected["diagnostic"].lower(),
                "wrong fixture failure")
        if fixture == "extreme-density":
            failed, = expected["records"]
            require(failed["status"] == "computation_failed" and failed["last_valid_snapshot"]["time_us"] == 0,
                    "solver failure did not stop at initial state")
        else:
            require(not expected["records"], "invalid input produced a record")
    rejected = folder / "rejected-view.json"
    if rejected.exists():
        # The experiment must work by itself. Only the supplied view is stale.
        require(expected["records"] and "diagnostic" not in expected, "invalid mismatch control")
        stale = read(rejected)
        if stale["design"] == data["design"] and stale["simulation"] == data["simulation"]:
            compiled = subprocess.check_output([exe.with_name("world_view_contract.exe")],
                                               input=(folder / "input.json").read_bytes(), timeout=90)
            require(stale != json.loads(compiled), "matching view rejected")
        incomplete = {"revision": 1, "status": "incomplete"}
        expected = {"records": [], "evaluation": incomplete, "trajectory": incomplete,
                    "diagnostic": "mesh, design or experiment identity mismatch"}
        verdict = ("incomplete", "incomplete")
    if not expected["records"]:
        require(read(folder / "error.json") == expected, "wrong input diagnostic or verdict")
        require(ready["input_error"] == expected["diagnostic"], "stale input diagnostic")
        require(not (folder / "view.json").exists() and not list(folder.glob("run-*.json")),
                "invalid input produced a model or a run")
        require(all(row["run"] == 0 and "vertex_px" not in row for row in events),
                "invalid input displayed a model or played a run")
        require(all((row["state"], row["evaluation"], row["trajectory"]) == ("invalid", *verdict)
                    for row in events if row["event"] == "present"), "wrong invalid-input display")
        print("  rejected", expected["diagnostic"])
        return

    record, = expected["records"]
    view = read(folder / "view.json")
    check_framing(next(row for row in events if row["event"] == "present"),view)
    for field in ("design", "revision", "design_fingerprint", "simulation", "simulation_fingerprint", "geometry"):
        require(view[field] == record[field], f"wrong view {field}")
    part_id = record["design"]["part"]["id"]
    require(view["mesh"]["part_id"] == part_id, "wrong part")
    ids = {"", part_id, record["design"]["hinge"]["id"]}
    step = data["simulation"]["step_us"]
    end_us = step * data["simulation"]["steps"]
    poses = record["snapshots"]
    active = generation = latest = 0
    starts, frames, results, releases = {}, {}, {}, {}
    viewports, errors = set(), []
    if numbered:
        require(ready["sample_mode"] is True and ready["design_state"] == "hinged",
                f"{folder.name}: explicit viewer audit requires sample_mode=True and design_state='hinged'")
        check_design_matches_view(read(folder / "design-r1.json"), view, 1,
                                  f"session {ready['session']} work_id {ready['work_id']} {folder.name}")
        raw_reports, records, statuses = {}, {}, {}
        for row in events:
            if row["event"] == "start":
                starts[row["run"]] = row["wall_ms"]
            elif row["event"] == "result":
                results[row["result_run"]] = row["status"], row["evaluation"], row["trajectory"]
        require({p.name for p in folder.glob("run-*.json")} == {f"run-{r}.json" for r in starts},
                "missing or unexpected report")
        require(starts and results.keys() == starts.keys(), "missing trial, release or terminal event")
        for run in starts:
            raw = read(folder / f"run-{run}.json")
            raw_reports[run] = raw
            statuses[run] = match_report(raw, expected, [])
            require(statuses[run] == results[run], "result event disagrees with raw report")
            records[run], = raw["records"]
        check_trial_chronology(events, records)
        frames = {run: [] for run in starts}
        for row in events:
            if row["event"] != "present":
                continue
            require(row["hover"] in ids and row["selected"] in ids, "unknown object ID")
            time_us = row["time_us"]
            require(type(time_us) is int and time_us % step == 0 and 0 <= time_us // step < len(poses),
                    "not a valid main tick")
            pose = poses[time_us // step]
            for key in ("com_m", "rotation_wxyz"):
                require(identical(row[key], pose[key]), f"{key} differs from CLI at {time_us} us")
            if row["run"]:
                frames[row["run"]].append(row)
            viewports.add(f"{row['width']}x{row['height']}@{row['dpi']}dpi")
            errors.append(projection_errors(row, view, pose))
        peak = np.max(errors, axis=0)
        print(f"  Present={len(errors)} {sorted(viewports)} max_px pin={peak[0]:.6f} vertex={peak[1]:.6f}")
        for run, start_ms in starts.items():
            raw, status = raw_reports[run], statuses[run]
            if status[0] == "completed":
                require(frames[run] and frames[run][-1]["time_us"] == end_us, "incomplete display")
                if end_us >= 1_000_000:
                    require(any(0 < f["time_us"] < end_us and not f["primary_finished"] and not f["done"]
                                for f in frames[run]), "no live primary frame before completion")
            print("  run", run, *status, f"raw_frames={len(raw['records'][0]['snapshots'])}",
                  metrics(frames[run], start_ms, end_us))
        return

    for row in events:
        kind, run = row["event"], row["run"]
        if kind == "start":
            require(not active and run > latest, "overlapping or reused run")
            require(row["run_id"] == f"{ready['session']}-{run}" and row["source"] == "Chrono",
                    "wrong run identity or source")
            active = latest = run
            generation += 1
            starts[run], frames[run] = row["wall_ms"], []
            previous = skipped = published = 0
        require(row["generation"] == generation and run == active, "event from inactive run")
        if kind == "release":
            require(active == run and run > 0, "wrong release identity")
            require(row["time_us"] == previous and row["skipped"] == skipped, "wrong release state")
            releases[run] = row
            active = 0
            generation += 1
        elif kind == "result":
            key = row["result_run"]
            require(key in starts and key not in results, "unknown or duplicated result")
            results[key] = row["status"], row["evaluation"], row["trajectory"]
        elif kind == "present":
            require(row["hover"] in ids and row["selected"] in ids, "unknown object ID")
            if not latest:
                require(row["state"] == "design" and not row["evaluation"] and not row["trajectory"],
                        "verdict before first trial")
            if latest:
                if latest in results:
                    require((row["state"], row["evaluation"], row["trajectory"]) == results[latest],
                            "displayed stale verdict")
                else:
                    require(row["state"] in ("running", "stopping")
                            and row["evaluation"] == row["trajectory"] == "incomplete",
                            "verdict displayed before result")
            time_us = row["time_us"]
            require(time_us % step == 0 and 0 <= time_us // step < len(poses), "not a valid main tick")
            pose = poses[time_us // step]
            for key in ("com_m", "rotation_wxyz"):
                require(row[key] == pose[key], f"{key} differs from CLI at {time_us} us")
            if active:
                require(time_us >= previous, "simulation time regressed")
                require(published <= row["published"] <= len(poses), "invalid main publication count")
                published = row["published"]
                require(not time_us or published >= time_us // step + 1, "frame not yet published")
                skipped += max(0, (time_us - previous) // step - 1)
                require(row["skipped"] == skipped, "incorrect skipped count")
                previous = time_us
                frames[run].append(row)
            else:
                require(time_us == row["published"] == row["skipped"] == 0, "not restored to design")
            viewports.add(f"{row['width']}x{row['height']}@{row['dpi']}dpi")
            errors.append(projection_errors(row, view, pose))
    require({p.name for p in folder.glob("run-*.json")} == {f"run-{r}.json" for r in starts},
            "missing or unexpected report")
    require(starts and not active and results.keys() == starts.keys(), "missing trial, release or terminal event")
    peak = np.max(errors, axis=0)
    print(f"  Present={len(errors)} {sorted(viewports)} max_px pin={peak[0]:.6f} vertex={peak[1]:.6f}")
    for run, start_ms in starts.items():
        raw = read(folder / f"run-{run}.json")
        status = match_report(raw, expected, frames[run], release=releases[run], session=ready["session"])
        require(status == results[run], "result event disagrees with raw report")
        if status[0] == "completed":
            require(frames[run] and frames[run][-1]["time_us"] == end_us, "incomplete display")
            if end_us >= 1_000_000:
                require(any(0 < f["time_us"] < end_us and not f["primary_finished"] and not f["done"]
                            for f in frames[run]), "no live primary frame before completion")
        print("  run", run, *status, f"raw_frames={len(raw['records'][0]['snapshots'])}",
              metrics(frames[run], start_ms, end_us))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sessions", nargs="+", type=Path)
    parser.add_argument("--exe", type=Path, default=ROOT / "build/world/world_release.exe")
    parser.add_argument("--viewer", type=Path, default=ROOT / "build/world_viewer/Genesis.exe")
    args = parser.parse_args()
    dll = args.exe.with_name("world.dll")
    require(digest(dll) == digest(args.viewer.with_name("world.dll")), "different world.dll builds")
    for path in (dll, args.exe, args.viewer):
        print(path.name, digest(path))
    for folder in args.sessions:
        audit(folder, args.exe)


if __name__ == "__main__":
    main()
