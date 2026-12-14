"""Direct Win32 message regressions. The foreground keyboard suite uses SendInput separately."""

import json
import os
from pathlib import Path

import pytest

pytestmark = pytest.mark.skipif(
    os.getenv("GENESIS_WINDOW") != "1", reason="requires visible DX12 desktop"
)


@pytest.fixture
def editor(tmp_path, monkeypatch):
    monkeypatch.syspath_prepend(str(Path(__file__).resolve().parents[1] / "scripts"))
    import exercise_pivot as p

    with p.win.launch(tmp_path, "text") as w:
        start = p.frame(w)
        w.click(p.point(start["pin_px"]))
        w.click(p.center(p.frame(w, selected="pin-01"), "label"))
        p.frame(w, edit_mode="numeric", revision=1)
        yield p, w


def unchanged(w):
    assert not any(r["event"] in ("commit", "start") for r in w.rows())
    assert not any(w.folder.glob("input-*.json"))
    assert not any(w.folder.glob("view-*.json"))
    assert not any(w.folder.glob("run-*.json"))


def test_bad_field_cannot_commit_an_earlier_prefix(editor):
    p, w = editor
    for n, value in enumerate(
        ("1，2", "1 2", "1中2", "1e309", "1e-", "NaN", "inf", "", "8\u00a05", "1.2.3")
    ):
        axis = "xy"[n % 2]
        w.click(p.center(p.frame(w), "field_" + axis))
        if value:
            p.text(w, value)
        else:
            p.key(w, 8)
        if n % 2:
            w.click(p.center(p.frame(w), "apply"))
        else:
            p.key(w, p.ENTER)
        p.key(w, p.ENTER)
        p.key(w, p.SPACE)
        rejected = p.frame(
            w, edit_mode="numeric", revision=1, run=0, pivot_mm=[60, 15, 0]
        )
        assert axis.upper() in rejected["edit_error"], (value, rejected["buffer"])
        unchanged(w)
        w.click(p.center(rejected, "field_" + axis))
        p.text(w, "60" if axis == "x" else "15")
    w.click(p.center(p.frame(w), "field_x"))
    p.text(w, "1.11375e+2")
    p.key(w, p.ENTER)
    p.key(w, p.ENTER)
    p.frame(w, edit_mode="idle", revision=2, pivot_mm=[111.375, 15, 0])
    assert len([r for r in w.rows() if r["event"] == "commit"]) == 1


def test_wide_decimal_is_not_deleted(editor):
    p, w = editor
    p.text(w, "１．２")
    assert p.frame(w, edit_mode="numeric")["buffer"][0] == "1.2"
    p.key(w, p.ENTER)
    p.frame(w, edit_mode="idle", revision=2, pivot_mm=[1.2, 15, 0])


@pytest.mark.parametrize("confirm", ["enter", "button"])
def test_unfinished_composition_cannot_confirm_the_visible_prefix(editor, confirm):
    p, w = editor
    p.text(w, "97")
    w.send(0x10D)  # WM_IME_STARTCOMPOSITION, no committed result
    if confirm == "button":
        w.click(p.center(p.frame(w), "apply"))
    else:
        p.key(w, p.ENTER)
    row = p.frame(w, edit_mode="numeric", revision=1)
    assert row["edit_error"]
    w.send(0x10E)  # WM_IME_ENDCOMPOSITION
    # An unconfirmed composition must not turn the next digit into a valid suffix.
    p.text(w, "8")
    p.key(w, p.ENTER)
    p.frame(w, edit_mode="numeric", revision=1)
    unchanged(w)
    p.key(w, p.ESC)
    p.frame(w, edit_mode="idle", revision=1)


def test_repeat_in_text_is_distinct_from_command_repeat(editor):
    p, w = editor
    p.key(w, "1")
    w.send(0x100, ord("1"), (1, 0x4000))  # WM_KEYDOWN, previous state down
    p.key(w, "0")
    assert p.frame(w, edit_mode="numeric")["buffer"][0] == "110"
    p.key(w, p.ENTER)
    p.frame(w, edit_mode="idle", revision=2, pivot_mm=[110, 15, 0])


def test_coalesced_text_and_backspace_preserve_character_count(editor):
    p, w = editor
    # Post the Win32 repeat count directly, independent of the keyboard's repeat speed.
    assert p.win.USER.PostMessageW(w.hwnd, 0x100, ord("1"), 3)
    assert p.win.USER.PostMessageW(w.hwnd, 0x102, ord("7"), 2)
    assert p.frame(w, edit_mode="numeric")["buffer"][0] == "11177"
    assert p.win.USER.PostMessageW(w.hwnd, 0x100, 8, 2)
    p.key(w, p.ENTER)
    p.frame(w, edit_mode="idle", revision=2, pivot_mm=[111, 15, 0])


def test_queued_digit_before_enter_and_tab(editor):
    p, w = editor
    # This path never reaches SendInput. Keep it separate from the IME defect.
    for rev, prefix in enumerate(("12", "11", "10"), 2):
        if rev != 2:
            p.key(w, "E")
            p.frame(w, edit_mode="numeric")
        p.text(w, prefix)
        p.key(w, "0")
        if rev == 3:
            p.key(w, p.TAB)
            p.key(w, "1")
            p.key(w, "5")
        p.key(w, p.ENTER)
        p.frame(w, edit_mode="idle", revision=rev, pivot_mm=[int(prefix + "0"), 15, 0])
        assert json.loads((w.folder / f"input-{rev}.json").read_bytes())["design"][
            "hinge"
        ]["pivot_mm"] == [
            int(prefix + "0"),
            15,
            0,
        ]
