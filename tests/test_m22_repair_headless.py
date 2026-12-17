"""M2.2 Round-1 independent audit repair gates — headless (D04, D11 metrology, D14).

These tests lock every non-GUI defect surfaced in the Round-1 audit:
- D04: Unicode whitespace / control characters in density_source, and non-zero JSON
  numeric underflow (e.g. 1e-999) & overflow (1e309) across file & stdin paths.
- D11 metrology: folded trajectories that repeat thickness values (< 120 unique values)
  must be rejected by measure_stream_latency.
- D14: recursive sample stripping in stage_blank_client, and strict non-zero failure
  in RECHECK.ps1 when manifest/version/evidence/D09 artifacts are missing or tampered.
"""

from __future__ import annotations

import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[1]
WORLD_EXE = Path(os.environ.get("GENESIS_VIEWER_DIR", ROOT / "build/world")) / "world_release.exe"
SCRIPTS = ROOT / "scripts"
if str(SCRIPTS) not in sys.path:
    sys.path.insert(0, str(SCRIPTS))

import exercise_m22  # noqa: E402
import package_m22  # noqa: E402


def _base_triangle_request() -> dict:
    return {
        "design": {
            "part": {
                "id": "part-01",
                "outline_mm": [[0.0, 0.0], [120.0, 0.0], [0.0, 90.0]],
                "cuts_mm": [],
                "thickness_mm": 8.0,
                "density_kg_m3": 2700.0,
                "density_source": "用户输入",
            },
            "hinge": {
                "id": "hinge-01",
                "part_id": "part-01",
                "pivot_mm": [20.0, 30.0, 0.0],
                "axis": [0.0, 0.0, 1.0],
            },
        },
        "simulation": {
            "solver": "chrono_sparse_qr",
            "gravity_m_s2": [0.0, -9.81, 0.0],
            "step_us": 250,
            "steps": 4000,
        },
        "trajectory_limits": {
            "radius_mm": 0.01,
            "pin_mm": 0.01,
            "angle_deg": 0.25,
            "energy_fraction": 0.005,
        },
    }


def _run_world_raw(raw: bytes, tmp_path: Path, via_stdin: bool) -> tuple[int, dict]:
    if via_stdin:
        proc = subprocess.run(
            [str(WORLD_EXE), "-"],
            input=raw,
            capture_output=True,
            timeout=60,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    else:
        path = tmp_path / "req.json"
        path.write_bytes(raw)
        proc = subprocess.run(
            [str(WORLD_EXE), str(path)],
            capture_output=True,
            timeout=60,
            creationflags=subprocess.CREATE_NO_WINDOW,
        )
    assert proc.stdout, f"world_release returned empty stdout; stderr={proc.stderr!r}"
    return proc.returncode, json.loads(proc.stdout.decode("utf-8"))


# ---------------------------------------------------------------------------
# D04: density_source Unicode whitespace / control characters
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("via_stdin", [False, True])
@pytest.mark.parametrize(
    "bad_label,bad_source",
    [
        ("empty", ""),
        ("ascii_space", "   "),
        ("ideographic_space", "\u3000"),
        ("nbsp", "\u00a0"),
        ("formfeed", "\f"),
        ("nul_only", "\u0000"),
        ("nul_embedded", "steel\u0000hint"),
        ("vertical_tab", "\v"),
        ("zero_width_space", "\u200b"),
        ("nel_c1", "\u0085"),
        ("ctrl_in_text", "review\x07alert"),
    ],
)
def test_d04_density_source_rejects_unicode_whitespace_and_control_chars(
    tmp_path: Path, via_stdin: bool, bad_label: str, bad_source: str
):
    req = _base_triangle_request()
    req["design"]["part"]["density_source"] = bad_source
    raw = json.dumps(req, ensure_ascii=True).encode("utf-8")
    code, report = _run_world_raw(raw, tmp_path, via_stdin=via_stdin)
    assert code == 1, f"{bad_label} (stdin={via_stdin}) should exit 1, got {code}: {report.get('diagnostic')}"
    assert report["records"] == []
    assert report["evaluation"]["status"] == "incomplete"
    assert report["trajectory"]["status"] == "incomplete"
    assert report.get("diagnostic")


@pytest.mark.parametrize("good_source", ["review", "用户输入", "6061-T6 铝合金 (GB/T 3190)"])
def test_d04_density_source_accepts_valid_utf8_labels(tmp_path: Path, good_source: str):
    req = _base_triangle_request()
    req["design"]["part"]["density_source"] = good_source
    raw = json.dumps(req, ensure_ascii=False).encode("utf-8")
    code, report = _run_world_raw(raw, tmp_path, via_stdin=True)
    assert code == 0, f"valid density_source {good_source!r} failed: {report.get('diagnostic')}"
    assert len(report["records"]) == 1
    assert report["trajectory"]["status"] == "passed"


# ---------------------------------------------------------------------------
# D04: raw JSON non-zero numeric underflow (1e-999) and overflow (1e309)
# ---------------------------------------------------------------------------

@pytest.mark.parametrize("via_stdin", [False, True])
@pytest.mark.parametrize(
    "field_kind,token",
    [
        ("outline_x", "1e-999"),
        ("outline_x_neg", "-1e-400"),
        ("outline_x_over", "1e309"),
        ("thickness", "1e-999"),
        ("density", "1e-999"),
        ("pivot_x", "1e-999"),
        ("gravity_x", "1e-999"),
    ],
)
def test_d04_json_underflow_and_overflow_rejected(
    tmp_path: Path, via_stdin: bool, field_kind: str, token: str
):
    req = _base_triangle_request()
    sentinel = "__RAW_NUM_TOKEN__"
    if field_kind.startswith("outline_x"):
        req["design"]["part"]["outline_mm"][0][0] = sentinel
    elif field_kind == "thickness":
        req["design"]["part"]["thickness_mm"] = sentinel
    elif field_kind == "density":
        req["design"]["part"]["density_kg_m3"] = sentinel
    elif field_kind == "pivot_x":
        req["design"]["hinge"]["pivot_mm"][0] = sentinel
    elif field_kind == "gravity_x":
        req["simulation"]["gravity_m_s2"][0] = sentinel
    raw = json.dumps(req, ensure_ascii=False).replace(f'"{sentinel}"', token).encode("utf-8")
    code, report = _run_world_raw(raw, tmp_path, via_stdin=via_stdin)
    assert code == 1, f"{field_kind}={token} (stdin={via_stdin}) must exit 1, got {code}"
    assert report["records"] == []
    assert report["evaluation"]["status"] == "incomplete"
    assert report["trajectory"]["status"] == "incomplete"
    assert report.get("diagnostic")


def test_d04_json_valid_zeros_and_scientific_notation_preserved(tmp_path: Path):
    req = _base_triangle_request()
    req["design"]["part"]["outline_mm"][0][0] = "__ZERO_A__"
    req["design"]["part"]["outline_mm"][0][1] = "__ZERO_B__"
    req["design"]["part"]["outline_mm"][1][0] = "__SCI_X__"
    req["design"]["part"]["density_kg_m3"] = "__SCI_DENSITY__"
    raw = (
        json.dumps(req, ensure_ascii=False)
        .replace('"__ZERO_A__"', "0")
        .replace('"__ZERO_B__"', "0.0")
        .replace('"__SCI_X__"', "1.2e+2")
        .replace('"__SCI_DENSITY__"', "2.7e+3")
        .encode("utf-8")
    )
    code, report = _run_world_raw(raw, tmp_path, via_stdin=True)
    assert code == 0, f"valid zero/scientific values rejected: {report.get('diagnostic')}"
    assert len(report["records"]) == 1
    assert report["records"][0]["design"]["part"]["density_kg_m3"] == pytest.approx(2700.0)
    assert report["records"][0]["design"]["part"]["outline_mm"][1][0] == pytest.approx(120.0)


# ---------------------------------------------------------------------------
# D11 metrology negative: folded trajectory with < 120 distinct thickness values
# ---------------------------------------------------------------------------

def test_d11_metrology_rejects_folded_non_distinct_thickness_sweep():
    rows = []
    t = 100.0
    for i in range(1, 166):
        dy = i if i <= 83 else 166 - i
        thickness = round(8.0 + dy * (1.0 / 7.0), 12)
        rows.append(
            {
                "event": "extrude_preview",
                "seq": i,
                "x": 720,
                "y": 450 - dy,
                "thickness_mm": thickness,
                "input_ms": t,
            }
        )
        rows.append(
            {
                "event": "present",
                "creation_seq": i,
                "creation_thickness_mm": thickness,
                "wall_ms": t + 8.0,
            }
        )
        t += 16.0
    with pytest.raises(Exception):
        exercise_m22.measure_stream_latency(rows, "extrude_preview", min_sent=160, min_distinct=120)


# ---------------------------------------------------------------------------
# D14: recursive sample stripping + RECHECK.ps1 negative gate
# ---------------------------------------------------------------------------

def test_d14_stage_blank_client_removes_recursive_samples(tmp_path: Path):
    src = tmp_path / "src_client"
    (src / "cases").mkdir(parents=True)
    (src / "sessions" / "old").mkdir(parents=True)
    (src / "Genesis.exe").write_bytes(b"exe")
    (src / "world.dll").write_bytes(b"dll")
    (src / "version.json").write_text('{"commit":"abc"}', encoding="utf-8")
    (src / "start.json").write_text("{}", encoding="utf-8")
    (src / "cases" / "start.json").write_text("{}", encoding="utf-8")
    (src / "cases" / "triangle.json").write_text("{}", encoding="utf-8")
    (src / "sessions" / "old" / "events.jsonl").write_text("{}\n", encoding="utf-8")

    dst = tmp_path / "blank_client"
    exe = exercise_m22.stage_blank_client(src, dst)
    assert exe == dst / "Genesis.exe"
    remaining_json = sorted(str(p.relative_to(dst)).replace("\\", "/") for p in dst.rglob("*.json"))
    # Only version.json (non-sample metadata) may remain, or none at all; zero sample/case JSONs!
    sample_jsons = [p for p in remaining_json if p != "version.json"]
    assert sample_jsons == [], f"Sample JSON files leaked into blank copy: {sample_jsons}"
    assert not (dst / "cases").exists()
    assert not (dst / "sessions").exists()


@pytest.fixture(scope="module")
def m22_sources():
    roots = {}
    for key in ("kit", "review"):
        env = "GENESIS_M22_" + key.upper()
        assert os.environ.get(env), f"Set {env} to the locked --{key} directory"
        roots[key] = Path(os.environ[env]).resolve(strict=True)
    return roots


def _delivery_command(command, log):
    proc = subprocess.run(command, capture_output=True, timeout=120, creationflags=subprocess.CREATE_NO_WINDOW)
    log.mkdir()
    (log / "stdout").write_bytes(proc.stdout)
    (log / "stderr").write_bytes(proc.stderr)
    result = {"cwd": os.getcwd(), "argv": proc.args, "exit": proc.returncode}
    (log / "result.json").write_text(json.dumps(result), encoding="utf-8")
    return proc


def _package(bundle, phase, sources, log, *, expected=0):
    command = [sys.executable, "-B", str(SCRIPTS / "package_m22.py"), str(bundle), phase]
    for key, path in sources.items():
        command.extend(["--" + key, str(path)])
    proc = _delivery_command(command, log)
    assert proc.returncode == expected, (proc.stdout + proc.stderr).decode("utf-8", errors="replace")
    return proc


@pytest.fixture(scope="module")
def m22_frozen(tmp_path_factory, m22_sources):
    root = tmp_path_factory.mktemp("engineering")
    bundle = root / "bundle"
    proc = _package(bundle, "--freeze-client", m22_sources, root / "freeze")
    manifest = json.loads(proc.stdout)
    assert manifest == json.loads((bundle / "manifest.json").read_bytes())
    client, version = package_m22.verify_frozen_client_zip(bundle)
    package_m22.check.unpack_client(bundle, client, root / "unpacked", version)
    for name in ("SHA256SUMS.txt", "RECHECK.ps1"):
        shutil.copyfile(bundle / name, root / "freeze" / name)
    return bundle, package_m22.sha256(client), package_m22.sha256(bundle / "version.json"), manifest["tools"]


@pytest.mark.parametrize("key,rel,change,reason", [
    ("review", "M2.1/check_headless.py", "omit", "missing M2.1 review files"),
    ("review", "M21a-review-e0e54d7/gate.py", "alter", "M2.1 review digest mismatch"),
    ("review", "M2.1/cases/tee.json", "omit", "missing M2.1 review files"),
    ("review", "M2.1/cases/tee.json", "alter", "M2.1 review digest mismatch"),
    ("kit", "cases/triangle.json", "omit", "kit cases mismatch"),
    ("kit", "verify_prism.py", "alter", "kit digest mismatch"),
])
def test_d14_package_rejects_bad_input(tmp_path, m22_sources, key, rel, change, reason):
    root = tmp_path / key
    source = m22_sources[key]
    names = package_m22.check.KIT if key == "kit" else (
        p.relative_to(source).as_posix() for p in source.rglob("*") if p.is_file())
    for name in names:
        if change == "omit" and name == rel:
            continue
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source / name, path)
    if change == "alter":
        with (root / rel).open("ab") as f:
            f.write(b"\n")
    proc = _package(tmp_path / "out", "--pack-evidence", {**m22_sources, key: root},
                    tmp_path / "negative", expected=1)
    error = proc.stderr.decode("utf-8").splitlines()[-1].replace("\\", "/")
    assert reason in error and rel in error, error


@pytest.mark.parametrize("key", ["kit", "review"])
def test_d14_package_requires_explicit_root(tmp_path, m22_sources, key):
    other = {k: v for k, v in m22_sources.items() if k != key}
    proc = _package(tmp_path / "out", "--freeze-client", other, tmp_path / "negative", expected=2)
    assert f"required: --{key}" in proc.stderr.decode("utf-8")


def test_d14_recheck_script_fails_when_required_files_missing(tmp_path: Path, m22_frozen, m22_sources):
    # Reproduces the Round-1 audit negative probe: copy ONLY RECHECK.ps1 + SHA256SUMS.txt
    # into a clean directory (missing version.json, manifest.json, evidence zip, D09)
    # and pass a valid client ZIP -> MUST exit non-zero naming missing required files!
    recheck_dir = tmp_path / "partial_bundle"
    recheck_dir.mkdir()
    bundle, zip_hash, _, _ = m22_frozen
    for name in ("RECHECK.ps1", "SHA256SUMS.txt"):
        shutil.copyfile(bundle / name, recheck_dir / name)
    recheck_ps1 = recheck_dir / "RECHECK.ps1"
    client_zip = bundle / "Genesis-M2.2-x64.zip"
    assert package_m22.sha256(client_zip) == zip_hash
    proc = _delivery_command(
        [
            "powershell",
            "-NoProfile",
            "-ExecutionPolicy",
            "Bypass",
            "-File",
            str(recheck_ps1),
            "-Client",
            str(client_zip),
            "-Kit",
            str(m22_sources["kit"]),
            "-Python",
            sys.executable,
        ],
        tmp_path / "partial",
    )
    combined = (proc.stdout + proc.stderr).decode("utf-8", errors="replace")
    assert proc.returncode != 0, (
        "RECHECK.ps1 MUST exit non-zero when required bundle files / D09 evidence are missing!\n"
        f"{combined}"
    )
    assert "Missing required Genesis-M2.2-evidence.zip" in combined


def test_d12_audit_session_flags_zero_run_and_orphan_run_as_incomplete(tmp_path: Path):
    import record_m22_session as rec

    fake_client = tmp_path / "client"
    fake_client.mkdir()
    (fake_client / "world_release.exe").write_bytes(b"")

    # Case 1: 0 runs (only ready event) -> MUST be incomplete, human_verified=False!
    s_empty = tmp_path / "session_empty"
    (s_empty / "raw").mkdir(parents=True)
    (s_empty / "raw" / "events.jsonl").write_text(
        json.dumps({"event": "ready", "sample_mode": False, "design_state": "empty"}) + "\n",
        encoding="utf-8",
    )
    r_empty = rec.audit_session(s_empty, fake_client, s_empty / "audit.json")
    assert r_empty["audit_status"] == "incomplete"
    assert r_empty["human_verified"] is False
    assert any("no_completed_verified_trial" in issue for issue in r_empty["issues"])

    # Case 2: orphan run-1.json without start event -> MUST be incomplete!
    s_orphan = tmp_path / "session_orphan"
    (s_orphan / "raw").mkdir(parents=True)
    (s_orphan / "raw" / "events.jsonl").write_text(
        json.dumps({"event": "ready", "sample_mode": False, "design_state": "empty"}) + "\n",
        encoding="utf-8",
    )
    (s_orphan / "raw" / "run-1.json").write_text('{"records":[]}', encoding="utf-8")
    r_orphan = rec.audit_session(s_orphan, fake_client, s_orphan / "audit.json")
    assert r_orphan["audit_status"] == "incomplete"
    assert any("orphan_run_file_without_start" in issue for issue in r_orphan["issues"])


def test_d14_pack_evidence_preserves_frozen_client_zip_unchanged(tmp_path: Path, m22_frozen, m22_sources):
    # Verify package_m22 --freeze-client then --pack-evidence NEVER mutates Genesis-M2.2-x64.zip!
    bundle, zip_hash_1, ver_hash_1, tools = m22_frozen
    zip_path = bundle / "Genesis-M2.2-x64.zip"
    ver_path = bundle / "version.json"

    # Create minimal required docs & dummy evidence file, then run --pack-evidence
    (bundle / "VERDICT.md").write_text("# Verdict\n", encoding="utf-8")
    (bundle / "RECHECK_HANDOFF.md").write_text("# Handoff\n", encoding="utf-8")
    (bundle / "evidence").mkdir(parents=True)
    (bundle / "evidence" / "dummy.txt").write_text("ok\n", encoding="utf-8")
    time.sleep(1.1)  # ensure wall-clock second ticks so any accidental regeneration would change built_utc!

    _package(bundle, "--pack-evidence", m22_sources, tmp_path / "pack")
    assert package_m22.sha256(zip_path) == zip_hash_1, "Client ZIP was regenerated by --pack-evidence!"
    assert package_m22.sha256(ver_path) == ver_hash_1, "version.json was regenerated by --pack-evidence!"
    manifest = json.loads((bundle / "manifest.json").read_bytes())
    assert manifest["client_zip_sha256"] == zip_hash_1
    assert (bundle / "Genesis-M2.2-evidence.zip").is_file()
    assert manifest["tools"] == tools
    assert {k.removeprefix("review/"): v for k, v in tools.items() if k.startswith("review/")} == package_m22.REVIEW
    assert {k: tools[k] for k in package_m22.check.KIT} == package_m22.check.KIT
