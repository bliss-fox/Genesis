"""Package and verify Genesis M2.2 Windows x64 candidate and evidence bundle."""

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


def build_client_zip(out_dir: Path, commit: str, parent: str, tree: str) -> tuple[Path, dict]:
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
    version_path = out_dir / "version.json"
    write_json(version_path, version)

    client_zip = out_dir / "Genesis-M2.2-x64.zip"
    with zipfile.ZipFile(client_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for rel, src in sorted(files.items()):
            zf.write(src, f"Genesis/{rel}")
        zf.write(version_path, "Genesis/version.json")
    return client_zip, version


def write_recheck_script(out_dir: Path):
    script = r'''param(
    [ValidateSet("Offline", "Live")]
    [string]$Mode = "Offline",
    [string]$Client = "$PSScriptRoot\Genesis-M2.2-x64.zip",
    [string]$Kit = "C:\Users\admin\.codex\visualizations\2026\12\14\01a27509-4b52-7bd2-9a6d-8f662c571fa9\M2.2",
    [string]$Repo = "E:\Genesis"
)
$ErrorActionPreference = "Stop"

Write-Host "[1/4] Verifying SHA-256 manifest..."
$sums = Get-Content "$PSScriptRoot\SHA256SUMS.txt" | Where-Object { $_ -match '^[0-9a-fA-F]{64}\s+' }
foreach ($line in $sums) {
    $parts = $line -split '\s+', 2
    $expected = $parts[0].ToLowerInvariant()
    $rel = $parts[1].Trim()
    $target = Join-Path $PSScriptRoot $rel
    if (Test-Path $target) {
        $actual = (Get-FileHash $target -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($actual -ne $expected) { throw "SHA-256 mismatch for $rel ($actual != $expected)" }
        Write-Host "  OK  $rel"
    }
}

Write-Host "[2/4] Unpacking client ZIP into a fresh directory..."
$unpack = Join-Path $env:TEMP ("genesis-m22-recheck-" + [guid]::NewGuid().ToString("N").Substring(0, 8))
Expand-Archive -Path $Client -DestinationPath $unpack -Force
$genDir = Join-Path $unpack "Genesis"
$cli = Join-Path $genDir "world_release.exe"
if (-not (Test-Path $cli)) { throw "Missing world_release.exe in unpacked client" }

Write-Host "[3/4] Running 20-case numerical + 4-tamper check on unpacked world_release.exe..."
$py = Join-Path $Repo ".venv\Scripts\python.exe"
$numOut = Join-Path $unpack "verify-prism-out.json"
& $py -B "$Kit\verify_prism.py" $cli --self-test --out $numOut
if ($LASTEXITCODE -ne 0) { throw "verify_prism.py failed with exit code $LASTEXITCODE" }

Write-Host "[4/4] Auditing bundled D09 live-window runs against unpacked world_release.exe..."
$d09 = Join-Path $PSScriptRoot "evidence\m22-suite\d09_public_suite"
if (Test-Path $d09) {
    $cases = @(
        @("triangle_left", 1, 3, 1), @("triangle_right", 2, 4, 1), @("mirror", 3, 9, 2),
        @("dense", 4, 11, 3), @("thick", 5, 13, 4), @("wing", 6, 15, 5),
        @("reverse_wing", 7, 17, 6), @("compat_l", 8, 19, 7), @("collinear", 9, 21, 8)
    )
    foreach ($c in $cases) {
        $name = $c[0]; $runId = $c[1]; $rev = $c[2]; $grev = $c[3]
        & $py -B "$Kit\verify_prism.py" $cli --input "$d09\input-$rev.json" --record "$d09\run-$runId.json" --rev $rev --geom-rev $grev
        if ($LASTEXITCODE -ne 0) { throw "Live record mismatch for $name (run-$runId)" }
        Write-Host "  OK  $name (run-$runId, R$rev / G$grev)"
    }
}

if ($Mode -eq "Live") {
    Write-Host "[Live] Running live blank-stage M2.2 suite on unpacked client..."
    $liveOut = Join-Path $unpack "live-suite"
    & $py -B "$Repo\scripts\exercise_m22.py" $liveOut --viewer-dir $genDir --cli $cli
    if ($LASTEXITCODE -ne 0) { throw "Live M2.2 suite failed" }
}

Write-Host "Recheck completed cleanly in $unpack"
'''
    (out_dir / "RECHECK.ps1").write_text(script, encoding="utf-8")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path, help="Candidate output directory (e.g., build/m22-candidate)")
    ap.add_argument("--commit", default="", help="Override commit hash (defaults to HEAD)")
    ap.add_argument("--parent", default="", help="Override parent commit hash")
    ap.add_argument("--tree", default="", help="Override git tree hash")
    ap.add_argument("--pack-evidence", action="store_true", help="Also pack evidence/ + docs into Genesis-M2.2-evidence.zip")
    args = ap.parse_args()

    out = args.out.resolve()
    out.mkdir(parents=True, exist_ok=True)
    commit = args.commit or git("rev-parse", "HEAD")
    parent = args.parent or git("rev-parse", "HEAD~1")
    tree = args.tree or git("rev-parse", "HEAD^{tree}")

    client_zip, version = build_client_zip(out, commit, parent, tree)
    write_recheck_script(out)

    manifest = {
        "product": PRODUCT,
        "commit": commit,
        "parent_commit": parent,
        "git_tree": tree,
        "model_id": MODEL_ID,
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
