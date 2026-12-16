"""M2.1c native acceptance. Run with a Chinese keyboard layout and an idle desktop.

Mouse movements are Win32 messages. The demo and C6 comparison conditions use
the same explicit, logged last drag sample in world mm, before candidate creation.
Intent, stale-response, fault and performance sessions use pixel drags throughout.
"""

import argparse
import ctypes as ct
import json
import platform
import subprocess
import sys
import time
import winreg
from collections import Counter
from contextlib import contextmanager, nullcontext
from ctypes import wintypes as wt
from pathlib import Path

import numpy as np

import assist_metrics
import check_pivot
import exercise_keyboard as keys
import exercise_pivot as p
import exercise_viewer as win
import recheck_m21c
from check_viewer import digest, read
from exercise_keyboard import check
from exercise_pivot import point, save
from exercise_viewer import LEFT, MOVE, USER, require

keys.VK.update(F8=0x77, F=ord("F"), H=ord("H"))
EXACT_SAMPLE = 0x8000 + 21  # WM_APP + 21, requires --test-drag --out


@contextmanager
def launch(*args, **kwargs):
    """Reserve a foreground test window. Never try to regain focus during a test."""
    with win.launch(*args, **kwargs) as w:
        pid = wt.DWORD()
        thread = USER.GetWindowThreadProcessId(w.hwnd, ct.byref(pid))
        require(thread and pid.value == w.proc.pid and w.proc.poll() is None, "wrong process")
        if USER.GetForegroundWindow() != w.hwnd:
            # Same initial activation as the keyboard suite, before any input.
            # A later loss of focus always raises; never resume an interrupted gesture.
            if not USER.SetForegroundWindow(w.hwnd):
                subprocess.run([
                    "powershell.exe", "-NoProfile", "-NonInteractive", "-Command",
                    "Add-Type -AssemblyName Microsoft.VisualBasic; "
                    f"[Microsoft.VisualBasic.Interaction]::AppActivate({w.proc.pid})",
                ], creationflags=subprocess.CREATE_NO_WINDOW, timeout=8, check=True)
            until = time.monotonic() + 5
            while USER.GetForegroundWindow() != w.hwnd and time.monotonic() < until:
                time.sleep(0.05)

        def guard():
            front = USER.GetForegroundWindow()
            owner = wt.DWORD()
            current = USER.GetWindowThreadProcessId(front, ct.byref(owner))
            if (front != w.hwnd or current != thread or owner.value != w.proc.pid
                    or w.proc.poll() is not None):
                raise keys.ForegroundLost("Foreground changed. Stopped test input and capture.")

        guard()
        post, capture = w.send, w.capture
        inputs = []
        origin = time.perf_counter_ns()

        def checked_send(message, key=0, point=None):
            guard()
            inputs.append([time.perf_counter_ns() - origin, message, key, point])
            post(message, key, point)

        def checked_capture(*args, **kwargs):
            guard()
            return capture(*args, **kwargs)

        w.send, w.capture = checked_send, checked_capture
        try:
            yield w
        finally:
            w.send, w.capture = post, capture
            save(w.folder / "sent-messages.json", {
                "pid": w.proc.pid, "hwnd": w.hwnd, "thread": thread, "origin_ns": origin,
                "fields": ["elapsed_ns", "message", "wparam", "xy"], "input": inputs,
            })


def rows(w, kind):
    return [e for e in w.rows() if e["event"] == kind]


def drag(s, delta, samples=1, exact=None, hint=None, resume=None):
    w = s.w
    start = resume or point(s.row["pin_px"])
    end = (start[0] + delta[0], start[1] + delta[1])
    if resume is None:
        w.send(LEFT, 1, start)
    for i in range(1, samples + 1):
        if samples > 1:
            time.sleep(0.019)
        w.send(MOVE, 1, point(np.array(start) + np.array(delta) * i / samples))
    if exact is not None:
        x, y, z = exact
        require(z == s.row["pivot_mm"][2], "out-of-plane point")
        s.guard()
        require(USER.PostMessageW(w.hwnd, EXACT_SAMPLE, round(x * 1000), round(y * 1000)),
                "drag sample rejected")
        s.log(method="WM_APP+21", time_ns=time.perf_counter_ns(), drag_mm=exact)
    if hint:
        s.keys(hint)
    return end


def swing(s, shot=False):
    s.runs += 1
    w = s.w
    s.send([("Space", False)])
    try:
        w.wait("present", run=s.runs)
        if shot:
            time.sleep(0.30)
            w.shot(f"swing-{s.runs}")
        result = w.wait("result", result_run=s.runs)
        require(result["applied"] and result["status"] == "completed", result)
        check(s.observe("held", 0.25 if shot else 0.08), run=s.runs, time_us=1_000_000,
              state="completed", suggestion_id="")
    finally:
        s.send([("Space", True)])
    check(s.observe("restored", 0.22), run=0, time_us=0, suggestion_id="")


def precise_drop(s, free, level, mode, tag, movie=False):
    w, base = s.w, s.row
    origin = read(w.folder / "view.json")["geometry"]["origin_mm"]
    target = win.project(base, np.array(free) - origin)
    delta = np.subtract(target, point(base["pin_px"])).tolist()
    end = drag(s, delta, 42 if movie else 20, exact=free)
    preview = check(s.observe(tag, 0.45), edit_mode="drag", revision=base["revision"],
                    pivot_mm=base["pivot_mm"], assist_mode=mode, draft_mm=free)
    if mode == "off":
        require(not preview["suggestion_id"], "suggestion when off")
    else:
        require(preview["suggestion_id"], "expected visible level suggestion")
        check(preview, suggestion_mm=level)
    w.shot(tag)
    if movie:
        time.sleep(0.70)
    return end, preview


def demo(s, kit):
    w = s.w
    refs = {"start": [60, 15, 0], "free": [120, 18, 0], "reference-only": [120, 15, 0]}
    for name, pivot in refs.items():
        require(read(kit / "cases" / f"{name}.json")["design"]["hinge"]["pivot_mm"] == pivot,
                "independent fixture changed")
    start, free, level = refs.values()
    w.shot("initial")
    w.send(MOVE, 0, point(s.row["pin_px"]))
    time.sleep(0.4)
    check(s.click("pin"), selected="pin-01", assist_mode="model")
    w.shot("selected")
    time.sleep(0.4)
    swing(s, shot=True)
    check(s.row, revision=1, pivot_mm=start)
    for rev, tag in ((2, "ignore"), (4, "accept")):
        end, _ = precise_drop(s, free, level, "model", tag, movie=True)
        if tag == "accept":
            check(s.keys("Tab", repeat=5), revision=rev, edit_mode="idle", pivot_mm=level,
                  suggestion_id="")
            time.sleep(0.45)
        w.send(LEFT + 1, 0, end)
        target = level if tag == "accept" else free
        check(s.observe("release mouse"), revision=rev, pivot_mm=target, suggestion_id="")
        w.shot(f"committed-{rev}")
        time.sleep(0.35)
        swing(s, shot=True)
        check(s.keys("Z"), revision=rev + 1, pivot_mm=start, suggestion_id="")
        time.sleep(0.4)
    check(s.keys("Y"), revision=6, pivot_mm=level)
    swing(s, shot=True)
    check(s.keys("F8"), assist_mode="off", revision=6)
    check(s.keys("Z"), revision=7, pivot_mm=start)
    check(s.keys("E"), edit_mode="numeric", field=0)
    s.type(str(level[0]), delay=0.19)
    check(s.keys("Tab"), field=1, revision=7)
    check(s.type(str(level[1]), delay=0.19), draft_mm=level, suggestion_id="")
    w.shot("manual")
    time.sleep(0.55)
    check(s.keys("Enter"), revision=8, pivot_mm=level, assist_mode="off")
    swing(s, shot=True)
    time.sleep(0.65)
    s.history(["move", "undo", "move", "undo", "redo", "undo", "move"])
    require([e["source"] for e in rows(w, "commit") if e["action"] == "move"]
            == ["manual", "model", "numeric"], "wrong commit attribution")
    require([e["status"] for e in rows(w, "assist_reply")] == ["level", "level"],
            "demo did not receive two independent level suggestions")
    require(len(rows(w, "assist_visible")) == 2, "missing visible suggestions")


def verify_demo(folder, exe, kit):
    canonical = None
    summary = []
    for n, name in enumerate(("start", "free", "reference-only", "reference-only", "reference-only"), 1):
        path = folder / f"run-{n}.json"
        subprocess.run([sys.executable, "-B", kit / "check_headless.py", "--exe", exe,
                        "--compare", name, path], check=True, timeout=60)
        raw = read(path)
        record = raw["records"][0]
        summary.append({"run": n, "revision": record["revision"], "case": name,
                        "alpha_rad_s2": record["initial_alpha_rad_s2"],
                        "frames": len(record["snapshots"]), "sha256": digest(path)})
        if name == "reference-only":
            for section in (record, raw["evaluation"], raw["trajectory"]):
                section.pop("revision")
            if canonical is None:
                canonical = raw
            require(canonical == raw, "different geometry, motion or verdict for same design")
    save(folder / "verified-runs.json", summary)


def begin_pending(s, delta=(147, -7)):
    w = s.w
    before = len(rows(w, "assist_request"))
    end = drag(s, delta)
    draft = check(s.observe("pending"), revision=1, edit_mode="drag", suggestion_id="")
    request = w.wait("assist_request", draft_id=draft["draft_id"])
    require(len(rows(w, "assist_request")) == before + 1, "unexpected request count")
    return end, request["request_id"]


def stale(s):
    """Send real invalidating actions while the test provider ignores cancellation."""
    w = s.w
    s.keys("1")
    for reason in ("cancel", "object", "move", "numeric", "disable", "capture", "trial"):
        end, request = begin_pending(s)
        s.log(scenario=reason, request_id=request)
        if reason in ("cancel", "object", "trial"):
            p.key(w, p.ESC)
            w.send(LEFT + 1, 0, end)
            if reason == "object":
                w.click(win.project(s.row, (35, 6, 5)))
            if reason == "trial":
                w.send(win.DOWN, win.SPACE)
        elif reason == "move":
            w.send(MOVE, 1, (end[0] + 12, end[1] - 20))
            p.key(w, p.TAB)
            check(s.observe("new point", 0.05), edit_mode="drag", suggestion_id="", revision=1)
            p.key(w, p.ESC)
        elif reason == "numeric":
            p.key(w, "E")
            p.key(w, p.TAB)
        elif reason == "disable":
            p.key(w, 0x77)
        else:
            w.send(0x215)  # WM_CAPTURECHANGED
        reply = w.wait("assist_reply", request_id=request, status="stale")
        current = check(s.observe(reason), revision=1, suggestion_id="")
        if reason == "object":
            check(current, selected="example-01")
        if reason == "numeric":
            check(current, edit_mode="numeric", field=1)
            p.key(w, p.ESC)
        if reason == "disable":
            check(current, edit_mode="drag", assist_mode="off")
            p.key(w, p.TAB)
            check(s.observe("off"), edit_mode="drag", revision=1, suggestion_id="")
            p.key(w, p.ESC)
            p.key(w, 0x77)
        if reason == "trial":
            s.runs += 1
            require(reply["run"] == s.runs, "old reply was not delivered during the trial")
            p.key(w, p.TAB)
            check(s.observe("Tab while running"), run=s.runs, edit_mode="idle", revision=1)
            w.wait("result", result_run=s.runs)
            w.wait("present", run=s.runs, time_us=1_000_000)
            w.send(win.UP, win.SPACE)
        w.send(LEFT + 1, 0, end)
        check(s.observe("after old reply"), revision=1, run=0, edit_mode="idle", suggestion_id="")
    s.history([])
    require(not rows(w, "assist_visible"), "stale ghost appeared")


def reordered(s):
    w = s.w
    end, first = begin_pending(s)
    p.key(w, p.ESC)
    w.send(LEFT + 1, 0, end)
    end = drag(s, (183, -9))
    w.wait("assist_reply", request_id=first, status="stale")
    current = check(s.observe("after reverse"), edit_mode="drag", revision=1)
    a, b = rows(w, "assist_request")
    require([e["request_id"] for e in rows(w, "assist_reply")] == [b["request_id"], first],
            "did not observe reverse delivery")
    require(a["draft_id"] != b["draft_id"] == current["draft_id"], "cross-gesture proposal")
    require([e["request_id"] for e in rows(w, "assist_visible")] == [b["request_id"]],
            "wrong request presented")
    level = next(c for c in b["candidates"] if c["kind"] == "level")
    check(current, suggestion_id=level["id"], suggestion_mm=level["point_mm"])
    check(s.keys("Tab", repeat=4), revision=2, pivot_mm=level["point_mm"])
    w.send(LEFT + 1, 0, end)
    check(s.observe("single commit"), revision=2)
    s.history(["move"])


def duplicate(s):
    w = s.w
    end = drag(s, (172, -8))
    w.wait("assist_reply", status="duplicate")
    require(check(s.observe("duplicate"), revision=1)["suggestion_id"], "missing accepted reply")
    require(len(rows(w, "assist_visible")) == 1, "duplicate ghost")
    p.key(w, p.ESC)
    w.send(LEFT + 1, 0, end)
    check(s.observe("cancel duplicate"), revision=1, suggestion_id="")
    s.history([])


def disconnected(s):
    w = s.w
    end = drag(s, (160, -8))
    w.wait("assist_reply", status="disconnect")
    free = check(s.keys("Tab"), revision=1, edit_mode="drag", suggestion_id="")["draft_mm"]
    w.send(LEFT + 1, 0, end)
    check(s.observe("release"), revision=2, pivot_mm=free)
    check(s.keys("E"), edit_mode="numeric")
    s.commit(111.375, 15, 3, reselect=False)
    check(s.keys("Z", ctrl=True), revision=4, pivot_mm=free)
    check(s.keys("Y", ctrl=True), revision=5, pivot_mm=[111.375, 15, 0])
    swing(s)
    s.history(["move", "move", "undo", "redo"])
    require(not rows(w, "assist_visible"), "ghost after disconnect")


def intent(s):
    w = s.w
    check(s.keys("1"), assist_mode="model")
    scenarios = [
        ((171, -9), None, "level"), ((171, -9), "F", "free"),
        ((143, -69), None, "free"), ((143, -69), "H", "level"),
        ((2, -1), None, "abstain"), ((-133, 7), None, "level"),
        ((-161, -62), None, "free"), ((167, 9), "F", "free"),
        ((129, -58), "H", "level"), ((158, -8), None, "level"),
        ((213, -11), None, "level"), ((201, 10), None, "level"),
    ]
    results = []
    for i, (delta, hint, expected) in enumerate(scenarios, 1):
        end = drag(s, delta, 1 if expected == "abstain" else 8, hint=hint)
        frame = check(s.observe(f"context-{i}", 0.32), revision=1, edit_mode="drag")
        req = w.wait("assist_request", draft_id=frame["draft_id"])
        reply = w.wait("assist_reply", request_id=req["request_id"])
        status = reply["status"]
        chosen = json.loads(reply["raw"])
        candidates = req["candidates"]
        if status == "abstain":
            require(chosen == {"abstain": True}, "missing abstention")
        else:
            source = next(c for c in candidates if c["kind"] == status)
            require(chosen == {"candidate_id": source["id"]}, "unexpected model output")
        require(bool(frame["suggestion_id"]) == (status == "level"), "hidden or wrong suggestion")
        if i <= 5:
            w.shot(f"context-{i}")
        if status != "level":
            check(s.keys("Tab"), edit_mode="drag", revision=1, suggestion_id="")
        action = "ignore" if i == len(scenarios) else "escape"
        if action == "escape":
            p.key(w, p.ESC)
        w.send(LEFT + 1, 0, end)
        after = check(s.observe(action), edit_mode="idle", revision=2 if action == "ignore" else 1)
        results.append({
            "delta_px": delta, "hint": hint, "expected": expected, "status": status,
            "matched": status == expected, "request_id": req["request_id"],
            "reply": chosen, "order": [c["kind"] for c in candidates],
            "free_mm": frame["draft_mm"], "action": action, "pivot_mm": after["pivot_mm"],
        })
        save(w.folder / "probes.json", results)
    orders = {r["order"][0] for r in results}
    ids = {c["id"] for req in rows(w, "assist_request") for c in req["candidates"]}
    require(orders == {"level", "free"} and len(ids) > 2, "candidate permutation not exercised")
    require(all(r["matched"] for r in results), "intent misses, see probes.json")
    require(results[-1]["pivot_mm"] == results[-1]["free_mm"], "pixel drag changed on release")
    swing(s)
    s.history(["move"])


def comparison(s, mode):
    """Record every attempt, including intentionally wrong Tab and any failed final design."""
    w = s.w
    tasks = assist_metrics.plans(mode)
    save(w.folder / "plan.json", tasks)
    s.keys("1")
    origin = read(w.folder / "view.json")["geometry"]["origin_mm"]

    def move(mm, tag, hint=None, resume=None):
        target = win.project(s.row, np.array(mm)-origin)
        delta = np.subtract(target, resume or point(s.row["pin_px"])).tolist()
        end = drag(s, delta, 20, exact=mm, hint=hint, resume=resume)
        preview = s.observe(tag, 0.45)
        w.shot(tag)
        return end, preview

    for task in tasks:
        check(s.row, edit_mode="idle", pivot_mm=task["start_mm"], assist_mode=task["mode"])
        tag = task["task"]
        s.log(begin_task=tag, intent=task["initial_intent"])
        start = s.row["wall_ms"]
        end = None
        if task["first_drop_mm"]:
            end, _ = move(task["first_drop_mm"], tag + "-before")
            s.log(changed_to=task["intent"])
        end, frame = move(task["drop_mm"], tag, task["hint"], end)
        if task["inject_wrong_accept"]:
            s.keys("Tab")
            w.send(LEFT + 1, 0, end)
            s.observe("deliberate wrong acceptance")
            s.keys("Z")
            end, _ = move(task["drop_mm"], tag + "-correction")
        elif task["intent"] == "defer":
            s.keys("Esc")
        elif task["intent"] == "level":
            if frame.get("candidate_acceptable"):
                s.keys("Tab")
            else:
                x, y, _ = task["target_mm"]
                s.keys("E")
                s.type(str(x))
                s.keys("Tab")
                s.type(str(y))
                s.keys("Enter")
        w.send(LEFT + 1, 0, end)
        after = s.observe("release")
        events = [e for e in w.rows() if start < e["wall_ms"] <= after["wall_ms"]]
        begin = next((i for i, e in enumerate(events) if e["event"] == "edit_begin"), 0)
        result = assist_metrics.record_trial(w.folder, task, events[begin:])
        print("C6 automation only", tag, "wrong accepts", result["wrong_accepts"], flush=True)
        if task != tasks[-1] and after["pivot_mm"] != task["start_mm"]:
            s.log(setup="undo to restore initial condition")
            s.keys("Z")


def performance(s, mode):
    """Brief initial hold to put inference in flight, then 160 continuous updates at 60 Hz."""
    w, paths = s.w, []
    s.keys("1")
    for i, sign in enumerate((1, -1, 1), 1):
        x, y = point(s.row["pin_px"])
        path = [(x + sign * d, y - sign * round(d / 20)) for d in range(80, 241)]
        paths.append(path)
        w.send(LEFT, 1, (x, y))
        w.send(MOVE, 1, path[0])
        time.sleep(0.20)
        start = time.perf_counter()
        for n, xy in enumerate(path[1:], 1):
            time.sleep(max(0, start + n / 60 - time.perf_counter()))
            w.send(MOVE, 1, xy)
        s.observe("end of drag", 0.78)
        w.shot(f"held-{i}")
        w.send(LEFT + 1, 0, path[-1])
        check(s.observe("release"), edit_mode="idle", revision=i + 1)
    save(w.folder / "sent.json", paths)
    events = w.rows()
    metrics = assist_metrics.performance_rows(mode, paths, events)
    save(w.folder / "metrics.json", metrics)
    s.history(["move"] * 3)
    check_pivot.latency(w.folder, events)
    assist_metrics.check_performance(metrics)


def scenarios(only, kit):
    def test(mode):
        return ["--test-assist", mode]

    def normal(mode):
        return ["--assist", mode]

    if only in (None, "demo"):
        yield "demo", ["--test-drag"], lambda s: demo(s, kit)
    if only in (None, "intent"):
        yield "intent", normal("model"), intent
    if only in (None, "isolation"):
        yield "stale", test("late"), stale
        yield "reverse", test("reverse"), reordered
        yield "duplicate", test("duplicate"), duplicate
        yield "disconnected", test("disconnect"), disconnected
        yield "closing", test("late"), begin_pending
        yield "reopen", normal("model"), lambda s: check(
            s.keys("Tab", delay=0.6), revision=1, suggestion_id="", edit_mode="idle")
    if only in (None, "comparison"):
        for mode in ("off", "rule", "model", "control"):
            opt = normal("model" if mode == "control" else mode)
            yield "comparison-" + mode, opt + ["--test-drag"], lambda s, m=mode: comparison(s, m)
    if only in (None, "performance"):
        for mode in ("off", "rule", "model", "slow", "disconnect"):
            opt = test(mode) if mode in ("slow", "disconnect") else normal(mode)
            yield "performance-" + mode, opt, lambda s, m=mode: performance(s, m)


def audit(folder, exe):
    events = recheck_m21c.rows(folder / "events.jsonl")
    require(events[-1]["event"] == "close", "incomplete session")
    ready, = [e for e in events if e["event"] == "ready"]
    require(ready["api"] == "DX12" and ready["work_id"], "not a live session")
    initial = read(folder / "view.json")
    views = {1: initial}
    proposals, outcomes = {}, []
    visible = None
    for e in events:
        kind = e["event"]
        if kind == "commit":
            view = read(folder / f"view-{e['revision']}.json")
            require(e["revision"] == len(views) + 1 and e["base_revision"] == len(views),
                    "revision mismatch")
            require(all(view[k] == initial[k] for k in ("mesh", "geometry", "simulation")),
                    "pivot edit changed part, mass or solver")
            views[e["revision"]] = view
            if e.get("request_id"):
                entry = proposals[e["request_id"]]
                option = "free" if e["source"] == "manual" else "level"
                require(e["pivot_mm"] == entry["positions"][option], "wrong committed point")
                if option == "level":
                    require(entry["visible"] and e["source"] == entry["mode"],
                            "accepted an invisible or mismatched suggestion")
                entry["commit"] = {"source": e["source"], "pivot_mm": e["pivot_mm"]}
        elif kind == "assist_request":
            view = views[e["revision"]]
            require(e["base_revision"] == e["revision"] and e["work_id"] == ready["work_id"]
                    and e["design_fingerprint"] == view["design_fingerprint"]
                    and e["part_id"] == view["design"]["part"]["id"]
                    and e["hinge_id"] == view["design"]["hinge"]["id"]
                    and e["interaction_generation"] == e["generation"]
                    and e["stable_ms"] >= 120, "stale or premature request")
            positions = {c["kind"]: c["point_mm"] for c in e["candidates"]}
            free = positions["free"]
            require(positions["level"] == [free[0], view["design"]["hinge"]["pivot_mm"][1], free[2]],
                    "non-deterministic candidate")
            require(e["request_id"] not in proposals, "reused request")
            proposals[e["request_id"]] = {
                "mode": e["assist_mode"], "request": e, "responses": [], "visible": None,
                "outcome": None, "positions": positions, "commit": None,
            }
        elif kind == "assist_reply":
            proposals[e["request_id"]]["responses"].append(e)
        elif kind == "assist_visible":
            visible = proposals[e["request_id"]]
            require(not visible["outcome"] and visible["responses"][0]["status"] == "level",
                    "expired or unselected proposal presented")
            require(json.loads(visible["responses"][0]["raw"]) == {"candidate_id": e["candidate_id"]},
                    "presented a different choice")
            visible["visible"] = e
        elif kind == "assist_invalidate":
            proposals[e["request_id"]]["outcome"] = e["reason"]
            visible = None
        elif kind == "present" and e["suggestion_id"]:
            req = visible["request"]
            require(e["edit_mode"] == "drag" and e["run"] == 0
                    and all(e[k] == req[k] for k in ("draft_id", "generation", "seq", "revision", "assist_mode"))
                    and e["suggestion_id"] == visible["visible"]["candidate_id"]
                    and e["suggestion_mm"] == visible["positions"]["level"]
                    and e["draft_mm"] == visible["positions"]["free"], "ghost crossed context")
    outcomes = list(proposals.values())
    save(folder / "advice.json", outcomes)
    print("Requests", dict(Counter(p["mode"] for p in outcomes)),
          "Replies", dict(Counter(e["status"] for p in outcomes for e in p["responses"])))
    if any(e["event"] == "start" for e in events):
        report = recheck_m21c.audit([folder], exe)
        save(folder / "physics.json", report)
        print("Compared", report["frames"], "primary snapshots, max alpha error", report["max_alpha_error"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--kit", required=True, type=Path, help="M2.1, containing check_headless.py")
    parser.add_argument("--viewer", type=Path, default=win.APP)
    parser.add_argument("--exe", type=Path, default=win.ROOT / "build/world/world_release.exe")
    groups = ("demo", "intent", "isolation", "comparison", "performance")
    parser.add_argument("--only", choices=groups)
    parser.add_argument("--performance-width", type=int, choices=(960, 1440))
    parser.add_argument("--no-movie", action="store_true", help="repeat demo without the recorder")
    args = parser.parse_args()
    if args.performance_width and args.only != "performance":
        parser.error("--performance-width requires --only performance")
    if args.only is None:
        # WGC 2.0.1 can fault in start_free_threaded on the next HWND after
        # the recording worker exits. End its process before the next group.
        for group in groups:
            cmd = [sys.executable, "-B", "-u", __file__, *sys.argv[1:], "--only", group]
            print("Starting", time.strftime("%Y-%m-%dT%H:%M:%S%z"), subprocess.list2cmdline(cmd), flush=True)
            subprocess.run(cmd, check=True)
            print("Finished", group, time.strftime("%Y-%m-%dT%H:%M:%S%z"), "exit 0", flush=True)
        return
    win.APP, win.CASES = args.viewer.resolve(), args.kit.resolve() / "cases"
    exe = args.exe.resolve()
    require(read(win.CASES / "start.json") == read(check_pivot.CASES / "start.json"),
            "start.json differs from acceptance kit")
    hashes = {f.name: digest(f) for f in (win.APP, win.APP.with_name("world.dll"))}
    require(hashes["world.dll"] == digest(exe.with_name("world.dll")), "different world.dll builds")
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as cpu:
        info = {"cpu": winreg.QueryValueEx(cpu, "ProcessorNameString")[0], "os": platform.platform()}
    for name, options, action in scenarios(args.only, args.kit):
        with launch(args.root, name, "start", "--hz", "60", *options) as w:
            save(w.folder / "machine.json", {**info, **hashes, "options": options})
            s = keys.Session(w, "scan", exe)
            if name.startswith("performance-"):
                if args.performance_width:
                    r = wt.RECT(0, 0, args.performance_width, 900)
                    style = USER.GetWindowLongW(w.hwnd, -16)
                    exstyle = USER.GetWindowLongW(w.hwnd, -20)
                    require(USER.AdjustWindowRectExForDpi(ct.byref(r), style, False, exstyle,
                                                          USER.GetDpiForWindow(w.hwnd)), "client size")
                    require(USER.SetWindowPos(w.hwnd, None, 0, 0, r.right-r.left, r.bottom-r.top, 0x16), "resize")
                    w.wait("present", width=args.performance_width, height=900)
                width = USER.GetSystemMetrics(0)
                if width >= 2400:
                    require(USER.SetWindowPos(w.hwnd, None, width - 1560, 40, 0, 0, 0x15), "position")
                time.sleep(8)  # Let startup and desktop pointer messages settle before timing.
            record = name == "demo" and not args.no_movie
            with p.recording(w) if record else nullcontext():
                action(s)
            if name == "closing":
                close_time = time.monotonic()
                old_work = w.wait("ready")["work_id"]
            if name == "reopen":
                require(w.wait("ready")["work_id"] != old_work, "work identity reused")
                require(not any(e["event"] in ("assist_request", "assist_reply", "assist_visible",
                                               "commit", "start") for e in w.rows()), "reopen contamination")
        if name == "closing":
            require(time.monotonic() - close_time < 4, "stalled shutdown")
        audit(w.folder, exe)
        if name == "demo":
            verify_demo(w.folder, exe, args.kit)
        print("PASS", name, flush=True)


if __name__ == "__main__":
    main()
