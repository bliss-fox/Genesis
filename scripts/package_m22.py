"""Package and verify Genesis M2.2 Windows x64 candidate and evidence bundle.

Single-freeze contract (D14):
- Phase 1 (`--freeze-client`, default): freezes `version.json` and `Genesis-M2.2-x64.zip` ONCE.
  Refuses to overwrite an existing frozen client ZIP even on a repeated invocation.
- Phase 2 (`--pack-evidence`): NEVER regenerates or modifies `Genesis-M2.2-x64.zip` or `version.json`.
  Verifies the already-frozen client ZIP and internal `Genesis/version.json`, bundles `evidence/`,
  `VERDICT.md`, `RECHECK_HANDOFF.md`, and self-contained verification tools into
  `Genesis-M2.2-evidence.zip`, then writes the final `RECHECK.ps1`, `manifest.json`, and `SHA256SUMS.txt`.
"""

import argparse
import json
from pathlib import Path
import platform
import shutil
import subprocess
import time
import zipfile

import recheck_m22 as check

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = ROOT / "build/world_viewer"
WORLD_DIR = ROOT / "build/world"
CASES_DIR = ROOT / "apps/world_viewer/cases"
MODEL_ID = "PivotIntent-MLP-4x8x3-v1-0a97a8d3aca3"
PRODUCT = "Genesis M2.2"
# M2.1 review inputs independently inventoried at f2bf4bb (m21c-fixture.json).
# Never derive this allowlist from a supplied directory or its manifest.
REVIEW = {
    "M2.1/check_headless.py": "37a21e90415de1cb2dac59bff30513774d874c468f7f42d6dd0bc47f29d71e6d",
    "M21a-review-e0e54d7/gate.py": "ff0bc90692df2a7ee5412e686a40cdde571510d9fe6ad7e6967bb767c9f0db69",
    "M2.1/cases/bad-solver.json": "372ca899a39c366e834492b806ed8c43a0c9da654718fd87ee750632f37afe4f",
    "M2.1/cases/coarse.json": "ffd2a742a247685b14002a368ef1da468c62ca421415ab074f62e89569883096",
    "M2.1/cases/extreme-density.json": "804da541b3f1fd9e42d6e738db0ffc19c50b210f41a0a07571f425c7f2ead8bf",
    "M2.1/cases/free.json": "6ea8813c9d50233ba8b6fa1e10981bebb39bfe8df8c70c6f57aa91646547b8e3",
    "M2.1/cases/missing-density.json": "70c7e8b2005a38faec529a21a70f78b343390c88651b94d037720a0ed9b94918",
    "M2.1/cases/off-grid.json": "f18317271ec71afea9b93ccabc421d8f58689e979b9eee2e001ac5e3d72810ef",
    "M2.1/cases/reference-only.json": "bd9522499ffc273fd1ca3b70b21c3f33f056ebfe6df02e51d06d1b7a9d66af45",
    "M2.1/cases/shifted.json": "d3596e84cef18ba991b85a0ec682b50618862a18a67181e6a9bf6821dbf29bd3",
    "M2.1/cases/start.json": "8ee1e6ece2eee6a22047e0b36565593b9897ed200d97ad0e8d5e42e985e9b088",
    "M2.1/cases/tee.json": "98db6ece42176d70c47ae159feff143d377ba89d0e5e47c98fb4c2b263a31696",
    "M2.1/cases/wrong-pin.json": "28a74dd89ff0e064aa8d58ab976b458fc9f015c30b16e403b5cae5fbb69e328f",
    "M2.1/cases/wrong-target.json": "dc6c6773a3880f75bbcaaeb2d85c35151ae5ca53d1f871cf209ecc8f628f1af2",
    "M2.1/cases/zero-axis.json": "6869f9b716587f7016d54aede08ffa5930749a56aa7871da283fa0df77f31935",
    "M2.1/cases/zero-g.json": "2b095c14b32c57d45586c24cfa3f7b67ca6bc51d15b971af436a896430950e47",
}


def sha256(path: Path) -> str:
    return check.digest(path)


def git(*args) -> str:
    return subprocess.check_output(["git", *args], cwd=ROOT, text=True).strip()


def write_json(path: Path, obj):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(obj, ensure_ascii=False, indent=2), encoding="utf-8")


def collect_client_files() -> dict[str, Path]:
    files: dict[str, Path] = {}
    for name in ("Genesis.exe", "start.json"):
        p = VIEWER_DIR / name
        if not p.is_file():
            raise FileNotFoundError(p)
        files[name] = p
    cli = WORLD_DIR / "world_release.exe"
    if not cli.is_file():
        raise FileNotFoundError(cli)
    files["world_release.exe"] = cli
    for dll in sorted(VIEWER_DIR.glob("*.dll")):
        files[dll.name] = dll
    for shader in sorted((VIEWER_DIR / "shaders").rglob("*.cso")):
        rel = shader.relative_to(VIEWER_DIR).as_posix()
        files[rel] = shader
    for lic in sorted((VIEWER_DIR / "licenses").rglob("*")):
        if lic.is_file():
            files[lic.relative_to(VIEWER_DIR).as_posix()] = lic
    for case in sorted(CASES_DIR.glob("*.json")):
        files[f"cases/{case.name}"] = case
    files["README.md"] = ROOT / "apps/world_viewer/README.md"
    check.require(sha256(VIEWER_DIR / "world.dll") == sha256(WORLD_DIR / "world.dll"),
                  "world.dll differs between viewer and CLI builds")
    return files


def configuration():
    builds = {}
    for name, directory, source in (("viewer", ROOT / "build/viewer-deps/cmake", CASES_DIR.parent),
                                    ("world", WORLD_DIR, ROOT / "native/world")):
        cache = directory / "CMakeCache.txt"
        values = {line.split(":", 1)[0]: line.split("=", 1)[1]
                  for line in cache.read_text("utf-8").splitlines() if line.startswith("CMAKE_") and "=" in line}
        compiler = Path(values["CMAKE_CXX_COMPILER"])
        check.require(values["CMAKE_BUILD_TYPE"] == "Release" and values["CMAKE_GENERATOR"] == "Ninja"
                      and compiler.parent.name.lower() == "x64" and source.samefile(values["CMAKE_HOME_DIRECTORY"]),
                      f"unexpected CMake configuration: {cache}")
        builds[name] = {"compiler": str(compiler), "cache_sha256": sha256(cache)}
    return {"configuration": "Release", "arch": "x64", "generator": "Ninja", "targets": builds,
            "scripts": {name: sha256(ROOT / "scripts" / name) for name in ("build_world.ps1", "build_viewer.ps1")},
            "commands": ["build_world.ps1", "build_viewer.ps1 -SkipWorld"]}


def build_client_zip(out_dir: Path, commit: str, parent: str, tree: str) -> tuple[Path, dict]:
    client_zip = out_dir / "Genesis-M2.2-x64.zip"
    version_path = out_dir / "version.json"
    if client_zip.exists() or version_path.exists():
        raise RuntimeError(
            f"Client ZIP already frozen at {client_zip}; refusing to regenerate. "
            "Use --pack-evidence to bundle evidence around the frozen ZIP."
        )
    files = collect_client_files()
    digests = {rel: sha256(src) for rel, src in sorted(files.items())}
    version = {
        "product": PRODUCT,
        "built_utc": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "commit": commit,
        "parent_commit": parent,
        "git_tree": tree,
        "model_id": MODEL_ID,
        "model_sha256": sha256(ROOT / "apps/world_viewer/intent_weights.hpp"),
        "git_status": git("status", "--porcelain"),
        "build": configuration(),
        "platform": platform.platform(),
        "file_count": len(files),
        "sha256": digests,
    }
    write_json(version_path, version)

    with zipfile.ZipFile(client_zip, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for rel, src in sorted(files.items()):
            zf.write(src, f"Genesis/{rel}")
        zf.write(version_path, "Genesis/version.json")
    return client_zip, version


def verify_frozen_client_zip(out_dir: Path) -> tuple[Path, dict]:
    client_zip = out_dir / "Genesis-M2.2-x64.zip"
    version_path = out_dir / "version.json"
    if not client_zip.is_file():
        raise FileNotFoundError(f"Missing frozen client ZIP: {client_zip}")
    if not version_path.is_file():
        raise FileNotFoundError(f"Missing frozen version.json: {version_path}")
    outer_bytes = version_path.read_bytes()
    with zipfile.ZipFile(client_zip, "r") as zf:
        if "Genesis/version.json" not in zf.namelist():
            raise RuntimeError("Frozen client ZIP missing Genesis/version.json")
        inner_bytes = zf.read("Genesis/version.json")
    if outer_bytes != inner_bytes:
        raise RuntimeError("Outer version.json differs from Genesis/version.json inside frozen client ZIP!")
    return client_zip, check.decode(outer_bytes)


def verification_sources(kit: Path, review: Path) -> dict[str, Path]:
    check.require(kit.is_dir(), f"missing --kit directory: {kit}")
    check.verify_kit(kit)
    files = {name: kit / name for name in check.KIT}
    check.require(review.is_dir(), f"missing --review directory: {review}")
    present = {p.relative_to(review).as_posix() for p in review.rglob("*") if p.is_file()}
    missing = REVIEW.keys() - present
    extra = present - REVIEW.keys()
    check.require(not missing, f"missing M2.1 review files at {review}: {sorted(missing)}")
    check.require(not extra, f"unexpected M2.1 review files at {review}: {sorted(extra)}")
    for name, expected in REVIEW.items():
        path = review / name
        check.require(sha256(path) == expected, f"M2.1 review digest mismatch: {path}")
        files["review/" + name] = path

    legacy = ("exercise_viewer", "exercise_pivot", "exercise_keyboard", "exercise_assist",
              "exercise_visibility", "check_viewer", "check_viewer_pixels", "check_pivot",
              "assist_metrics", "recheck_m21c", "recheck_m21c_assist", "recheck_m21c_windows")
    modules = list((ROOT / "scripts").glob("*m22*.py"))
    modules += [ROOT / f"scripts/{name}.py" for name in legacy]
    # The original A/B/C/V runners locate their own cases relative to scripts/.
    for path in [*modules, *CASES_DIR.glob("*.json"), CASES_DIR.parent / "intent_weights.hpp",
                 ROOT / "tests/world_reference.py"]:
        files[path.relative_to(ROOT).as_posix()] = path
    return files


def stage_verification_tools(out: Path, sources: dict[str, Path]):
    tools = out / "tools"
    tools.mkdir()
    for name, path in sources.items():
        dest = tools / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(path, dest)
    check.verify_kit(tools)


def write_recheck_script(out_dir: Path, lock=None):
    # No repository discovery, implicit user site, or execution of an unverified archive member.
    script = r'''param(
    [ValidateSet("Offline","Live")][string]$Mode = "Offline",
    [string]$Client = (Join-Path $PSScriptRoot "Genesis-M2.2-x64.zip"),
    [string]$Evidence = (Join-Path $PSScriptRoot "Genesis-M2.2-evidence.zip"),
    [string]$Kit,
    [string]$Python = "python.exe"
)
$ErrorActionPreference = "Stop"
foreach ($key in $PSBoundParameters.Keys) {
    if ([string]::IsNullOrWhiteSpace($PSBoundParameters[$key])) { throw "Missing -$key" }
}
$bootstrap = @'
__BOOTSTRAP__
'@
$argv = @($PSScriptRoot, $Mode, $Client, $Evidence)
if ($PSBoundParameters.ContainsKey("Kit")) { $argv += $Kit }
$bootstrap | & $Python -I -B -u -X utf8 - @argv
exit $LASTEXITCODE
'''
    source = Path(check.__file__).read_text(encoding="ascii")
    source = source.replace("LOCK = {}", "LOCK = " + repr(lock or {}))
    (out_dir / "RECHECK.ps1").write_text(script.replace("__BOOTSTRAP__", source), encoding="ascii")


def pack_evidence(out: Path, files: dict[str, Path]) -> Path:
    for name in check.DOCS:
        if not (out / name).is_file() or not (out / name).stat().st_size:
            raise FileNotFoundError(f"Missing delivery document: {name}")
    if not (out / "evidence").is_dir():
        raise FileNotFoundError("Missing evidence/")
    target = out / check.EVIDENCE
    if target.exists():
        raise FileExistsError(target)
    stage_verification_tools(out, files)
    entries = {name: out / name for name in check.DOCS}
    entries.update({f"tools/{name}": out / "tools" / name for name in files})
    for path in (out / "evidence").rglob("*"):
        relative = path.relative_to(out)
        if path.is_file() and "_blank_client" not in relative.parts:
            entries[relative.as_posix()] = path
    with zipfile.ZipFile(target, "x", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as z:
        for name, path in sorted(entries.items()):
            z.write(path, name)
    with zipfile.ZipFile(target) as z:
        check.members(z)
    return target


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("out", type=Path)
    for field in ("commit", "parent", "tree"):
        parser.add_argument("--" + field, help=f"Require this exact Git {field} (cannot override identity)")
    parser.add_argument("--kit", type=Path, required=True, help="Original M2.2 cases and verify_prism.py")
    parser.add_argument("--review", type=Path, required=True, help="M2.1 review inputs (evidence tools/review)")
    phase = parser.add_mutually_exclusive_group()
    phase.add_argument("--freeze-client", action="store_true")
    phase.add_argument("--pack-evidence", action="store_true")
    args = parser.parse_args()
    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    files = verification_sources(args.kit.resolve(), args.review.resolve())
    tool_hashes = {name: sha256(path) for name, path in files.items()}
    git_ids = tuple(git("rev-parse", ref) for ref in ("HEAD", "HEAD~1", "HEAD^{tree}"))
    for field, actual in zip(("commit", "parent", "tree"), git_ids):
        check.require(getattr(args, field) in (None, actual), f"--{field} disagrees with Git: {actual}")
    if args.pack_evidence:
        client, version = verify_frozen_client_zip(out)
        frozen = check.decode((out / "manifest.json").read_bytes())
        check.require(git_ids == tuple(version[k] for k in ("commit", "parent_commit", "git_tree")),
                      "frozen commit, parent or tree mismatch")
        check.require(frozen["client_zip_sha256"] == sha256(client), "frozen ZIP changed")
        previous = frozen["tools"]
        changed = [name for name in previous.keys() | tool_hashes.keys()
                   if previous.get(name) != tool_hashes.get(name)]
        check.require(not changed, f"verification tools changed after freeze: {sorted(changed)}")
        if not version["git_status"]:
            check.require(not git("status", "--porcelain"), "workspace changed after clean freeze")
    else:
        client, version = build_client_zip(out, *git_ids)

    manifest = {name: value for name, value in version.items() if name != "sha256"}
    manifest.update(client_zip=client.name, client_zip_sha256=sha256(client),
                    key_binaries={name: version["sha256"][name]
                                  for name in ("Genesis.exe", "world.dll", "world_release.exe")},
                    tools=tool_hashes)
    lock = {"client": manifest["client_zip_sha256"], "version": sha256(out / "version.json"),
            "tools": tool_hashes}
    required = {client.name, "version.json", "RECHECK.ps1", "manifest.json"}
    if args.pack_evidence:
        # A partial engineering archive may be packaged, but the generated
        # RECHECK always demands the full suite. Never seal a malformed suite.
        suite = out / "evidence/m22-suite"
        if suite.exists():
            from audit_m22 import audit_suite
            audit_suite(suite, args.kit, version)
        evidence = pack_evidence(out, files)
        lock["evidence"] = sha256(evidence)
        manifest.update(evidence_zip=evidence.name, evidence_zip_sha256=lock["evidence"])
        check.require(lock["client"] == sha256(client), "client ZIP changed during packaging")
        required = check.OUTER

    write_recheck_script(out, lock)
    write_json(out / "manifest.json", manifest)
    sums = "".join(f"{sha256(out / name)}  {name}\n" for name in sorted(required))
    (out / "SHA256SUMS.txt").write_text(sums, encoding="utf-8")
    print(json.dumps(manifest, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
