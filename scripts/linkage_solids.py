"""Portable, sample-by-sample playback of the actual OCCT linkage solids.

Only accepts native linkage drawings. The GLB reader below is restricted to
the in-process exporter's world-space triangle profile, not arbitrary files.
"""
import argparse
import gzip
import json
import math
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from linkage_choice import bore_drawings
from linkage_lab import ENGINE, document, encode, engine_call, select
from linkage_tour import attachments, print_index, render, require


def native(*args):
    result = subprocess.run([ENGINE, *args], timeout=180, capture_output=True)
    data = json.loads(result.stdout)
    require(not result.returncode, data.get("diagnostic", f"Failed {args[0]}"))
    return data


def meshes(path, parts):
    """Convert the GLB export's metre Y-up coordinates back to millimetre Z-up."""
    buf = path.read_bytes()
    magic, version, size, length, kind = struct.unpack_from("<4s4I", buf)
    require((magic, version, size, kind) == (b"glTF", 2, len(buf), 0x4E4F534A), "Bad GLB header")
    model = json.loads(buf[20:20+length])
    base = 28+length
    require(struct.unpack_from("<II", buf, base-8) == (len(buf)-base, 0x004E4942)
            and len(model["buffers"]) == 1 and "uri" not in model["buffers"][0]
            and not model.get("animations"), "Expected one static, embedded mesh buffer")

    def data(index, points=False):
        info = model["accessors"][index]
        view = model["bufferViews"][info["bufferView"]]
        fmt = {5126: "fff"} if points else {5121: "B", 5123: "H", 5125: "I"}
        codec = struct.Struct("<"+fmt[info["componentType"]])
        offset, stride = info.get("byteOffset", 0), view.get("byteStride", codec.size)
        start = base+view.get("byteOffset", 0)
        require(view["buffer"] == 0 and info["type"] == ("VEC3" if points else "SCALAR")
                and "sparse" not in info and stride >= codec.size and info["count"] > 0
                and offset+(info["count"]-1)*stride+codec.size <= view["byteLength"]
                and start+view["byteLength"] <= size, "Unexpected native mesh layout")
        for i in range(info["count"]):
            yield codec.unpack_from(buf, start+offset+i*stride)

    solids = []
    for node, part in zip(model["nodes"], parts, strict=True):
        require(set(node) == {"mesh", "name"} and node["name"] == part["name"],
                "Expected one world-space mesh per named part")
        vertices, indices = [], []
        for prim in model["meshes"][node["mesh"]]["primitives"]:
            require(prim["mode"] == 4, "Native mesh is not triangulated")
            first = len(vertices)
            for x, y, z in data(prim["attributes"]["POSITION"], True):
                vertices.append([1000*x, -1000*z, 1000*y])
            for (i,) in data(prim["indices"]):
                require(first+i < len(vertices), "Missing vertex in native mesh")
                indices.append(first+i)
        require(indices and len(indices) % 3 == 0, "Incomplete triangle set")
        solids.append(dict(name=node["name"], id=part["id"], vertices=vertices, indices=indices))
    return solids


def pack_trial(sketch, evidence, index):
    require(sketch.get("format") == "genesis.linkage", "Choose a linkage sketch, not a work or trial")
    run = engine_call("--linkage", sketch, samples=True)
    require(run["status"] == "completed" and run["original_evaluation"]["physics_status"] == "passed",
            run.get("diagnostic", "No audited motion for this drawing"))
    folder = evidence/str(index)
    folder.mkdir()
    source = folder/"sketch.json"
    source.write_bytes(encode(sketch))
    work, solid, mesh = (folder/f"assembly.{ext}" for ext in ("genesis.json", "step", "glb"))
    saved = native("--save-work", source, work, "--work-id", f"linkage-{index}")
    parts = document(work)["design"]["parts"]
    geometry = native("--load-work", work)["parts_geometry"]
    require(run["parts_geometry"] == geometry, "Geometry changed when reopening the assembly")
    report = engine_call("--check-interference", document(work))
    require(report["bom"] == run["bom"], "Static check and recording have different parts lists")
    (folder/"initial.json").write_bytes(encode(report))
    native("--export-step", work, solid)
    native("--export-gltf", work, mesh)
    require(b"AP242_MANAGED_MODEL_BASED_3D_ENGINEERING_MIM_LF" in solid.read_bytes().split(b"ENDSEC;")[0],
            "Expected AP242 exchange file")
    reread = native("--import-step", solid)
    require(reread["part_count"] == reread["solid_count"] == len(geometry), "STEP solid count changed")
    differences = []
    for g, part, body in zip(geometry, parts, reread["parts"], strict=True):
        rel = abs(body["volume_mm3"]-g["volume_mm3"])/g["volume_mm3"]
        error = math.dist(body["com_mm"], [v*1000 for v in g["com_m"]])
        require(body["brep_valid"] and part["name"] == body["name"] and rel < 1e-9 and error < 1e-6,
                "STEP body, name, volume or centroid differs from the drawing")
        differences.append(dict(id=part["id"], relative_volume_error=rel, centroid_error_mm=error))
    (folder/"step-check.json").write_bytes(encode(differences))
    replay = native("--assembly", work)
    record, = replay["records"]
    require(replay["trajectory"] == run["trajectory"] and replay["evaluation"] == run["original_evaluation"]
            and record["experiment_fingerprint"] == run["experiment_fingerprint"]
            and record["design_fingerprint"] == report["design_fingerprint"], "Assembly replay differs")
    frames = []
    for row, sample in zip(record["snapshots"], run["samples"], strict=True):
        angles = [sample["time_us"], sample["input_deg"], sample["output_deg"]]
        require(angles == [row["time_us"], row["drive"]["angle_deg"], row["load"]["angle_deg"]],
                "The work and linkage recording disagree at a sample")
        bodies = row["bodies"]
        poses = [[*bodies[g["part_id"]]["com_m"], *bodies[g["part_id"]]["rotation_wxyz"]] for g in geometry]
        frames.append([*angles, poses])
    for pose, g in zip(frames[0][3], geometry, strict=True):
        require(math.dist(pose[:3], g["com_m"]) < 1e-11 and pose[3:] == [1, 0, 0, 0],
                "Unexpected initial transform of the exported solid")
    (folder/"assembly-motion.json.gz").write_bytes(gzip.compress(encode(replay), compresslevel=4, mtime=0))
    return {**select(run, "sketch", "experiment_fingerprint", "original_evaluation", "parts_geometry"),
            "initial": report, "archive_version": saved["format_version"],
            "mesh": meshes(mesh, parts), "frames": frames, "step_check": differences,
            "travel": run["trajectory"]["load_summary"]["swing_deg"]}


def generate(drawings, folder):
    require(1 <= len(drawings) <= 6, "Choose one to six drawings")
    require(not folder.exists(), "Use a new output directory")
    # Compare only the stack and bore changes on a common time base.
    shared = [{k: v for k, v in s.items() if k not in ("format_version", "stack")} for s in drawings]
    require(all(s == shared[0] for s in shared), "Only layers and bore size may vary")
    with TemporaryDirectory(prefix="Genesis-solids-") as tmp:
        stage = Path(tmp)
        evidence = stage/"Evidence"
        evidence.mkdir()
        models = [pack_trial(s, evidence, i) for i, s in enumerate(drawings, 1)]
        extras = [f"{i}/{name}" for i in range(1, len(models)+1) for name in (
            "sketch.json", "assembly.genesis.json", "assembly.glb", "assembly.step", "initial.json")]
        data = {"models": models, "files": attachments(evidence, (), extras, ())}
        (stage/"index.html").write_text(render(data, "solids"), encoding="utf8")
        shutil.copytree(stage, folder)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("sketches", type=Path, nargs="*")
    parser.add_argument("--examples", action="store_true", help="Flat and five drilled examples")
    parser.add_argument("--out", required=True, type=Path)
    args = parser.parse_args()
    if bool(args.sketches) == args.examples:
        parser.error("Supply sketch files or --examples")
    drawings = list(bore_drawings()) if args.examples else [document(p) for p in args.sketches]
    generate(drawings, args.out.resolve())
    print_index(args.out)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, OSError, KeyError, subprocess.TimeoutExpired) as exc:
        print(f"not_checked: {exc}", file=sys.stderr)
        sys.exit(1)
