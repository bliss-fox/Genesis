"""Package and verify Genesis M2.2 Windows x64 candidate and evidence bundle.

Single-freeze contract (D14):
- Phase 1 (`--freeze-client`, default): freezes `version.json` and `Genesis-M2.2-x64.zip` ONCE.
  Refuses to overwrite an existing frozen client ZIP unless `--force-refreeze` is explicitly given.
- Phase 2 (`--pack-evidence`): NEVER regenerates or modifies `Genesis-M2.2-x64.zip` or `version.json`.
  Verifies the already-frozen client ZIP and internal `Genesis/version.json`, bundles `evidence/`,
  `VERDICT.md`, `RECHECK_HANDOFF.md`, and self-contained verification tools into
  `Genesis-M2.2-evidence.zip`, then writes the final `RECHECK.ps1`, `manifest.json`, and `SHA256SUMS.txt`.
"""

import argparse
import hashlib
import json
from pathlib import Path
import platform
import shutil
import subprocess
import time
import zipfile

ROOT = Path(__file__).resolve().parents[1]
VIEWER_DIR = ROOT / "build/world_viewer"
WORLD_DIR = ROOT / "build/world"
CASES_DIR = ROOT / "apps/world_viewer/cases"
MODEL_ID = "PivotIntent-MLP-4x8x3-v1-0a97a8d3aca3"
PRODUCT = "Genesis M2.2"
DEFAULT_KIT = Path(r"C:\Users\admin\.codex\visualizations\2026\12\14\01a27509-4b52-7bd2-9a6d-8f662c571fa9\M2.2")


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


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
    return files


def build_client_zip(out_dir: Path, commit: str, parent: str, tree: str, force: bool = False) -> tuple[Path, dict]:
    client_zip = out_dir / "Genesis-M2.2-x64.zip"
    version_path = out_dir / "version.json"
    if client_zip.exists() and not force:
        raise RuntimeError(
            f"Client ZIP already frozen at {client_zip}; refusing to regenerate. "
            "Use --pack-evidence to bundle evidence around the frozen ZIP, or --force-refreeze explicitly."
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
        "platform": platform.platform(),
        "file_count": len(files),
        "sha256": digests,
    }
    write_json(version_path, version)

    with zipfile.ZipFile(client_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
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
    if hashlib.sha256(outer_bytes).hexdigest() != hashlib.sha256(inner_bytes).hexdigest():
        raise RuntimeError("Outer version.json differs from Genesis/version.json inside frozen client ZIP!")
    return client_zip, json.loads(outer_bytes.decode("utf-8"))


def stage_verification_tools(out_dir: Path, kit_dir: Path | None):
    """Copy self-contained verify_prism.py + public reference cases into out_dir/tools/ so RECHECK.ps1 has zero hardcoded user paths."""
    kit = kit_dir if (kit_dir and kit_dir.is_dir()) else DEFAULT_KIT
    verify_py = kit / "verify_prism.py"
    cases_src = kit / "cases"
    if not verify_py.is_file() or not cases_src.is_dir():
        return
    tools_dir = out_dir / "tools"
    if tools_dir.exists():
        shutil.rmtree(tools_dir)
    tools_dir.mkdir(parents=True)
    shutil.copy2(verify_py, tools_dir / "verify_prism.py")
    shutil.copytree(cases_src, tools_dir / "cases")


def write_recheck_script(out_dir: Path):
    script = r'''param(
    [ValidateSet("Offline", "Live")]
    [string]$Mode = "Offline",
    [string]$Client = "",
    [string]$Evidence = "",
    [string]$Kit = "",
    [string]$Python = ""
)
$ErrorActionPreference = "Stop"

if (-not $Client)   { $Client   = Join-Path $PSScriptRoot "Genesis-M2.2-x64.zip" }
if (-not $Evidence) { $Evidence = Join-Path $PSScriptRoot "Genesis-M2.2-evidence.zip" }

Add-Type -AssemblyName System.IO.Compression.FileSystem

function Get-Sha256Hex([string]$Path) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try {
        $stream = [System.IO.File]::OpenRead((Resolve-Path $Path).Path)
        try {
            $bytes = $sha.ComputeHash($stream)
            return ([System.BitConverter]::ToString($bytes) -replace '-', '').ToLowerInvariant()
        } finally {
            $stream.Dispose()
        }
    } finally {
        $sha.Dispose()
    }
}

function Expand-ZipClean([string]$ZipPath, [string]$DestDir) {
    if (Test-Path $DestDir) { Remove-Item -Recurse -Force $DestDir }
    New-Item -ItemType Directory -Force -Path $DestDir | Out-Null
    [System.IO.Compression.ZipFile]::ExtractToDirectory((Resolve-Path $ZipPath).Path, $DestDir)
}

function Resolve-PythonExe([string]$Requested) {
    if ($Requested) {
        if (-not (Test-Path $Requested)) { throw "Requested Python not found: $Requested" }
        return (Resolve-Path $Requested).Path
    }
    $candidates = @(
        (Join-Path $PSScriptRoot "..\..\.venv\Scripts\python.exe"),
        (Join-Path $PSScriptRoot "..\.venv\Scripts\python.exe")
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return (Resolve-Path $c).Path }
    }
    $cmd = Get-Command python -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    throw "No Python 3 interpreter found; pass -Python <path\to\python.exe>"
}

$py = Resolve-PythonExe $Python

Write-Host "[1/6] Verifying required bundle files and SHA256SUMS.txt..."
$sumsPath = Join-Path $PSScriptRoot "SHA256SUMS.txt"
if (-not (Test-Path $sumsPath)) { throw "Missing required SHA256SUMS.txt in $PSScriptRoot" }
$sumsLines = Get-Content $sumsPath | Where-Object { $_ -match '^[0-9a-fA-F]{64}\s+' }
if (-not $sumsLines -or $sumsLines.Count -eq 0) { throw "SHA256SUMS.txt contains no valid SHA-256 entries" }

$requiredFiles = @(
    "Genesis-M2.2-x64.zip",
    "Genesis-M2.2-evidence.zip",
    "version.json",
    "manifest.json",
    "RECHECK.ps1",
    "VERDICT.md",
    "RECHECK_HANDOFF.md"
)
$listed = @{}
foreach ($line in $sumsLines) {
    $parts = $line -split '\s+', 2
    $expected = $parts[0].ToLowerInvariant()
    $rel = $parts[1].Trim()
    $listed[$rel] = $expected
    $target = Join-Path $PSScriptRoot $rel
    if (-not (Test-Path $target)) {
        throw "Missing file listed in SHA256SUMS.txt: $rel"
    }
    $actual = Get-Sha256Hex $target
    if ($actual -ne $expected) {
        throw "SHA-256 mismatch for $rel ($actual != $expected)"
    }
    Write-Host "  OK  $rel"
}
foreach ($req in $requiredFiles) {
    if (-not $listed.ContainsKey($req)) {
        throw "Required delivery artifact missing from SHA256SUMS.txt: $req"
    }
    $reqPath = Join-Path $PSScriptRoot $req
    if (-not (Test-Path $reqPath)) {
        throw "Required delivery artifact missing on disk: $req"
    }
}

Write-Host "[2/6] Verifying actual -Client and -Evidence archives against manifest.json & version.json..."
if (-not (Test-Path $Client))   { throw "Missing client ZIP: $Client" }
if (-not (Test-Path $Evidence)) { throw "Missing evidence ZIP: $Evidence" }

$manifest = Get-Content (Join-Path $PSScriptRoot "manifest.json") -Raw -Encoding UTF8 | ConvertFrom-Json
$outerVersionPath = Join-Path $PSScriptRoot "version.json"
$outerVersion = Get-Content $outerVersionPath -Raw -Encoding UTF8 | ConvertFrom-Json

$actualClientHash = Get-Sha256Hex $Client
if ($actualClientHash -ne $manifest.client_zip_sha256.ToLowerInvariant()) {
    throw "Actual -Client ZIP hash mismatch ($actualClientHash != $($manifest.client_zip_sha256))"
}
$actualEvHash = Get-Sha256Hex $Evidence
if ($actualEvHash -ne $manifest.evidence_zip_sha256.ToLowerInvariant()) {
    throw "Actual -Evidence ZIP hash mismatch ($actualEvHash != $($manifest.evidence_zip_sha256))"
}
if ($outerVersion.commit -ne $manifest.commit -or
    $outerVersion.git_tree -ne $manifest.git_tree -or
    $outerVersion.model_id -ne $manifest.model_id) {
    throw "version.json metadata disagrees with manifest.json"
}

Write-Host "[3/6] Unpacking -Client ZIP and verifying all internal files against Genesis/version.json..."
$unpack = Join-Path $env:TEMP ("genesis-m22-recheck-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
New-Item -ItemType Directory -Force -Path $unpack | Out-Null
$clientUnpack = Join-Path $unpack "client"
Expand-ZipClean $Client $clientUnpack
$genDir = Join-Path $clientUnpack "Genesis"
$innerVersionPath = Join-Path $genDir "version.json"
if (-not (Test-Path $innerVersionPath)) { throw "Missing Genesis/version.json inside client ZIP" }

$outerVerHash = Get-Sha256Hex $outerVersionPath
$innerVerHash = Get-Sha256Hex $innerVersionPath
if ($outerVerHash -ne $innerVerHash) {
    throw "Outer version.json ($outerVerHash) != internal Genesis/version.json ($innerVerHash)"
}

& $py -c @"
import hashlib, json, sys
from pathlib import Path
gen = Path(sys.argv[1])
ver = json.loads((gen / 'version.json').read_bytes())
sha_map = ver.get('sha256', {})
if not sha_map:
    raise SystemExit('version.json sha256 map is empty')
missing, bad = [], []
for rel, exp in sha_map.items():
    p = gen / rel
    if not p.is_file():
        missing.append(rel)
    else:
        got = hashlib.sha256(p.read_bytes()).hexdigest()
        if got.lower() != exp.lower():
            bad.append((rel, got, exp))
if missing or bad:
    raise SystemExit(f'Client internal integrity failure: missing={missing[:5]} bad={bad[:5]}')
print(f'  OK  Verified all {len(sha_map)} internal client files against Genesis/version.json')
"@ $genDir
if ($LASTEXITCODE -ne 0) { throw "Internal client file verification failed" }

$cli = Join-Path $genDir "world_release.exe"
if (-not (Test-Path $cli)) { throw "Missing world_release.exe in unpacked client" }

Write-Host "[4/6] Unpacking -Evidence ZIP and resolving self-contained verification kit..."
$evUnpack = Join-Path $unpack "evidence"
Expand-ZipClean $Evidence $evUnpack
if ($Kit) {
    $verifyPrism = Join-Path $Kit "verify_prism.py"
} else {
    $verifyPrism = Join-Path $evUnpack "tools\verify_prism.py"
}
if (-not (Test-Path $verifyPrism)) {
    throw "Missing verify_prism.py (neither bundled in evidence tools/ nor supplied via -Kit)"
}

Write-Host "[5/6] Running 20-case numerical + 4-tamper check on unpacked world_release.exe..."
$numOut = Join-Path $unpack "verify-prism-out.json"
& $py -B $verifyPrism $cli --self-test --out $numOut
if ($LASTEXITCODE -ne 0) { throw "verify_prism.py --self-test failed with exit code $LASTEXITCODE" }

Write-Host "[6/6] Auditing all bundled D09 live-window runs extracted from -Evidence ZIP..."
$d09 = Join-Path $evUnpack "evidence\m22-suite\d09_public_suite"
if (-not (Test-Path $d09)) {
    throw "Missing D09 live-window evidence directory inside evidence ZIP: evidence\m22-suite\d09_public_suite"
}
& $py -c @"
import json, subprocess, sys
from pathlib import Path

d09 = Path(sys.argv[1])
verify_py = Path(sys.argv[2])
cli = Path(sys.argv[3])
events_file = d09 / 'events.jsonl'
if not events_file.is_file():
    raise SystemExit(f'Missing {events_file}')
rows = [json.loads(line) for line in events_file.read_bytes().splitlines() if line]
starts = [r for r in rows if r.get('event') == 'start']
if len(starts) < 9:
    raise SystemExit(f'Expected at least 9 D09 runs in events.jsonl, found {len(starts)}')
disk_runs = sorted(d09.glob('run-*.json'))
if len(disk_runs) != len(starts):
    raise SystemExit(f'Mismatch between start events ({len(starts)}) and run-*.json files ({len(disk_runs)})')
for st in starts:
    rid = int(st['run'])
    rev = int(st['revision'])
    grev = int(st['geometry_revision'])
    for req_file in (d09 / f'run-{rid}.json', d09 / f'input-{rev}.json', d09 / f'view-{rev}.json', d09 / f'design-r{rev}.json'):
        if not req_file.is_file():
            raise SystemExit(f'Missing D09 artifact: {req_file.name}')
    proc = subprocess.run(
        [sys.executable, '-B', str(verify_py), str(cli),
         '--input', str(d09 / f'input-{rev}.json'),
         '--record', str(d09 / f'run-{rid}.json'),
         '--rev', str(rev), '--geom-rev', str(grev)],
        capture_output=True, text=True
    )
    if proc.returncode != 0:
        raise SystemExit(f'verify_prism failed on run-{rid} (R{rev}/G{grev}): {proc.stdout}\n{proc.stderr}')
    print(f'  OK  run-{rid} (R{rev} / G{grev}) verified from events.jsonl')
"@ $d09 $verifyPrism $cli
if ($LASTEXITCODE -ne 0) { throw "Bundled D09 live-window verification failed" }

if ($Mode -eq "Live") {
    Write-Host "[Live] Running live blank-stage M2.2 suite on unpacked client..."
    $exercise = Join-Path $PSScriptRoot "..\..\scripts\exercise_m22.py"
    if (-not (Test-Path $exercise)) { throw "Live mode requires repository scripts\exercise_m22.py" }
    $liveOut = Join-Path $unpack "live-suite"
    & $py -B $exercise $liveOut --viewer-dir $genDir --cli $cli
    if ($LASTEXITCODE -ne 0) { throw "Live M2.2 suite failed" }
}

Write-Host "Recheck completed cleanly in $unpack"
'''
    (out_dir / "RECHECK.ps1").write_text(script, encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path, help="Candidate output directory (e.g., build/m22-fix-<sha>)")
    ap.add_argument("--commit", default="", help="Override commit hash (defaults to HEAD)")
    ap.add_argument("--parent", default="", help="Override parent commit hash")
    ap.add_argument("--tree", default="", help="Override git tree hash")
    ap.add_argument("--kit", type=Path, default=None, help="Path to M2.2 acceptance kit containing verify_prism.py")
    ap.add_argument("--freeze-client", action="store_true", help="Freeze version.json and Genesis-M2.2-x64.zip once")
    ap.add_argument("--force-refreeze", action="store_true", help="Explicitly overwrite an existing frozen client ZIP")
    ap.add_argument("--pack-evidence", action="store_true",
                    help="Pack evidence/ + docs + tools around the ALREADY-FROZEN client ZIP without regenerating it")
    args = ap.parse_args()

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    commit = args.commit or git("rev-parse", "HEAD")
    parent = args.parent or git("rev-parse", "HEAD~1")
    tree = args.tree or git("rev-parse", "HEAD^{tree}")

    if args.pack_evidence:
        client_zip, version = verify_frozen_client_zip(out)
        if version.get("commit") != commit or version.get("git_tree") != tree:
            raise RuntimeError(
                f"Frozen version.json commit/tree ({version.get('commit')}/{version.get('git_tree')}) "
                f"does not match current git ({commit}/{tree})"
            )
    else:
        client_zip, version = build_client_zip(out, commit, parent, tree, force=args.force_refreeze)

    write_recheck_script(out)

    manifest = {
        "product": PRODUCT,
        "commit": version["commit"],
        "parent_commit": version["parent_commit"],
        "git_tree": version["git_tree"],
        "built_utc": version["built_utc"],
        "model_id": version["model_id"],
        "client_zip": client_zip.name,
        "client_zip_sha256": sha256(client_zip),
        "key_binaries": {
            "Genesis.exe": version["sha256"]["Genesis.exe"],
            "world.dll": version["sha256"]["world.dll"],
            "world_release.exe": version["sha256"]["world_release.exe"],
        },
    }

    sums_lines = [
        f"{manifest['client_zip_sha256']}  {client_zip.name}",
        f"{sha256(out / 'version.json')}  version.json",
        f"{sha256(out / 'RECHECK.ps1')}  RECHECK.ps1",
    ]

    if args.pack_evidence:
        for req_doc in ("VERDICT.md", "RECHECK_HANDOFF.md"):
            if not (out / req_doc).is_file():
                raise FileNotFoundError(f"Missing required delivery document before --pack-evidence: {out / req_doc}")
            sums_lines.append(f"{sha256(out / req_doc)}  {req_doc}")
        stage_verification_tools(out, args.kit)
        ev_zip = out / "Genesis-M2.2-evidence.zip"
        with zipfile.ZipFile(ev_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
            for item in sorted(out.rglob("*")):
                if not item.is_file():
                    continue
                rel = item.relative_to(out).as_posix()
                if rel in (client_zip.name, ev_zip.name, "SHA256SUMS.txt", "manifest.json"):
                    continue
                if rel.startswith("evidence/m22-suite/_blank_client/"):
                    continue
                if rel.startswith("unpacked/"):
                    continue
                zf.write(item, rel)
        manifest["evidence_zip"] = ev_zip.name
        manifest["evidence_zip_sha256"] = sha256(ev_zip)
        sums_lines.append(f"{manifest['evidence_zip_sha256']}  {ev_zip.name}")

    write_json(out / "manifest.json", manifest)
    sums_lines.append(f"{sha256(out / 'manifest.json')}  manifest.json")
    (out / "SHA256SUMS.txt").write_text("\n".join(sums_lines) + "\n", encoding="utf-8")
    print(json.dumps(manifest, ensure_ascii=False, indent=2))


if __name__ == "__main__":
    main()
