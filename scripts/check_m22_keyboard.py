"""Foreground-only Chinese system keyboard regression. Requires a reserved desktop.

Runs the original P1/P2 assertions on the explicit frozen sample, and separately
exercises X/Y/thickness/density on a fresh empty stage. No global layout changes.
"""
import argparse
from contextlib import contextmanager, nullcontext
from pathlib import Path
import time

from capture_m22 import USER
import exercise_keyboard as keyboard
from exercise_m22 import LiveDriver
import exercise_pivot as pivot
import exercise_viewer as viewer
from record_m22_session import _identity, _loaded, write_json
from recheck_m22 import decode, digest, require

JOBS = [("p1-scan-1", "scan", 1), ("p1-scan-2", "scan", 2), ("p1-scan-3", "scan", 3),
        ("p2-vk", "vk", 0), ("p2-scan", "scan", 0), ("fields", "scan", None)]
BAD_VALUES = [(mode, value) for mode in ("scan", "vk", "unicode", "WM_CHAR")
              for value in ("1E309", "1E-999")] + [("unicode", "1，2"), ("WM_CHAR", "1，2")]


@contextmanager
def _guard_messages(session):
    """Protect targeted pointer/character diagnostics as well as each system packet."""
    original = session.w.send

    def checked(*args, **kwargs):
        session.guard()
        original(*args, **kwargs)

    session.w.send = checked
    try:
        yield
    finally:
        session.w.send = original


def _response(seq, key, method, adopted):
    """Identify the exact packet and the first subsequent presentation in a fresh suffix."""
    keys = [i for i, event in enumerate(seq) if event["event"] == "key_message"]
    if method == "WM_CHAR":
        require(not keys, "Unexpected physical keys during directed diagnostic")
        after = -1
    else:
        if len(keys) < 2:
            return None
        down, up = [seq[i] for i in keys]
        vk = 231 if method == "unicode" else keyboard.VK[key]
        require(down["vk"] == up["vk"] == vk and down["message"] == 256 and up["message"] == 257
                and down["layout"] == up["layout"] == 0x0804 and not down["repeat"]
                and down["count"] == up["count"] == 1, f"wrong key sequence: {key}")
        if method in ("scan", "vk"):
            require(down["scan"] == up["scan"] == USER.MapVirtualKeyW(vk, 0) != 0, "scan code mismatch")
        after = keys[-1]
    if method in ("WM_CHAR", "unicode"):
        chars = [i for i, e in enumerate(seq) if e["event"] == "text_message" and e["message"] == 258]
        if not chars:
            return None
        require(len(chars) == 1 and seq[chars[0]]["value"] == ord(key), "UTF-16 mismatch")
        after = max(after, chars[0])
    if adopted:
        found = [i for i, e in enumerate(seq) if e["event"] == adopted]
        if not found:
            return None
        require(len(found) == 1 and found[0] > keys[0], f"wrong {adopted} order")
        after = max(after, found[0])
    return next((e for e in seq[after+1:] if e["event"] == "present"), None)


def _press(session, key, method="scan", adopted=None):
    w = session.w
    cursor = len(w.rows())
    if method == "WM_CHAR":
        session.guard()
        session.log(sent_ms=(time.perf_counter_ns() - session.t0) / 1e6, method=method, char=key)
        w.send(pivot.CHAR, ord(key))
    else:
        session.send([(key, False), (key, True)], method)
    deadline = time.monotonic() + 8
    while time.monotonic() < deadline:
        session.guard()
        seq = w.rows()[cursor:]
        row = _response(seq, key, method, adopted)
        if row:
            session.row = row
            session.log(observed=key, method=method, cursor=cursor, wall_ms=row["wall_ms"],
                        revision=row["revision"], field=row.get("field"), buffer=row.get("buffer"),
                        draft=row.get("creation_seq"), edit_error=row["edit_error"])
            return seq
        time.sleep(.01)
    raise TimeoutError((w.folder, key, adopted, "missing matching packet or presentation"))


def _type(session, value, method="scan"):
    for char in value:
        _press(session, char, method)


def _field(session, name, index, corrected, draft, checks):
    for method, text in BAD_VALUES:
        keyboard.check(session.row, creation_numeric=True, field=index, revision=1)
        _type(session, text, method)
        require(session.row["buffer"][index].lower() == text.lower(), f"mangled {name} {text}")
        events = _press(session, "Enter", adopted="creation_reject")
        rejection, = [e for e in events if e["event"] == "creation_reject"]
        row = keyboard.check(session.row, creation_numeric=True, field=index, revision=1, run=0)
        require(rejection["revision"] == 1 and rejection["draft_id"] == draft
                and rejection["generation"] == row["generation"]
                and rejection["stage"] == int(name in ("厚度", "密度"))
                and rejection["reason"] == row["edit_error"] == f"{name} 需要完整的有限数值，请修改后确认"
                and row["buffer"][index].lower() == text.lower(), f"wrong rejection {name} {text}")
        checks.append(dict(name=name, field=index, method=method, input=text, buffer=row["buffer"],
                           reason=row["edit_error"], draft=draft, reject_ms=rejection["wall_ms"],
                           present_ms=row["wall_ms"]))
    _type(session, "１．２", "unicode")
    require(session.row["buffer"][index] == "1.2", f"normalization failed: {name}")
    _press(session, "Tab")
    _press(session, "Tab")
    _type(session, corrected)
    require(session.row["buffer"][index] == corrected, f"correction failed: {name}")


def fields(session):
    w = session.w
    checks = []
    rows = _press(session, "E", adopted="creation_begin")
    draft = next(e["draft_id"] for e in rows if e["event"] == "creation_begin")
    _field(session, "X", 0, "0", draft, checks)
    _press(session, "Tab")
    _field(session, "Y", 1, "0", draft, checks)
    _press(session, "Enter", adopted="sketch_point")
    for x, y in (("120", "0"), ("0", "90")):
        _press(session, "E")
        _type(session, x)
        _press(session, "Tab")
        _type(session, y)
        _press(session, "Enter", adopted="sketch_point")
    _press(session, "Enter", adopted="sketch_closed")
    _press(session, "E")
    _field(session, "厚度", 0, "8", draft, checks)
    _press(session, "Tab")
    _field(session, "密度", 1, "2500", draft, checks)
    _press(session, "Enter", adopted="extrude_fields")
    require(not any(e["event"] in ("start", "commit") for e in w.rows()), "premature trial or commit")
    _press(session, "Enter", adopted="build_result")
    row = keyboard.check(session.row, revision=2, design_state="part_only", formal_part_count=1)
    events = w.rows()
    committed, = [e for e in events if e["event"] == "commit"]
    require(committed["action"] == "create_part" and committed["draft_id"] == draft
            and committed["revision"] == 2 and row["part_id"] == committed["part_id"]
            and not any(e["event"] == "start" for e in events)
            and sum(e["event"] == "creation_reject" for e in events) == len(checks) == 4 * len(BAD_VALUES),
            "unexpected history")
    part = decode((w.folder / "design-r2.json").read_bytes())["design"]["part"]
    require(part["outline_mm"] == [[0, 0], [120, 0], [0, 90]] and part["thickness_mm"] == 8
            and part["density_kg_m3"] == 2500 and part["density_source"] == "用户输入",
            "wrong corrected part")
    write_json(w.folder / "field-checks.json", dict(rejected=checks, corrected=part))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("root", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--only", choices=("p1", "p2", "fields", "movie"))
    args = ap.parse_args()
    root, client = args.root.resolve(), args.client.resolve()
    identity = _identity(client)
    viewer.APP, viewer.CASES = client / "Genesis.exe", client / "cases"
    expected = decode((client / "version.json").read_bytes())["sha256"]
    require(digest(viewer.CASES / "start.json") == expected["cases/start.json"], "wrong sample")
    cli = client / "world_release.exe"
    jobs = JOBS if not args.only else [job for job in JOBS if job[0].startswith(args.only)]
    if args.only == "movie":
        jobs = [("movie", "scan", 1)]
    root.mkdir(parents=True)
    for name, kind, index in jobs:
        launch = (LiveDriver(viewer.APP, root / name, "--assist", "off") if index is None else
                  viewer.launch(root, name, "start", "--assist", "off"))
        with launch as w:
            loaded = _loaded(w.proc, client, identity["runtime_sha256"])
            write_json(w.folder / "keyboard-runtime.json", dict(input_injection=True, human_verified=False,
                                                               identity=identity, loaded=loaded))
            session = keyboard.Session(w, kind, cli)
            ready = w.wait("ready")
            require(ready["sample_mode"] is (index is not None) and ready["assist_mode"] == "off",
                    "wrong startup mode")
            recording = pivot.recording(w) if name == "movie" else nullcontext()
            with _guard_messages(session), recording:
                if index is None:
                    fields(session)
                elif index:
                    keyboard.invalid_input(session, index, name == "movie")
                else:
                    keyboard.shortcuts(session)
            require(all(e.get("assist_mode", "off") == "off" and e["event"] != "assist_request"
                        for e in w.rows()), "unexpected assistance")
    print("D13 keyboard checks completed", [name for name, _, _ in jobs], flush=True)


if __name__ == "__main__":
    main()
