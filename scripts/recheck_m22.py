"""Standard-library bootstrap embedded verbatim in the frozen RECHECK.ps1.

The published script is the trust anchor. Verify its hash against the handoff.
No imports or executable code from the archives until identity checks finish.
"""
from hashlib import file_digest, sha256
import json
import math
from pathlib import Path, PureWindowsPath
import re
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZipFile


LOCK = {}
CLIENT = "Genesis-M2.2-x64.zip"
EVIDENCE = "Genesis-M2.2-evidence.zip"
DOCS = {"VERDICT.md", "RECHECK_HANDOFF.md", "version.json"}
OUTER = DOCS | {"manifest.json", "RECHECK.ps1", CLIENT, EVIDENCE}
# Original M2.2/SHA256SUMS.txt, independent of both supplied and packaged kits.
KIT = {
    "cases/balance.json": "2d2e2cc64a42ee47a774efb7c0ba14153da72ce250c710bb4b463986d27be87c",
    "cases/coarse.json": "4e6133c215fb89037c7423d5aaec3470cdab4c05e9a71bca3e421e8e44acf56b",
    "cases/compat.json": "279cdbbbdded17f47171a9248e0da433a4a206bfaff3b9933155ad2e11ad1712",
    "cases/crossing.json": "96c1456205ff80a2fb2304648db81075e1cd6d2b2d7a9e18c58f48ff1f574c8b",
    "cases/dense.json": "a9e47636e0536156615eb4ba9846a3da5822b13d87405b8a93b5177ce00f3e67",
    "cases/duplicate.json": "d1ee8f64782398a71ff558812662399d53a4879eca05e60f2ec0d9f405c7bb36",
    "cases/flat.json": "2860019275b2de2d385472bac4a2a368282e459d0660a17b8c64bb4190b99b79",
    "cases/mirror.json": "ade2004be1d26c40c1a2973c1726981d419bba555fb6bb6220d5c020dcd01749",
    "cases/moved.json": "f0f28b867044bb7337cf898a107d1db0720fbb1edbb574d9003906f37423fc17",
    "cases/no_axis.json": "6c359fe7b62a4f038c6ba72dd6e642f25087668a7a8a0ca3d02adf0797ac45de",
    "cases/no_density.json": "bb0dd4837ab31b79081fc7e65ef92d5e23a12183203cc536daee3f812addba13",
    "cases/no_limits.json": "dca7e57d7adacc1f5b8e55215d71ee569a6e15d55dc540b9dc36ed90ad613326",
    "cases/no_source.json": "2419c33268dd2d8df410071b2259aed607badaaf2d616ad4f24b4aa6bf9dfcb4",
    "cases/offset.json": "bc047e108a676742b806b8fcc5a8116b04b612d7fbe9e39fed32f48ac0cb047c",
    "cases/reverse.json": "0822baddacc41e9f6010b6cf44c2cf4033e3f4b46c61484f7e38828ddc8dc5cf",
    "cases/thick.json": "231e0921aaafe490913714cb9fe3d833f2ae0b10dd4896e5ca682dd7bd053a14",
    "cases/triangle.json": "ecaf9d7b6d3b8d07df4931e9e16b25308b6e6cbf9e4943498ed756b4d6e34dba",
    "cases/wing.json": "64a6e62b68dbeb0d4b6f8343849c025dc3e79ec1a93fe4c88438951c2836e8f8",
    "cases/wrong_goal.json": "4aa4806e76d35515cc5bbafb9be1ad4b6d9a4ef8c5633661b56ad21972c4b307",
    "cases/zero_g.json": "b872e194d4b4b609cd356c9aa79c7e9f280ea43c3f527fd3ee2acf9d484926a5",
    "verify_prism.py": "7aabb7c9ec0ec6668382495dbf8c15f28e4168ae327ce4504ea7eafffd2251ad",
}


def require(condition, msg):
    if not condition:
        raise ValueError(msg)


def unique(items):
    result = {}
    for name, value in items:
        require(name not in result, f"duplicate field {name}")
        result[name] = value
    return result


def finite(value):
    number = float(value)
    require(math.isfinite(number), f"non-finite {value}")
    if number == 0.0 and re.search("[1-9]", value.lower().partition("e")[0]):
        raise ValueError(f"underflow {value}")
    return number


def decode(raw):
    return json.loads(raw, object_pairs_hook=unique, parse_constant=finite, parse_float=finite)


def identical(actual, expected):
    """Compare decoded JSON without treating booleans, ints and floats as aliases."""
    if type(actual) is not type(expected):
        return False
    if isinstance(actual, dict):
        return actual.keys() == expected.keys() and all(identical(actual[k], expected[k]) for k in actual)
    if isinstance(actual, list):
        return len(actual) == len(expected) and all(map(identical, actual, expected))
    return actual == expected


def digest(path):
    with path.open("rb") as f:
        return file_digest(f, "sha256").hexdigest()


def verify_kit(folder):
    cases = {p.relative_to(folder).as_posix() for p in (folder / "cases").rglob("*") if p.is_file()}
    delta = cases ^ (set(KIT) - {"verify_prism.py"})
    require(not delta, f"kit cases mismatch at {folder}: {sorted(delta)}")
    for name, expected in KIT.items():
        require(digest(folder / name) == expected, f"kit digest mismatch: {folder / name}")


def members(archive):
    names = set()
    for entry in archive.infolist():
        name = entry.filename
        parts = name.split("/")
        require(name == entry.orig_filename and not re.search(r'[\\:*?"<>|\x00-\x1f]', name)
                and all(part and not part.endswith((" ", ".")) and not PureWindowsPath(part).is_reserved()
                        for part in parts), f"unsafe member {name}")
        require(name.casefold() not in names, f"duplicate member {name}")
        names.add(name.casefold())
    require(names, f"empty archive {archive.filename}")
    return set(archive.namelist())


def verify_outer(root, client, evidence):
    for name in sorted(OUTER | {"SHA256SUMS.txt"}):
        require((root / name).is_file(), f"Missing required {name}")
        require((root / name).stat().st_size > 0, f"empty {name}")
    lines = (root / "SHA256SUMS.txt").read_text(encoding="utf-8").splitlines()
    sums = unique(line.split("  ", 1)[::-1] for line in lines)
    require(set(sums) == OUTER, f"SHA256SUMS set mismatch {set(sums) ^ OUTER}")
    for name, expected in sums.items():
        require(digest(root / name) == expected, f"outer digest mismatch: {name}")
    manifest = decode((root / "manifest.json").read_bytes())
    version = decode((root / "version.json").read_bytes())
    for path, label, name in [(client, "client", CLIENT), (evidence, "evidence", EVIDENCE)]:
        require(path.is_file(), f"Missing -{label} {path}")
        require(manifest[label + "_zip"] == name and digest(path) == sums[name] ==
                manifest[label + "_zip_sha256"], f"actual -{label} digest/name mismatch: {path}")
    require(sums[CLIENT] == LOCK["client"] and sums["version.json"] == LOCK["version"],
            "wrong frozen client or version")
    for field in ("product", "commit", "parent_commit", "git_tree", "built_utc", "build",
                  "platform", "model_id", "model_sha256", "git_status"):
        require(version[field] == manifest[field], f"manifest version mismatch {field}")
    require(not version["git_status"], "dirty freeze cannot be verified against the specified tree")
    keys = {name: version["sha256"][name] for name in ("Genesis.exe", "world.dll", "world_release.exe")}
    require(keys == manifest["key_binaries"] and version["file_count"] == manifest["file_count"],
            "key_binaries or file_count mismatch")
    require(LOCK["tools"] == manifest["tools"], "manifest tools mismatch")
    print("commit", version["commit"], "tree", version["git_tree"], version["build"],
          "model", version["model_id"], version["model_sha256"], "binaries", keys)
    return version


def unpack_client(root, client, temp, version):
    entries = version["sha256"]
    require(len(entries) == version["file_count"] and entries, "client inventory mismatch")
    with ZipFile(client) as z:
        expected = {"Genesis/version.json"} | {"Genesis/" + name for name in entries}
        require(members(z) == expected, "unexpected or missing client member")
        z.extractall(temp)
    gen = temp / "Genesis"
    require((root / "version.json").read_bytes() == (gen / "version.json").read_bytes(),
            "inner version.json mismatch")
    for name, expected in entries.items():
        require(digest(gen / name) == expected, f"client file mismatch {name}")
    require(version["model_id"].encode() in (gen / "Genesis.exe").read_bytes(), "model ID missing")
    print("client files", len(entries), "verified", client)
    return gen


def unpack_evidence(root, evidence, temp, explicit_kit):
    with ZipFile(evidence) as z:
        names = members(z)
        require(names >= DOCS and all(n in DOCS or n.startswith(("tools/", "evidence/")) for n in names),
                "evidence member set")
        files = {n.removeprefix("tools/") for n in names if n.startswith("tools/")}
        require(files == set(LOCK["tools"]), f"tool set mismatch {files ^ set(LOCK['tools'])}")
        for name in DOCS:
            require(z.read(name) == (root / name).read_bytes(), f"inner {name} mismatch")
        for name in names:
            if name.startswith(("tools/", "evidence/m22-suite/d09_")) or name in (
                    "evidence/m22-suite/summary.json", "evidence/numbers.json"):
                z.extract(name, temp)
    tools = temp / "tools"
    for name, expected in LOCK["tools"].items():
        require(digest(tools / name) == expected, f"tool mismatch {name}")
    verify_kit(tools)
    kit = tools
    if explicit_kit:
        require(Path(explicit_kit).is_dir(), f"Missing -kit {explicit_kit}")
        source = Path(explicit_kit).resolve(strict=True)
        verify_kit(source)
        # Never import sibling modules, .pth or caches from the supplied location.
        kit = temp / "external-kit"
        (kit / "cases").mkdir(parents=True)
        for name in KIT:
            shutil.copyfile(source / name, kit / name)
        verify_kit(kit)
        print("external kit", source)
    print("verified scripts, verifier and all 20 fixed inputs", kit)
    return tools, kit


def number_log(path, gen):
    data = decode(path.read_bytes())
    require(data["cli_sha256"] == digest(gen / "world_release.exe") and
            data["world_sha256"] == digest(gen / "world.dll"), f"{path}: numerical binary hashes")
    actual = {"cases/" + name + ".json": row["input_sha256"] for name, row in data["checks"].items()}
    require(actual == {name: value for name, value in KIT.items() if name.startswith("cases/")},
            f"{path}: archived inputs differ from original cases")
    require(data["checks"]["triangle"]["detected_mutations"] == 4, f"{path}: missing mutations")
    return data


def run(*args, local_modules=False):
    command = [sys.executable, "-B", "-u", "-X", "utf8", "-I"]
    if local_modules:
        command += ["-c", "import sys,runpy; sys.path.insert(0, '.'); "
                    "sys.argv.pop(0); runpy.run_path(sys.argv[0], run_name='__main__')"]
    command += list(map(str, args))
    print("running", subprocess.list2cmdline(command))
    subprocess.run(command, check=True, cwd=Path(args[0]).parent)


def main(root, mode, client, evidence, supplied_kit=""):
    live = mode.lower() == "live"
    pending = ["outer identity", "client contents", "tools and kit", "bundled history and intent",
               "archived evidence", "20 numerical cases and 4 mutations", "bundled full replay"]
    if live:
        pending += ["new live window suite", "new live full replay"]
    done = []

    def finish():
        done.append(pending.pop(0))
        print("checked", done[-1])

    try:
        temp = Path(tempfile.mkdtemp(prefix="m22-"))
        print(mode, "work", temp, "Python", sys.executable, sys.version)
        version = verify_outer(root, client, evidence)
        finish()
        gen = unpack_client(root, client, temp, version)
        cli = gen / "world_release.exe"
        finish()
        tools, kit = unpack_evidence(root, evidence, temp, supplied_kit)
        require(digest(tools / "apps/world_viewer/intent_weights.hpp") == version["model_sha256"],
                "model weights mismatch")
        finish()
        sys.path.insert(0, str(tools / "scripts"))
        from audit_m22 import audit_suite, verify_record

        seen = set()

        def replay(trials):
            normal = 0
            for folder, st, result in trials:
                rev, rid, geom = st["revision"], st["run"], st["geometry_revision"]
                inp, report = folder / f"input-{rev}.json", folder / f"run-{rid}.json"
                print(folder.name, "run", rid, st["run_id"])
                require(st["run_id"] not in seen, f"repeated run identity {st['run_id']}")
                seen.add(st["run_id"])
                dest = temp / "strict-cli" / st["run_id"]
                dest.mkdir(parents=True)
                frames = verify_record(cli, inp, decode(report.read_bytes()), rev, geom, dest)
                if result["status"] == "cancelled":
                    print("verified cancelled prefix", frames)
                elif result["status"] == "computation_failed":
                    print("verified computation failure")
                else:
                    run(kit / "verify_prism.py", cli, "--input", inp, "--record", report,
                        "--rev", rev, "--geom-rev", geom)
                    normal += 1
            print("independent numerical checks", normal, "total verified runs", len(trials))
            finish()

        archived = temp / "evidence"
        trials = audit_suite(archived / "m22-suite", kit, version)
        finish()
        numbers = number_log(archived / "numbers.json", gen)
        # This secondary seal also covers materials outside the automated D09 audit.
        require(digest(evidence) == LOCK["evidence"], "archive differs from frozen evidence bytes")
        finish()
        new = temp / "numbers.json"
        run(kit / "verify_prism.py", cli, "--self-test", "--out", new)
        require(identical(number_log(new, gen), numbers), "archived numerical checks differ from rerun")
        finish()
        replay(trials)
        if live:
            fresh = temp / "live"
            run(tools / "scripts/exercise_m22.py", fresh, "--viewer-dir", gen, "--cli", cli, local_modules=True)
            finish()
            replay(audit_suite(fresh, kit, version))
        else:
            print("Offline only. No new window or GUI checks performed.")
        print(mode, "completed cleanly. No human or independent acceptance verdict.", temp)
    except Exception as exc:
        print("first mismatch:", exc, "\nchecked:", done, "\nnot completed:", pending, file=sys.stderr)
        raise


if __name__ == "__main__":
    main(Path(sys.argv[1]), sys.argv[2], Path(sys.argv[3]).resolve(), Path(sys.argv[4]).resolve(), *sys.argv[5:])
