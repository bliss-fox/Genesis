"""Audit portable rigid-body playback, including its source angles and optional fresh CAD round trips."""
import argparse
from base64 import b64decode
import gzip
import json
import math
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from physics_reference import ROOT
from verify_linkage_tour import check


def project(pin, rest, pose):
    # Start from the two original drawing points rather than the GLB. Rotate
    # each endpoint about the initial COM with the snapshot's rotation matrix.
    x, y = [pin[j]-1000*rest[j] for j in range(2)]
    cx, cy, _, w, i, j, k = pose
    return (1000*cx + (1-2*(j*j+k*k))*x + 2*(i*j-w*k)*y,
            1000*cy + 2*(i*j+w*k)*x + (1-2*(i*i+k*k))*y)


def audit(folder, replay=False):
    if replay:
        sys.path.insert(0, str(ROOT/"scripts"))
        from linkage_lab import engine_call
        from linkage_solids import pack_trial
    body = (folder/"index.html").read_text(encoding="utf8")
    data = json.loads(body.split('<script id="data" type="application/json">', 1)[1].split("</script>", 1)[0])
    check(1 <= len(data["models"]) <= 6, "Missing or extra models")
    files = data["files"]
    frames = endpoints = solids = 0
    for n, m in enumerate(data["models"], 1):
        src = folder/"Evidence"/str(n)
        for name in ("sketch.json", "assembly.genesis.json", "assembly.glb", "assembly.step", "initial.json"):
            compressed = files.pop(f"Evidence/{n}/{name}")
            check(gzip.decompress(b64decode(compressed, validate=True)) == (src/name).read_bytes(),
                  "Attachment differs from original")
        s = m["sketch"]
        check(json.loads((src/"sketch.json").read_bytes()) == s, "Wrong drawing")
        initial = json.loads((src/"initial.json").read_bytes())
        check(m["initial"] == initial and initial["swept_motion"] == "not_checked", "Wrong static result")
        work = json.loads((src/"assembly.genesis.json").read_bytes())
        check(work["format_version"] == m["archive_version"] and
              work["design"]["bom"]["version"] == initial["bom"]["bom_version"], "Wrong archive or BOM")
        check(json.loads((src/"step-check.json").read_bytes()) == m["step_check"], "Wrong STEP readback")
        for shape, geom, error in zip(m["mesh"], m["parts_geometry"], m["step_check"], strict=True):
            check(shape["id"] == geom["part_id"] == error["id"], "Wrong part")
            check(error["relative_volume_error"] < 1e-9 and error["centroid_error_mm"] < 1e-6,
                  "Different STEP volume or centroid")
            solids += 1
        assembly = json.loads(gzip.decompress((src/"assembly-motion.json.gz").read_bytes()))
        report, = assembly["records"]
        check(report["experiment_fingerprint"] == m["experiment_fingerprint"]
              and report["design_fingerprint"] == initial["design_fingerprint"]
              and assembly["evaluation"] == m["original_evaluation"], "Wrong recording")
        check(assembly["trajectory"]["load_summary"]["swing_deg"] == m["travel"], "Wrong swing")
        check(len(m["frames"]) == s["steps"]+1, "Missing frame")
        if replay:
            with TemporaryDirectory(prefix="Genesis-solid-audit-") as tmp:
                check(pack_trial(s, Path(tmp), n) == m, "Fresh CAD and motion replay differs")
            samples = engine_call("--linkage", s, samples=True)["samples"]
            check(len(samples) == len(m["frames"]), "Changed sample count")
        for t, (frame, actual) in enumerate(zip(m["frames"], report["snapshots"], strict=True)):
            time, input_deg, output_deg, poses = frame
            check(t*s["step_us"] == time == actual["time_us"] and input_deg == actual["drive"]["angle_deg"]
                  and output_deg == actual["load"]["angle_deg"], "Wrong timestamp or angles")
            for j, (mesh, pose) in enumerate(zip(m["mesh"], poses, strict=True)):
                raw = actual["bodies"][mesh["id"]]
                check(pose == [*raw["com_m"], *raw["rotation_wxyz"]], "Wrong body pose")
                check(abs(math.hypot(*pose[3:])-1) < 1e-9, "Non-unit quaternion")
                if j and replay:
                    for k, pin in enumerate(s["bars"][j-1]):
                        point = project(s["pins_mm"][pin], m["frames"][0][3][j], pose)
                        check(math.dist(point, samples[t]["bars_mm"][j-1][k]) < 1e-7, "Wrong endpoint")
                        endpoints += 1
            frames += 1
    check(not files, "Unexpected attachment")
    return dict(drawings=len(data["models"]), solids=solids, frames=frames,
                independently_projected_endpoints=endpoints, native_replay=replay)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--replay", action="store_true")
    args = parser.parse_args()
    print(json.dumps(audit(args.directory, args.replay), allow_nan=False, indent=2))
