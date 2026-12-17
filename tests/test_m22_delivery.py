"""M2.2/D14. The full, freshly resealed package mutations run via check_m22_negatives.py."""

import json
from pathlib import Path
import sys
from zipfile import ZipFile

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))


def test_d14_reject_duplicate_start_before_any_lookup(tmp_path):
    import audit_m22

    starts = [{"event": "start", "run": i, "run_id": f"w-{i}"} for i in range(1, 10)]
    starts[-1] = starts[-2]
    (tmp_path / "events.jsonl").write_text("".join(json.dumps(e) + "\n" for e in starts))
    with pytest.raises(ValueError, match="duplicate start.*8"):
        audit_m22.audit_history(tmp_path)


def test_d14_kit_cannot_self_certify_wing_or_change_case_set(tmp_path):
    import recheck_m22

    (tmp_path / "cases").mkdir()
    # Every manifest entry can be internally consistent while the contents are wrong.
    for name in recheck_m22.KIT:
        (tmp_path / name).write_bytes(b"{}")
    with pytest.raises(ValueError, match="kit digest"):
        recheck_m22.verify_kit(tmp_path)
    (tmp_path / "cases/extra.json").write_bytes(b"{}")
    with pytest.raises(ValueError, match="kit cases"):
        recheck_m22.verify_kit(tmp_path)


@pytest.mark.parametrize("alias", ["Tools/X.txt", "tools/x.txt.", "tools/../x.txt", "tools/x.txt:stream"])
def test_d14_reject_archive_aliases_before_unpacking(tmp_path, alias):
    import recheck_m22

    with ZipFile(tmp_path / "bad.zip", "x") as z:
        z.writestr("tools/x.txt", b"ok")
        z.writestr(alias, b"invalid")
    with ZipFile(tmp_path / "bad.zip") as z, pytest.raises(ValueError):
        recheck_m22.members(z)


def test_d14_preserve_repeated_runs_but_reject_substituted_design():
    import audit_m22

    runs = [{"run": i, "revision": rev} for i, rev in enumerate((7, 7, 10, 12), 1)]
    expected = [(7, "A"), (10, "B"), (12, "A")]
    assert audit_m22.match_intent(runs, expected, {7: "A", 10: "B", 12: "A"}) == [7, 10, 12]
    with pytest.raises(ValueError, match="intent"):
        audit_m22.match_intent(runs, expected, {7: "A", 10: "A", 12: "A"})


def test_d14_reject_duplicate_json_members_and_nonfinite():
    import recheck_m22

    for raw in (b'{"a":1,"a":2}', b'{"id":NaN}', b'{"revision":1e309}', b'{"x":1e-999}'):
        with pytest.raises(ValueError):
            recheck_m22.decode(raw)


def test_c_suite_isolates_recorder_but_runs_every_original_group(tmp_path, monkeypatch):
    import exercise_assist as assist
    calls = []
    argv = [assist.__file__, str(tmp_path), "--kit", str(tmp_path / "kit"),
            "--viewer", "frozen/Genesis.exe", "--exe", "frozen/world_release.exe"]
    monkeypatch.setattr(sys, "argv", argv)
    monkeypatch.setattr(assist, "read", lambda path: pytest.fail("coordinator entered a live scenario"))
    monkeypatch.setattr(assist.subprocess, "run", lambda cmd, *, check: calls.append((cmd, check)))
    assist.main()
    assert [cmd[-1] for cmd, _ in calls] == ["demo", "intent", "isolation", "comparison", "performance"]
    for cmd, checked in calls:
        assert checked and cmd[:3] == [sys.executable, "-B", "-u"]
        assert cmd[3:-2] == argv and cmd[-2] == "--only"


def test_d13_gate_root_manifest_and_isolated_static_preflight(tmp_path):
    """D13 dependency preflight: shared gate-root manifest resolves completely with restricted PathFinder."""
    import os
    import subprocess
    import recheck_m21c

    scripts_src = Path(__file__).resolve().parents[1] / "scripts"
    client = tmp_path / "client"
    (client / "cases").mkdir(parents=True)
    (client / "world_release.exe").write_bytes(b"cli")
    (client / "world.dll").write_bytes(b"dll")
    (client / "cases" / "start.json").write_text("{}", encoding="utf-8")

    gate_root = tmp_path / "gate-root"
    staged = recheck_m21c.stage_gate_root(gate_root, client / "world_release.exe", client, scripts_dir=scripts_src)
    assert "m22_target.py" in recheck_m21c.GATE_ROOT_SCRIPTS
    assert set(staged["scripts"]) == set(recheck_m21c.GATE_ROOT_SCRIPTS)
    assert set(p.name for p in (gate_root / "scripts").iterdir()) == set(recheck_m21c.GATE_ROOT_SCRIPTS)

    # Positive check: isolated static preflight resolves every local import strictly inside gate-root/scripts.
    report = recheck_m21c.verify_gate_root_dependencies(gate_root, source_scripts_dir=scripts_src)
    assert report["preflight_only"] is True and report["d13_signed"] is False
    assert set(report["files"]) == set(recheck_m21c.GATE_ROOT_SCRIPTS)
    resolved_mods = {(r["from"], r["module"]) for r in report["resolutions"]}
    assert ("exercise_viewer.py", "m22_target") in resolved_mods
    assert ("exercise_viewer.py", "capture_m22") in resolved_mods
    assert ("exercise_viewer.py", "record_m22_session") in resolved_mods
    assert ("exercise_viewer.py", "recheck_m22") in resolved_mods
    assert ("check_viewer.py", "recheck_m22") in resolved_mods
    assert ("record_m22_session.py", "audit_m22") in resolved_mods
    assert ("recheck_m22.py", "audit_m22") in resolved_mods
    for r in report["resolutions"]:
        assert Path(r["resolved_path"]).resolve().parent == (gate_root / "scripts").resolve()

    # Negative check: deleting any required dependency (e.g. m22_target.py or audit_m22.py) accurately names it,
    # even when PYTHONPATH points to the dev checkout (isolated subprocess with -I).
    for missing_file, missing_mod, importer in (
        ("m22_target.py", "m22_target", "exercise_viewer.py"),
        ("audit_m22.py", "audit_m22", "record_m22_session.py|recheck_m22.py"),
        ("recheck_m22.py", "recheck_m22", "exercise_viewer.py|capture_m22.py|check_viewer.py"),
    ):
        neg_root = tmp_path / f"neg-{missing_mod}"
        recheck_m21c.stage_gate_root(neg_root, client / "world_release.exe", client, scripts_dir=scripts_src)
        (neg_root / "scripts" / missing_file).unlink()
        with pytest.raises(ValueError, match=rf"{missing_mod}.*({importer})"):
            recheck_m21c.verify_gate_root_dependencies(neg_root)

    # Subprocess isolation check via CLI `preflight-gate` from temp cwd with `-I` and polluted PYTHONPATH.
    env = {k: v for k, v in os.environ.items() if k.upper() != "PYTHONPATH"}
    env["PYTHONPATH"] = str(scripts_src)
    preflight_out = tmp_path / "preflight.json"
    proc = subprocess.run(
        [sys.executable, "-I", "-B", "-X", "utf8", str(scripts_src / "recheck_m21c.py"),
         "preflight-gate", str(gate_root), "--source-scripts", str(scripts_src), "--out", str(preflight_out)],
        cwd=str(tmp_path), env=env, capture_output=True, text=True, check=True,
    )
    isolated = json.loads(preflight_out.read_text(encoding="utf-8"))
    assert isolated["files"] == report["files"]
    assert isolated["preflight_only"] is True and isolated["d13_signed"] is False
    assert all(Path(r["resolved_path"]).resolve().parent == (gate_root / "scripts").resolve()
               for r in isolated["resolutions"])

    # Negative subprocess check: deleted m22_target.py must fail even with PYTHONPATH pointing to dev scripts.
    bad_cli_root = tmp_path / "neg-cli-m22-target"
    recheck_m21c.stage_gate_root(bad_cli_root, client / "world_release.exe", client, scripts_dir=scripts_src)
    (bad_cli_root / "scripts" / "m22_target.py").unlink()
    bad_proc = subprocess.run(
        [sys.executable, "-I", "-B", "-X", "utf8", str(scripts_src / "recheck_m21c.py"),
         "preflight-gate", str(bad_cli_root)],
        cwd=str(tmp_path), env=env, capture_output=True, text=True,
    )
    assert bad_proc.returncode != 0
    assert "m22_target" in bad_proc.stderr and "exercise_viewer.py" in bad_proc.stderr


def test_d13_suite_gate_client_uses_shared_manifest_without_running_gui(tmp_path, monkeypatch):
    """Verify recheck_m21c.suite --client --parts gate builds the real gate-root via shared manifest."""
    from types import SimpleNamespace
    import recheck_m21c

    scripts_src = Path(__file__).resolve().parents[1] / "scripts"
    client_dir = tmp_path / "extracted_client"
    (client_dir / "cases").mkdir(parents=True)
    app = client_dir / "Genesis.exe"
    cli = client_dir / "world_release.exe"
    dll = client_dir / "world.dll"
    app.write_bytes(b"app")
    cli.write_bytes(b"cli")
    dll.write_bytes(b"dll")
    (client_dir / "cases" / "start.json").write_text("{}", encoding="utf-8")

    review = tmp_path / "review"
    (review / "M2.1").mkdir(parents=True)
    (review / "M21a-review-e0e54d7").mkdir(parents=True)
    helper = review / "M2.1/check_headless.py"
    gate = review / "M21a-review-e0e54d7/gate.py"
    helper.write_bytes(b"helper")
    gate.write_bytes(b"gate")

    out = tmp_path / "suite_out"
    called = []
    monkeypatch.setattr(recheck_m21c, "extract", lambda _zip, _out: (app, cli))
    monkeypatch.setattr(recheck_m21c, "digest", lambda p: (
        "37a21e90415de1cb2dac59bff30513774d874c468f7f42d6dd0bc47f29d71e6d" if p == helper else
        "ff0bc90692df2a7ee5412e686a40cdde571510d9fe6ad7e6967bb767c9f0db69" if p == gate else
        recheck_m21c.check_viewer.digest(p) if hasattr(recheck_m21c, "check_viewer") else
        __import__("check_viewer").digest(p)
    ))
    monkeypatch.setattr(recheck_m21c, "run", lambda _out, name, *argv, cwd=None: called.append((name, cwd)))
    monkeypatch.setattr(recheck_m21c, "audit", lambda _roots, _cli: {"counts": {}, "frames": 0, "max_alpha_error": None})

    args = SimpleNamespace(out=out, review=review, client=tmp_path / "fake.zip", parts=["gate"], extra=("0", "0"))
    recheck_m21c.suite(args)

    assert called == [("gate", out / "gate-root")]
    # Verify actual suite-created gate-root with real digest function.
    monkeypatch.undo()
    report = recheck_m21c.verify_gate_root_dependencies(out / "gate-root", source_scripts_dir=scripts_src)
    assert set(report["files"]) == set(recheck_m21c.GATE_ROOT_SCRIPTS)
    assert "m22_target.py" in report["files"]


