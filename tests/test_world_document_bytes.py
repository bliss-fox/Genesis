"""R3 D01/D04. Keep byte-for-byte requests until they reach the real executable."""
import json
import os
from pathlib import Path
import subprocess
import sys

import pytest

from test_m22_source_bytes import CLI, TRIANGLE

VALID = json.dumps(TRIANGLE).encode()


def request(raw, tmp_path, accepted=False):
    path = tmp_path / "input.json"
    path.write_bytes(raw)
    replies = []
    for mode, arg in (("file", path), ("stdin", "-")):
        p = subprocess.run([CLI, arg], input=raw if mode == "stdin" else None, capture_output=True, timeout=60)
        (tmp_path / f"{mode}-{p.returncode}.json").write_bytes(p.stdout)
        (tmp_path / f"{mode}.err").write_bytes(p.stderr)
        replies.append((p.returncode, p.stdout))
    assert replies[0] == replies[1]
    code, output = replies[0]
    doc = json.loads(output.decode("utf-8"))
    if accepted:
        assert code == 0 and len(doc["records"]) == 1
        assert doc["trajectory"]["status"] == "passed" and doc["evaluation"]["status"] == "not_checked"
        record = doc["records"][0]
        assert record["design"] == json.loads(raw)["design"] and len(record["snapshots"]) == 4001
    else:
        assert code == 1 and doc["records"] == []
        assert doc["evaluation"]["status"] == doc["trajectory"]["status"] == "incomplete"
        assert doc["diagnostic"] and "\ufffd" not in doc["diagnostic"]
    return doc


@pytest.mark.parametrize("suffix", [b"\0", b"\0X", b"\x1aX", b"X", b"\t\r\n", b" {}\n", b" \n\0\t", b"\xff"])
def test_d01_full_document(tmp_path, suffix):
    assert len(VALID) == 525
    request(VALID + suffix, tmp_path, accepted=suffix == b"\t\r\n")


@pytest.mark.parametrize("fragment", [b"\xff", b"\xc0\xaf", b"\xed\xa0\x80", b"\xf4\x90\x80\x81", b"\xe1\x80", b"\0"])
def test_d04_locate_bad_string_bytes(tmp_path, fragment):
    old = json.dumps(TRIANGLE["design"]["part"]["density_source"]).encode()
    raw = VALID.replace(old, b'"' + fragment + b'"')
    offset = raw.index(fragment)
    diagnostic = request(raw, tmp_path)["diagnostic"]
    assert "density_source" in diagnostic and f"offset {offset}" in diagnostic
    assert fragment.hex(" ").upper() in diagnostic
    assert ("UTF-8" if fragment != b"\0" else "control") in diagnostic


def test_d04_escaped_backslash_and_unicode(tmp_path):
    old = json.dumps(TRIANGLE["design"]["part"]["density_source"]).encode()
    raw = VALID.replace(old, json.dumps("铝\\u0000 6061", ensure_ascii=False).encode()) + b" \n"
    request(raw, tmp_path, accepted=True)


def test_d01_bad_encoding_in_key_and_bare_non_ascii(tmp_path):
    for i, raw in enumerate((b'{"\xff":1e309}', b'{"a":\xe4\xb8\xad}', b'{"a":"\\\xe4\xb8\xad"}')):
        folder = tmp_path / str(i)
        folder.mkdir()
        request(raw, folder)


def test_d01_windows_path_is_not_converted_to_ansi(tmp_path):
    path = tmp_path / "零件-\U0001f9f0.json"
    path.write_bytes(VALID)
    p = subprocess.run([CLI, path], capture_output=True, timeout=60)
    assert p.returncode == 0 and len(json.loads(p.stdout)["records"][0]["snapshots"]) == 4001


@pytest.mark.parametrize(
    "raw",
    [
        # Direct duplicate key in nested part object
        VALID.replace(b'"id": "sample-sheet"', b'"id": "sample-sheet", "id": "sample-sheet-2"', 1),
        # Unicode-escaped duplicate key equivalent to "id"
        VALID.replace(b'"id": "sample-sheet"', b'"id": "sample-sheet", "\\u0069d": "sample-sheet-2"', 1),
        # Duplicate top-level key
        b'{"design": {}, "design": {}}',
    ],
)
def test_p1_3_rejects_duplicate_keys_and_escaped_duplicate_keys(tmp_path, raw):
    assert raw != VALID, "test input mutation did not apply"
    doc = request(raw, tmp_path, accepted=False)
    assert "duplicate" in doc["diagnostic"].lower(), doc["diagnostic"]


def test_p1_3_rejects_excessive_json_nesting_depth(tmp_path):
    deep = (b"[" * 200) + b"0" + (b"]" * 200)
    doc = request(deep, tmp_path, accepted=False)
    assert "depth" in doc["diagnostic"].lower() or "nesting" in doc["diagnostic"].lower(), doc["diagnostic"]


@pytest.mark.skipif(os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop")
def test_d04_unconfirmed_and_single_field_preservation(m22_blank_exe, tmp_path):
    from harness.window_driver import LiveDriver, VK_RETURN, VK_TAB, WM_IME_STARTCOMPOSITION, WM_IME_ENDCOMPOSITION

    with LiveDriver(m22_blank_exe, tmp_path / "trace", "--assist", "off") as w:
        def enter(event, **fields):
            cursor = w.rows()[-1]["wall_ms"]
            w.key(VK_RETURN)
            key = w.wait("key_message", since_ms=cursor, message=0x100, vk=VK_RETURN)
            decision = w.wait(event, since_ms=key["wall_ms"], revision=1)
            frame = w.present(since_ms=decision["wall_ms"], revision=1, **fields)
            assert key["event_number"] < decision["event_number"] < frame["event_number"]
            return decision

        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        w.text("0")
        w.send(WM_IME_STARTCOMPOSITION)
        for _ in range(2):
            reason = enter("creation_reject", composing=True, creation_points=0)["reason"]
            assert "未完成" in reason
        w.send(WM_IME_ENDCOMPOSITION)
        enter("creation_reject", composing=False, creation_points=0)
        w.text("0")
        w.key(VK_TAB)
        w.text("0")
        enter("sketch_point", creation_points=1)
        w.add_point_numeric(120, 0)
        w.add_point_numeric(0, 90)
        w.key(VK_RETURN)
        w.present(creation_stage="extrude")
        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        w.text("8.0000")
        w.key(VK_TAB)
        w.text("2500.000")
        enter("extrude_fields", creation_numeric=False)
        for field, value, thickness, density in ((1, "2600.0", "8.0000", "2600.0"), (0, "7.50", "7.50", "2600.0")):
            w.key(ord("E"))
            w.present(creation_numeric=True, field=0)
            if field == 1:
                w.key(VK_TAB)
                w.present(field=1)
            w.text(value)
            decision = enter("extrude_fields", creation_numeric=False)
            assert (decision["thickness_raw"], decision["density_raw"]) == (thickness, density)
        assert not any(e["event"] in ("commit", "start") for e in w.rows())
        w.key(VK_RETURN)
        w.present(revision=2, design_state="part_only")
        assert sum(e["event"] == "commit" for e in w.rows()) == 1
        part = json.loads((w.folder / "design-r2.json").read_bytes())["design"]["part"]
        assert (part["thickness_mm"], part["density_kg_m3"]) == (7.5, 2600)
