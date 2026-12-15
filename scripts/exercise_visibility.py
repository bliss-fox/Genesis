"""V1–V12 native P2 visibility tests. Use --verify to recheck saved frames without input."""

import argparse
import ctypes as ct
import math
from pathlib import Path

import numpy as np
from PIL import Image

import exercise_assist as a
from assist_metrics import occlusion
from exercise_assist import keys, win, drag, rows, point, read, save, check, require

REPRO = {"V1": ((1320, 540), None), "V2": ((891, 540), "H")}
PROBES = {
    "V4": {f"{x}-{y}": (x, y) for x in (420, 1020) for y in (360, 540)},
    "V5": {f"{x}-{y}": (x, y) for x in (5, 860, 1435) for y in (5, 540, 895)
           if (x, y) != (860, 540)},
    "V6": {"close": (956, 455), "ambiguous": (956, 451)},
    "V7": {"top-left": (190, 300), "oblique": (190, 360)},
}
GROUPS = [*REPRO, "V3", *PROBES, "V8-V9", "V10", "V11-V12"]


def overlap(first, second):
    x, y, w, h = first
    u, v, s, t = second
    return x < u+s and u < x+w and y < v+t and v < y+h


def measure(folder, frame, tag):
    """Use the actual camera and final screenshot, independent of the HUD permission bit."""
    origin = read(folder / "view.json")["geometry"]["origin_mm"]
    level = [frame["draft_mm"][0], *frame["pivot_mm"][1:]]
    x, y = win.project(frame, np.subtract(level, origin))
    scale = min(1.12*frame["dpi"]/96, frame["width"]/1020, frame["height"]/620)
    radius = 17 if math.dist(frame["draft_px"], [x, y]) >= 17*scale else 24
    r = (radius+2)*scale
    marker = [x-r, y-r, 2*r, 2*r]
    # fa2ab14 does not report its readout. Recover it from that version's layout.
    u, v = np.array(frame["draft_px"])/scale
    old = [min(max(u-123, 10), frame["width"]/scale-256), v-92 if v>170 else v+36, 246, 56]
    readout = frame.get("free_readout_rect", [value*scale for value in old])
    with Image.open(folder / f"{tag}.png") as image:
        require(image.size == (frame["width"], frame["height"]), "wrong client dimensions")
        # Centred on the independent projection, even if the viewer claims a different one.
        span = math.ceil(r + 3*scale)
        def region(cx, cy):
            return np.asarray(image.crop((cx-span, cy-span, cx+span, cy+span)).convert("RGB"), dtype=int)
        pixels = region(x, y)
        free = region(*point(frame["draft_px"]))
    yy, xx = np.ogrid[-span:span, -span:span]
    diamond = abs(abs(xx) + abs(yy) - radius*scale) < 3*scale
    lilac = np.max(abs(pixels - (202, 183, 255)), axis=2) < 25
    ring = abs(np.hypot(xx, yy) - 9.5*scale) < 2.5*scale
    mint = np.max(abs(free - (95, 232, 201)), axis=2) < 25
    return dict(projected_px=[x, y], marker=marker, readout=readout,
                readout_source="logged" if "free_readout_rect" in frame else "fa2ab14 reconstructed",
                overlaps=bool(readout and overlap(marker, readout)),
                mint_pixels=int(np.count_nonzero(mint & ring)),
                lilac_pixels=int(np.count_nonzero(lilac & diamond)))


def verify_red(root):
    for group, (end, hint) in REPRO.items():
        folder = root / group
        events = a.recheck_m21c.rows(folder / "events.jsonl")
        actual = read(folder / "observed.json")
        f = actual["preview"]
        stats = measure(folder, f, "preview")
        require(f in events and f["suggestion_id"] and point(f["draft_px"]) == end
                and actual["hint"] == hint and actual["reply"]["status"] == "level", "wrong red sample")
        require(stats["overlaps"] and not stats["lilac_pixels"] and stats["mint_pixels"] >= 16,
                "expected an occluded candidate but a visible free point")
        commit, = [e for e in events if e["event"] == "commit"]
        require(commit["source"] == "model" and commit["revision"] == 2
                and commit["pivot_mm"] == f["suggestion_mm"] and not actual["passed"],
                "expected a hidden acceptance")
        print("Confirmed pre-fix hidden Tab", group, stats)


def resize(s, width):
    s.guard()
    h = s.w.hwnd
    rect = win.RECT()
    require(win.USER.GetWindowRect(h, ct.byref(rect)), "GetWindowRect")
    outer = width + rect.right - rect.left - s.row["width"]
    require(win.USER.SetWindowPos(h, None, 0, 0, outer, rect.bottom-rect.top, 6), "resize")
    # Try the *old* permission immediately. Also test the settled narrow layout separately.
    s.send([("Tab", False), ("Tab", True)])
    check(s.observe("resize", .45), width=width, edit_mode="drag", revision=1)


def exercise(s, group):
    w = s.w
    frames = {}

    def capture(tag, wait=.36):
        frame = check(s.observe(tag, wait), edit_mode="drag")
        w.shot(tag)
        frames[tag] = frame["wall_ms"]
        return frame

    def move(end, hint="H", samples=5):
        drag(s, np.subtract(end, point(s.row["pin_px"])).tolist(), samples=samples, hint=hint)

    def release(end):
        w.send(win.LEFT+1, 0, end)
        return s.observe("after release")

    def cancel(end):
        check(s.keys("Esc"), revision=1, edit_mode="idle")
        release(end)

    if group != "V3":
        check(s.keys("1"), revision=1, assist_mode="model", pivot_mm=[60, 15, 0])
    if group in REPRO:
        end, hint = REPRO[group]
        move(end, hint, samples=24)
        preview = capture("preview", .38)
        after_tab = s.keys("Tab", repeat=4)
        released = release(end)
        w.shot("released")
        save(w.folder / "observed.json", dict(
            start=point(preview["pin_px"]), end=end, hint=hint, preview=preview,
            metrics=measure(w.folder, preview, "preview"), after_tab=after_tab, released=released,
            commits=rows(w, "commit"), reply=rows(w, "assist_reply")[-1]))
    elif group == "V3":
        free, level = [120, 18, 0], [120, 15, 0]
        for tag in ("ignore", "accept"):
            end, preview = a.precise_drop(s, free, level, "model", tag)
            frames[tag] = preview["wall_ms"]
            if tag == "accept":
                check(s.keys("Tab", repeat=4), revision=4, pivot_mm=level)
                check(release(end), revision=4, pivot_mm=level)
            else:
                check(release(end), revision=2, pivot_mm=free)
                check(s.keys("Z"), revision=3, pivot_mm=[60, 15, 0])
    elif group in PROBES:
        for tag, end in PROBES[group].items():
            if tag == "oblique":
                # In this view the same-height line goes through the top-left status panel.
                w.send(win.RIGHT, 2, (720, 450))
                w.send(win.MOVE, 2, (580, 580))
                w.send(win.RIGHT + 1, 0, (580, 580))
                s.observe("orbit", .15)
            move(end)
            frame = capture(tag)
            if not frame["candidate_acceptable"]:
                check(s.keys("Tab"), revision=1, edit_mode="drag")
            cancel(end)
    elif group == "V8-V9":
        end = (5, 540)
        for tag in ("blocked", "manual"):
            move(end)
            frame = capture(tag)
            check(s.keys("Tab", repeat=4), revision=1, edit_mode="drag", draft_mm=frame["draft_mm"])
            if tag == "blocked":
                cancel(end)
                check(s.keys("Z", "Y"), revision=1)
                require(not rows(w, "commit"), "hidden Tab polluted history")
            else:
                check(release(end), revision=2, pivot_mm=frame["draft_mm"])
    elif group == "V10":
        move((980, 540))
        capture("visible")
        end = (1435, 551)
        w.send(win.MOVE, 1, end)
        a.p.key(w, a.p.TAB)  # queued directly after the motion, before waiting for a frame
        check(s.observe("immediate Tab", .05), edit_mode="drag", revision=1, suggestion_id="")
        capture("moved")
        cancel(end)
    elif group == "V11-V12":
        end = (1320, 540)
        move(end)
        original = capture("before")
        resize(s, 960)
        capture("narrow")
        check(s.keys("Tab", repeat=4), revision=1, edit_mode="drag")
        resize(s, original["width"])
        restored = capture("restored")
        check(s.keys("Tab", repeat=4), revision=2, pivot_mm=restored["suggestion_mm"])
        check(release(end), revision=2, pivot_mm=restored["suggestion_mm"])
    save(w.folder / "frames.json", frames)


def verify(folder):
    group = folder.name
    events = a.recheck_m21c.rows(folder / "events.jsonl")
    frames = {e["wall_ms"]: e for e in events if e["event"] == "present" and e["edit_mode"] == "drag"}
    commits = [e for e in events if e["event"] == "commit"]
    profile = next(e for e in events if e["event"] == "ready")
    require(profile["assist_mode"] == "model" and profile["api"] == "DX12"
            and profile["test_drag"] == (group == "V3") and events[-1]["event"] == "close", "bad session")
    samples = read(folder / "frames.json")
    observations = {}
    for tag, stamp in samples.items():
        f = frames[stamp]
        stats = measure(folder, f, tag)
        shown = f["candidate_acceptable"]
        rid = f["request_id"]
        require(any(e["event"] == "assist_reply" and e["request_id"] == rid
                    and e["status"] == "level" and e["wall_ms"] <= stamp for e in events),
                f"{tag} no actual model reply")
        require(math.dist(f["suggestion_px"], stats["projected_px"]) < 1, f"{tag} wrong projection")
        if shown:
            require(not stats["overlaps"] and min(stats["lilac_pixels"], stats["mint_pixels"]) >= 16,
                    f"{tag} invisible marker {stats}")
            require(not f["suppression_reason"] and not f["candidate_occluded"], "occluded Tab")
        else:
            require(f["suppression_reason"] and not f.get("suggestion_rect"), "unexplained suppression")
            require(stats["lilac_pixels"] < 16, "hidden marker still drawn")
        observations[tag] = dict(**stats, **occlusion(f), reason=f["suppression_reason"], request_id=rid,
                                 revision=f["revision"], draft_id=f["draft_id"], seq=f["seq"], wall_ms=stamp)
    for f in frames.values():
        require(not occlusion(f)["unsafe"], f"bad visibility at {f['wall_ms']} ms")
        if f["free_readout_rect"]:
            require(not any(overlap(f["free_readout_rect"], fixed) for fixed in f["fixed_hud_rects"]),
                    "readout behind fixed HUD")
    eligible = {tag for tag, m in observations.items() if m["tab_allowed"]}
    expected = {
        "V1": {"preview"}, "V2": {"preview"}, "V3": {"ignore", "accept"}, "V4": set(PROBES["V4"]),
        "V5": set(), "V6": {"close"}, "V7": {"top-left"}, "V8-V9": set(),
        "V10": {"visible"}, "V11-V12": {"before", "restored"},
    }
    require(eligible == expected[group], f"{group} unexpected Tab eligibility: {eligible}")
    if group in PROBES:
        require(set(samples) == set(PROBES[group]), "incomplete sample inventory")
    sources = {
        "V1": ["model"], "V2": ["model"], "V3": ["manual", "undo", "model"],
        "V8-V9": ["manual"], "V11-V12": ["model"],
    }
    require([e["source"] for e in commits] == sources.get(group, []), "wrong history")
    tabs = [e for e in events if e["event"] == "key_message" and e["message"] == win.DOWN
            and e["vk"] == 9 and not e["repeat"]]
    early_tabs = 2 if group == "V11-V12" else 0
    require(len(tabs) == early_tabs + sum(not obs["tab_allowed"] for obs in observations.values())
            + sum(e["source"] == "model" for e in commits), "missing Tab")
    releases = [e for e in events if e["event"] == "pointer_up"]
    for commit in commits:
        if commit["source"] == "model":
            require(not releases[-1]["grabbed"] and releases[-1]["wall_ms"] > commit["wall_ms"]
                    and any(e["event"] == "key_message" and e["vk"] == 9 and e["repeat"]
                            and commit["wall_ms"] < e["wall_ms"] < releases[-1]["wall_ms"] for e in events),
                    "missing Tab repeat or pointer release after acceptance")
    if group in REPRO:
        frame = frames[samples["preview"]]
        end, hint = REPRO[group]
        require(point(frame["draft_px"]) == end and observations["preview"]["avoided"], "no avoidance")
        require([e["preference"] for e in events if e["event"] == "assist_preference"]
                == ([1] if hint else []), "wrong preference")
        require(commits[0]["pivot_mm"] == frame["suggestion_mm"] and commits[0]["revision"] == 2,
                "wrong candidate")
    if group == "V7":
        require(observations["top-left"]["avoided"], "no fixed-panel avoidance")
        require(observations["oblique"]["fixed_covers_candidate"], "missed fixed panel challenge")
    if group == "V8-V9":
        require(len(tabs) == 2 and commits[0]["pivot_mm"] == frames[samples["manual"]]["draft_mm"]
                and tabs[-1]["wall_ms"] < releases[-1]["wall_ms"] < commits[0]["wall_ms"]
                and releases[-1]["grabbed"], "Tab wrote the free point")
    if group in ("V10", "V11-V12"):
        reasons = [e["reason"] for e in events if e["event"] == "assist_invalidate"]
        if group == "V10":
            invalidation = next(e for e in events if e["event"] == "assist_invalidate")
            replacement = next(e for e in events if e["event"] == "assist_request"
                               and e["request_id"] == observations["moved"]["request_id"])
            require(reasons[0] == "move" and invalidation["visible"] and
                    invalidation["wall_ms"] < tabs[0]["wall_ms"] < replacement["wall_ms"],
                    "old suggestion survived move")
        else:
            require(reasons.count("resize") == 2 and len({m["request_id"] for m in observations.values()}) == 3
                    and len({(m["draft_id"], m["seq"]) for m in observations.values()}) == 1
                    and commits[0]["request_id"] == observations["restored"]["request_id"],
                    "resize reused an earlier ticket")
            for tag, key in (("narrow", tabs[0]), ("restored", tabs[2])):
                request = next(e for e in events if e["event"] == "assist_request"
                               and e["request_id"] == observations[tag]["request_id"])
                require(key["wall_ms"] < request["wall_ms"], f"{tag} early Tab too late")
    return dict(shots=observations, frames=len(frames), tab_presses=len(tabs), commits=commits)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", type=Path)
    p.add_argument("--viewer", type=Path, default=win.APP)
    p.add_argument("--exe", type=Path, default=win.ROOT / "build/world/world_release.exe")
    p.add_argument("--kit", type=Path, help="M2.1 directory with independent inputs")
    p.add_argument("--only-repro", action="store_true")
    p.add_argument("--verify", action="store_true", help="read-only recheck of archived shots and traces")
    p.add_argument("--verify-red", action="store_true", help="confirm the pre-fix negative controls")
    args = p.parse_args()
    if args.verify_red:
        return verify_red(args.root)
    if not args.verify:
        require(args.kit is not None, "--kit required for live runs")
        win.APP, win.CASES = args.viewer.resolve(), args.kit.resolve() / "cases"
        exe = args.exe.resolve()
        args.root.mkdir(parents=True)
    results = {}
    for group in list(REPRO) if args.only_repro else GROUPS:
        if not args.verify:
            options = ["--test-drag"] if group == "V3" else []
            with a.launch(args.root, group, "start", "--hz", "60", *options) as w:
                exercise(keys.Session(w, "scan", exe), group)
            a.audit(w.folder, exe)
        results[group] = verify(args.root / group)
        print("PASS", group, {tag: m["lilac_pixels"] for tag, m in results[group]["shots"].items()})
    if args.verify:
        require(results == read(args.root / "results.json"), "different summary")
    else:
        save(args.root / "results.json", results)


if __name__ == "__main__":
    main()
