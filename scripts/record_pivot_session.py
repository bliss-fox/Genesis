"""Capture a manual M2.1c session without sending input. Recheck after the window closes.

record NEW_DIR --client UNPACKED_GENESIS_DIR
audit SESSION_DIR --client UNPACKED_GENESIS_DIR --out NEW_JSON

An event sequence cannot prove who operated a mouse. No mode grants G5.
"""

import argparse
import ctypes as ct
from ctypes.wintypes import HWND, POINT, RECT
from fractions import Fraction
import json
import os
from pathlib import Path
import subprocess
import time

from check_viewer import CASES, ROOT, digest, read, require
from recheck_m21c import audit, rows, write
from recheck_m21c_assist import check_session, load_weights
from world_reference import ALPHA_ATOL, L_PLATE, MASS_PROPERTIES_ATOL

STANDARD = read(CASES / "start.json")
PIN = STANDARD["design"]["hinge"]
WEIGHTS = ROOT / "apps/world_viewer/intent_weights.hpp"


def mechanics(pivot, measured):
    """Only for the checked +Z hinge, XY midplane and standard L plate."""
    x, y, z = [c - Fraction(str(p)) / 1000 for c, p in zip(L_PLATE.com_m, pivot, strict=True)]
    gx, gy, _ = (Fraction(str(g)) for g in STANDARD["simulation"]["gravity_m_s2"])
    mass = L_PLATE.mass_kg
    moment = L_PLATE.inertia_kg_m2[2][2] + mass * (x*x + y*y)
    torque = mass * (x*gy - y*gx)
    alpha = float(torque / moment)
    error = abs(measured - alpha)
    return dict(pivot_mm=pivot, com_from_pivot_m=list(map(float, [x, y, z])),
                axial_inertia_kg_m2=float(moment), gravity_torque_Nm=float(torque),
                predicted_rad_s2=alpha, chrono_rad_s2=measured, error_rad_s2=error,
                within_limit=error <= ALPHA_ATOL)


def require_normal(events):
    ready, = [e for e in events if e["event"] == "ready"]
    require(not ready["test_drag"] and ready["assist_mode"] == "model"
            and not ready["delay_result_ms"] and not ready["slow_ms"], "test flags or wrong provider")
    require(all(not e["injected"] for e in events if e["event"] == "preview"), "injected endpoint")
    return ready


def sequence(events, outcomes, complete):
    """Match a user attempt in order. Keep unsuccessful attempts in the raw log."""
    matched = {}
    picked = up = restored = False
    active, phase, free_revision = None, "initial", None
    at_origin = True
    for e in events:
        kind = e["event"]
        if kind == "pick" and e["id"] == PIN["id"]:
            picked = True
        elif kind == "edit_begin":
            up = False
        elif kind == "pointer_up":
            up = e["grabbed"]
            if not up and phase == "await_up":
                phase = "accepted"
        elif kind == "commit":
            outcome = outcomes.get(e["request_id"])
            previous_origin = at_origin
            at_origin = e["pivot_mm"] == PIN["pivot_mm"]
            phase = None
            if e["source"] == "undo" and at_origin:
                if e["base_revision"] == free_revision:
                    restored = True
                if "initial" not in matched:
                    phase = "initial"
            elif previous_origin and "initial" in matched and e["pivot_mm"][0] > PIN["pivot_mm"][0]:
                if up and outcome == "ignored" and e["source"] == "manual":
                    phase = "ignored"
                elif restored and outcome == "accepted" and e["source"] == "model":
                    phase = "await_up"
            up = False
        elif kind == "start":
            active = phase if picked else None
        elif (kind == "release" and active in ("initial", "ignored", "accepted")
              and e["run"] in complete and e["done"] and e["time_us"] == 1_000_000
              and e["reason"] == "space"):
            matched[active] = e["run"]
            if active == "ignored":
                restored = False
                free_revision = e["revision"]
            if active == "accepted":
                break
    return matched


def verify_client(client):
    version = read(client / "version.json")
    require(version["product"] == "Genesis M2.1c-fix"
            and version["parent"] == "fa2ab14ebfefb4322d65820fafdc3635139a76d8", "wrong release")
    for name in ("Genesis.exe", "world_release.exe", "world.dll", "start.json"):
        require(digest(client / name) == version["sha256"][name], f"changed {name}")
    require(read(client / "start.json") == STANDARD and
            digest(WEIGHTS) == version["weights_header_sha256"], "wrong initial design or weights")
    return digest(client / "version.json")


def trials_from_reports(raw, cli):
    """Retain rejected/cancelled trials too. Never infer success from CLI agreement alone."""
    physics = audit([raw], cli)
    complete = set()
    for trial in physics["reports"]:
        file = Path(trial["file"])
        trial["file"] = file.name
        serial = int(file.stem.split("-")[1])
        record, = read(file)["records"]
        suffix = "" if trial["revision"] == 1 else f'-{trial["revision"]}'
        source = read(raw / f"input{suffix}.json")
        point = record["design"]["hinge"]["pivot_mm"]
        expected = {**STANDARD, "design": {**STANDARD["design"], "hinge": {**PIN, "pivot_mm": point}}}
        require(source == expected and point[2] == PIN["pivot_mm"][2], "changed experiment")
        geometry = record["geometry"]
        delta = [abs(geometry["mass_kg"] - float(L_PLATE.mass_kg))]
        for values, reference in [(geometry["com_m"], L_PLATE.com_m),
                                  *zip(geometry["inertia_kg_m2"], L_PLATE.inertia_kg_m2, strict=True)]:
            delta.extend(abs(v - float(r)) for v, r in zip(values, reference, strict=True))
        trial.update(run=serial, geometry_within_limit=max(delta) <= MASS_PROPERTIES_ATOL)
        if record["status"] == "completed":
            calc = mechanics(point, record["initial_alpha_rad_s2"])
            trial.update(calc)
            if (trial["status"] == ("completed", "not_checked", "passed") and trial["frames"] == 4001
                    and record["clock"]["actual_step_us"] == 250 and record["clock"]["end_us"] == 1_000_000
                    and calc["within_limit"] and trial["geometry_within_limit"]):
                complete.add(serial)
    return physics, complete


def transparent_ink_canvas(hwnd):
    """Windows ink paints a monitor-sized, hit-test transparent input canvas even while idle."""
    user, kernel = ct.windll.user32, ct.windll.kernel32
    # Require layered, click-through, non-activating tool window. Other overlays still block.
    mask = 0x80000 | 0x20 | 0x8000000 | 0x80
    cls = ct.create_unicode_buffer(256)
    if (user.GetWindowLongW(hwnd, -20) & mask != mask or
            not user.GetClassNameW(hwnd, cls, len(cls)) or not cls.value.startswith("ShellHandwritingCanvas {")):
        return False
    owner = ct.c_ulong()
    if not user.GetWindowThreadProcessId(hwnd, ct.byref(owner)):
        return False
    kernel.OpenProcess.restype = ct.c_void_p
    handle = ct.c_void_p(kernel.OpenProcess(0x1000, False, owner.value))  # query basename and path only
    if not handle:
        return False
    try:
        image = ct.create_unicode_buffer(1024)
        size = ct.c_ulong(len(image))
        return bool(kernel.QueryFullProcessImageNameW(handle, 0, image, ct.byref(size))
                    and Path(image.value) == Path(os.environ["CommonProgramFiles"]) / "Microsoft Shared/Ink/TabTip.exe")
    finally:
        kernel.CloseHandle(handle)


def visible_client(hwnd, pid):
    """Fail closed on a non-foreground HWND, changed owner, or overlapping window above it."""
    user = ct.windll.user32
    user.GetForegroundWindow.restype = user.GetWindow.restype = user.WindowFromPoint.restype = HWND
    owner, origin, client = ct.c_ulong(), POINT(), RECT()
    thread = user.GetWindowThreadProcessId(hwnd, ct.byref(owner))
    if (not thread or owner.value != pid or user.GetForegroundWindow() != hwnd or user.IsIconic(hwnd)
            or not user.IsWindowVisible(hwnd) or not user.GetClientRect(hwnd, ct.byref(client))
            or not user.ClientToScreen(hwnd, ct.byref(origin))):
        return None
    x, y = origin.x, origin.y
    right, bottom = x + client.right, y + client.bottom
    if right <= x or bottom <= y:
        return None
    for px in (x, (x+right)//2, right-1):
        for py in (y, (y+bottom)//2, bottom-1):
            if user.WindowFromPoint(POINT(px, py)) != hwnd:
                return None
    seen = set()
    above = user.GetWindow(hwnd, 3)  # GW_HWNDPREV
    while above:
        if above in seen:
            return None
        seen.add(above)
        if user.IsWindowVisible(above) and not user.IsIconic(above):
            other, cloaked = RECT(), ct.c_ulong()
            if not user.GetWindowRect(above, ct.byref(other)):
                return None
            if x < other.right and other.left < right and y < other.bottom and other.top < bottom:
                ct.windll.dwmapi.DwmGetWindowAttribute(above, 14, ct.byref(cloaked), ct.sizeof(cloaked))
                if not cloaked.value and not transparent_ink_canvas(above):
                    return None
        above = user.GetWindow(above, 3)
    return thread, (x, y, right, bottom)


def grab_client(recorder, ready, pid, present):
    """Only request the client rectangle. Discard a grab on focus/position/ownership changes."""
    hwnd = ready["hwnd"]
    location = visible_client(hwnd, pid)
    if not location:
        return None
    thread, bounds = location
    x, y, right, bottom = bounds
    if (right-x, bottom-y) != (present["width"], present["height"]):
        return None
    try:
        # With DX12 flip presentation the window DC may keep returning the launch frame.
        # Sample the composited client rectangle, guarded on both sides of the grab.
        image = recorder.grab(bbox=bounds, all_screens=True)
    except OSError:  # HWND closed while the capture was starting.
        return None
    if visible_client(hwnd, pid) != location or image.size != (right-x, bottom-y):
        return None
    return thread, image


def screenshots(proc, folder, recorder):
    """Save changing frames only. Bind each sample to the last observed Present, not scan-out."""
    log = folder / "raw/events.jsonl"
    while not log.exists():
        if proc.poll() is not None:
            return
        time.sleep(.05)
    line = frame_line = shots = 0
    ready = present = last = None
    repeat_after = None
    with log.open("rb") as stream, (folder / "capture.jsonl").open("x", encoding="utf8") as index:
        while proc.poll() is None:
            time.sleep(.06)
            while payload := stream.readline():
                if not payload.endswith(b"\n"):
                    stream.seek(-len(payload), 1)
                    break
                line += 1
                e = json.loads(payload)
                if e["event"] == "ready":
                    ready = e
                if ready and e["event"] == "present":
                    present, frame_line = e, line
            if present is None:
                continue
            key = tuple(present.get(k) for k in (
                "revision", "state", "time_us", "selected", "draft_id", "seq", "suggestion_id",
                "eye", "width", "height", "assist_mode", "hover"))
            # DX12 Present can return before the visible change. Sample a steady ghost again.
            if key == last and (repeat_after is None or present["wall_ms"] < repeat_after):
                continue
            sample = grab_client(recorder, ready, proc.pid, present)
            if not sample:
                continue
            repeat_after = present["wall_ms"] + 150 if key != last and present["suggestion_id"] else None
            last = key
            thread, image = sample
            timestamp = time.time_ns()
            shots += 1
            file = folder / f"shot-{shots:05d}.jpg"
            image.save(file, quality=94, subsampling=0)
            row = dict(file=file.name, sha256=digest(file), pid=proc.pid, thread=thread, hwnd=ready["hwnd"],
                       captured_ns=timestamp, event_line=frame_line, last_present_ms=present["wall_ms"],
                       run=present["run"], time_us=present["time_us"], revision=present["revision"],
                       suggestion_id=present["suggestion_id"])
            print(json.dumps(row), file=index, flush=True)
            if shots == 1:
                print("First visible client frame saved", file, flush=True)


def coverage(folder, events, ready, pid):
    seen_runs, seen_suggestions, threads = set(), set(), set()
    shots = rows(folder / "capture.jsonl")
    for i, shot in enumerate(shots, 1):
        frame = events[shot["event_line"]-1]
        require(shot["file"] == f"shot-{i:05d}.jpg" and
                shot["sha256"] == digest(folder / shot["file"]), "missing or changed screenshot")
        require(shot["pid"] == pid and shot["hwnd"] == ready["hwnd"] and frame["event"] == "present"
                and frame["wall_ms"] == shot["last_present_ms"]
                and all(frame[k] == shot[k] for k in ("run", "time_us", "revision", "suggestion_id")),
                "screenshot trace mismatch")
        threads.add(shot["thread"])
        if frame["suggestion_id"] and frame["candidate_acceptable"]:
            seen_suggestions.add(frame["suggestion_id"])
        if frame["run"] and 0 < frame["time_us"] < 1_000_000:
            seen_runs.add(frame["run"])
    require(len(threads) <= 1, "different window threads")
    different = len({shot["sha256"] for shot in shots})
    return dict(shots=len(shots), near_active_runs=sorted(seen_runs),
                distinct_images=different,
                near_acceptable_ids=sorted(seen_suggestions))


def review(folder, client):
    raw = folder / "raw"
    recording = read(folder / "recording.json")
    require(recording["version_sha256"] == verify_client(client), "different package")
    require(read(raw / "input.json") == STANDARD, "different initial experiment")
    path = raw / "events.jsonl"
    events = rows(path)
    ready = require_normal(events)
    require(ready["session"].endswith("-" + str(recording["pid"])), "wrong process")
    advice = check_session(path, *load_weights(WEIGHTS), set(), layout=True)
    actions = {r["id"]: r["outcome"] for r in advice["requests"] if r["recomputed"] and r["mode"] == "model"}
    physics, complete = None, set()
    if any(e["event"] == "start" for e in events) or any(raw.glob("run-*.json")):
        physics, complete = trials_from_reports(raw, client / "world_release.exe")
    matched = sequence(events, actions, complete)
    captures = coverage(folder, events, ready, recording["pid"])
    revisions = {e["revision"]: e["request_id"] for e in events if e["event"] == "commit"}
    selected = {revisions[e["revision"]] for e in events if e["event"] == "start"
                and e["run"] in (matched.get("ignored"), matched.get("accepted"))}
    ids = {e["candidate_id"] for e in events if e["event"] == "assist_visible" and e["request_id"] in selected}
    found = (len(matched) == 3 and len(ids) == 2 and captures["distinct_images"] > 1
             and ids <= set(captures["near_acceptable_ids"])
             and set(matched.values()) <= set(captures["near_active_runs"]))
    return dict(status="needs_operator_and_image_review" if found else "incomplete",
                human_verified=False, matched_runs=matched, coverage=captures, model=advice, physics=physics)


def record(folder, client):
    from PIL import ImageGrab

    version = verify_client(client)
    folder.mkdir(parents=True)
    ct.windll.user32.SetProcessDpiAwarenessContext(ct.c_void_p(-4))
    startup = subprocess.STARTUPINFO()
    startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
    startup.wShowWindow = 1
    with subprocess.Popen([client / "Genesis.exe", client / "start.json", "--out", folder / "raw"],
                          cwd=client, startupinfo=startup) as proc:
        write(folder / "recording.json", dict(pid=proc.pid, version_sha256=version,
                                              arguments=["start.json", "--out", "raw"], started_ns=time.time_ns()))
        print(f"Genesis PID {proc.pid}, capturing visible client into {folder}", flush=True)
        screenshots(proc, folder, ImageGrab)
    require(proc.returncode == 0, f"Genesis exited with {proc.returncode}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("record", "audit"))
    parser.add_argument("folder", type=Path)
    parser.add_argument("--client", type=Path, required=True)
    parser.add_argument("--out", type=Path, help="new report file (audit only)")
    args = parser.parse_args()
    folder, client = args.folder.resolve(), args.client.resolve()
    if (args.action == "audit") != bool(args.out):
        parser.error("supply --out only when auditing")
    if args.action == "record":
        record(folder, client)
    report = review(folder, client)
    write(args.out or folder / "review.json", report)
    print(report["status"], report["matched_runs"], report["coverage"])
    if report["status"] == "incomplete":
        raise SystemExit(2)


if __name__ == "__main__":
    main()
