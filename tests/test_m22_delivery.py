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
