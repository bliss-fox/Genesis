"""Drive M2.1b through the visible Win32 client. No design or pose injection."""

import argparse
import hashlib
import itertools
import json
import math
import platform
import time
import winreg
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
from fractions import Fraction
from pathlib import Path
from threading import Event

import exercise_viewer as win
from exercise_viewer import DOWN, LEFT, MOVE, RIGHT, SPACE, UP, require

ENTER, ESC, TAB, HOME, CHAR = 13, 27, 9, 36, 0x102


def save(path, data):
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def point(xy):
    return tuple(map(round, xy))


def center(row, overlay):
    x, y, width, height = row["overlays"][overlay]
    return point((x + width / 2, y + height / 2))


def key(w, value):
    code = ord(value) if isinstance(value, str) else value
    w.send(DOWN, code)
    w.send(UP, code)


def text(w, value):
    for ch in value:
        w.send(CHAR, ord(ch))


def frame(w, **fields):
    # Only accept a fresh presentation, never an old frame matching the query.
    time.sleep(0.10)
    row = w.wait("present")
    for field, value in fields.items():
        require(row[field] == value, (w.folder, field, row[field], value, row.get("edit_error")))
    return row


def drag(w, start, delta, count=12, delay=0.021):
    w.send(LEFT, 1, start)
    for i in range(1, count + 1):
        xy = tuple(round(a + d * i / count) for a, d in zip(start, delta))
        w.send(MOVE, 1, xy)
        time.sleep(delay)
    frame(w, edit_mode="drag")
    return xy


def absolute(w, x, y):
    key(w, "E")
    panel = frame(w, edit_mode="numeric", field=0)
    require(not panel["edit_error"], ("shortcut became field text", panel["buffer"]))
    text(w, x)
    key(w, TAB)
    text(w, y)
    return frame(w, edit_mode="numeric", field=1, buffer=[x, y], edit_error="")


def swing(w, run):
    w.send(DOWN, SPACE)
    w.wait("present", run=run)
    time.sleep(0.14)
    w.shot(f"motion-{run}")
    w.wait("result", result_run=run)
    frame(w, state="completed", run=run, time_us=1_000_000)
    w.shot(f"held-{run}")
    w.send(UP, SPACE)
    w.wait("release", run=run)
    frame(w, run=0, time_us=0)
    w.shot(f"restored-{run}")


def orbit(w, dx):
    w.send(RIGHT, 2, (340, 410))
    for i in range(1, 31):
        w.send(MOVE, 2, (340 + round(dx * i / 30), 410))
        time.sleep(0.018)
    w.send(RIGHT + 1)


def history(w):
    w.shot("initial")
    time.sleep(0.4)
    swing(w, 1)
    start = point(w.wait("present")["pin_px"])
    w.send(MOVE, 0, start)
    time.sleep(0.35)
    end = drag(w, start, (190, -22), 43, 0.026)
    w.shot("free-preview")
    time.sleep(0.35)
    absolute(w, "120", "15")
    w.shot("exact-preview")
    time.sleep(0.5)
    key(w, ENTER)
    key(w, ENTER)
    w.send(LEFT + 1, 0, end)
    for run, action in ((2, None), (3, "Z"), (4, "Y")):
        if action:
            key(w, action)
        row = frame(w, revision=run, edit_mode="idle", state="design")
        require(row["pivot_mm"] == [120 if run != 3 else 60, 15, 0], "wrong pivot")
        w.shot(f"design-{run}")
        time.sleep(0.45)
        swing(w, run)
    orbit(w, 617)
    require(frame(w)["at"][2] < 0, "camera never reached opposite side")
    swing(w, 5)


def precision(w, extra):
    before = frame(w)
    grip = point(before["axis_px"][1])
    drop = drag(w, grip, (139, -43))
    w.shot("free-preview")
    w.send(LEFT + 1, 0, drop)
    frame(w, revision=2, edit_mode="idle")
    save(w.folder / "targets.json", {"grip": grip, "drop": drop, "extra": extra})
    swing(w, 1)
    for run, xy in enumerate([("111.375", "15"), extra], 2):
        absolute(w, *xy)
        w.shot(f"entry-{run}")
        key(w, ENTER)
        frame(w, revision=run + 1, pivot_mm=[*map(float, xy), 0])
        swing(w, run)


def gestures(w):
    revision = 1
    for index, cancel in enumerate(["escape", "focus", "capture", "cancelmode"]):
        if index == 2:
            require(win.USER.SetWindowPos(w.hwnd, None, 0, 0, 1180, 820, 6), "resize")
            time.sleep(0.35)
        oblique = index % 2
        key(w, HOME if oblique else "1")
        row = frame(w, revision=revision)
        px, py = point(row["pin_px"])
        grip = point(row["axis_px"][1]) if oblique else (px + 7, py - 4)
        w.click(grip)
        selected = frame(w, revision=revision, selected="pin-01", pin_px=row["pin_px"])
        w.shot(f"label-{index}")
        w.click(center(selected, "label"))
        frame(w, selected="pin-01", edit_mode="numeric")
        key(w, "1")
        key(w, SPACE)
        frame(w, edit_mode="numeric", eye=row["eye"], at=row["at"], run=0)
        key(w, ESC)
        frame(w, edit_mode="idle", revision=revision)
        end = drag(w, grip, (65, 17))
        if cancel == "escape":
            key(w, ESC)
        else:
            w.send({"focus": 8, "capture": 0x215, "cancelmode": 0x1F}[cancel])
        w.send(LEFT + 1, 0, end)
        frame(w, edit_mode="idle", revision=revision, pin_px=row["pin_px"])
        w.shot(f"cancel-{cancel}")
        for shift in ((77, 19), (34, -12)):
            end = drag(w, grip, shift)
            w.send(LEFT + 1, 0, end)
            revision += 1
            edited = frame(w, revision=revision, edit_mode="idle", eye=row["eye"], at=row["at"])
            grip = point(edited["pin_px"])
            require(math.dist(grip, (px, py)) > 25, "pivot recentered after release")
        w.shot(f"regrab-{index}")
        key(w, "Z")
        key(w, "Z")
        revision += 2
        frame(w, revision=revision, eye=row["eye"], pin_px=row["pin_px"])
    key(w, "1")
    orbit(w, 314)  # Almost edge-on to the drag plane.
    edge = frame(w)
    px, py = point(edge["pin_px"])
    w.send(LEFT, 1, (px, py))
    w.send(MOVE, 1, (px + 30, py + 12))
    require(frame(w, revision=revision)["edit_error"], "missing edge-on diagnostic")
    w.shot("edge-on")
    w.send(LEFT + 1, 0, (px + 30, py + 12))
    frame(w, revision=revision)


def delayed(w):
    for run in (1, 2):
        pin = point(w.wait("present")["pin_px"])
        w.send(DOWN, SPACE)
        w.wait("present", run=run)
        w.send(LEFT, 1, pin)
        attempt = pin[0] + 80, pin[1] - 17
        w.send(MOVE, 1, attempt)
        w.send(LEFT + 1, 0, attempt)
        key(w, "E")
        key(w, "Z")
        frame(w, revision=run, run=run, edit_mode="idle")
        w.wait("present", run=run, done=True)
        w.send(UP, SPACE)
        w.wait("release", run=run)
        end = drag(w, pin, (124, -20))
        w.send(LEFT + 1, 0, end)
        if run == 2:
            frame(w, revision=3, state="design", evaluation="", trajectory="")
            key(w, "Z")
        revision = run * 2
        frame(w, revision=revision, state="design", evaluation="", trajectory="")
        require(not w.wait("result", result_run=run)["applied"], "late result applied")
        frame(w, revision=revision, state="design", evaluation="", trajectory="", run=0)
        w.shot(f"discarded-{run}")
    w.click(point(w.wait("present")["pin_px"]))
    key(w, "E")
    for i, bad in enumerate(["-", "1e309"]):
        panel = frame(w, edit_mode="numeric", revision=4)
        w.click(center(panel, "field_x"))
        text(w, bad)
        key(w, ENTER)
        require(frame(w, edit_mode="numeric", revision=4)["edit_error"], "invalid input accepted")
        w.shot(f"rejected-{i}")
    w.click(center(panel, "field_x"))
    text(w, "91.125")
    key(w, TAB)
    text(w, "12")
    w.click(center(panel, "apply"))
    frame(w, edit_mode="idle", revision=5, pivot_mm=[91.125, 12, 0])
    w.shot("corrected")


def performance(w):
    paths = []
    for index in range(3):
        x, y = point(w.wait("present")["pin_px"])
        path = [
            (x + (1 if index != 1 else -1) * i, y + round(31 * math.sin(i * math.pi / 80)))
            for i in range(1, 161)
        ]
        paths.append(path)
        w.send(LEFT, 1, (x, y))
        start = time.perf_counter()
        for i, xy in enumerate(path, 1):
            time.sleep(max(0, start + i / 60 - time.perf_counter()))
            w.send(MOVE, 1, xy)
        frame(w, edit_mode="drag")
        w.shot(f"drag-{index + 1}")
        w.send(LEFT + 1, 0, path[-1])
        frame(w, edit_mode="idle", revision=index + 2)
    save(w.folder / "sent.json", paths)


def record(w, stop):
    import av
    from mss import MSS

    timestamps = []
    filename = w.folder / "operation.mp4"
    with MSS() as recorder, av.open(str(filename), "w") as movie:
        start = time.perf_counter()
        while not stop.is_set():
            t = time.perf_counter()
            pixels = w.capture(recorder)
            if not timestamps:
                stream = movie.add_stream("h264_mf", rate=30)
                stream.codec_context.width, stream.codec_context.height = pixels.size
                stream.codec_context.pix_fmt = "yuv420p"
                stream.codec_context.bit_rate = 8_000_000
                stream.codec_context.time_base = Fraction(1, 1000)
            image = av.VideoFrame.from_image(pixels)
            image.pts = round(1000 * (t - start))
            image.time_base = Fraction(1, 1000)
            timestamps.append(image.pts)
            movie.mux(stream.encode(image))
            time.sleep(max(0, t + 1 / 30 - time.perf_counter()))
        require(len(timestamps) > 1, "empty movie")
        movie.mux(stream.encode())
    with av.open(str(filename)) as movie:
        pts = [frame.pts for frame in movie.decode(video=0)]
    require(
        len(pts) == len(timestamps) and all(a < b for a, b in itertools.pairwise(pts)), "bad video timeline"
    )
    save(w.folder / "capture-ms.json", timestamps)
    print("Decoded", len(pts), "frames,", timestamps[-1], "ms")


@contextmanager
def recording(w):
    stop = Event()
    with ThreadPoolExecutor(max_workers=1) as pool:
        job = pool.submit(record, w, stop)
        try:
            time.sleep(0.55)
            yield
        finally:
            stop.set()
            job.result()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--viewer", type=Path, default=win.APP)
    parser.add_argument("--extra-x", default="98.625")
    parser.add_argument("--extra-y", default="18.125")
    parser.add_argument("--movie", action="store_true")
    parser.add_argument("--only", choices=["history", "precision", "gestures", "delayed", "performance"])
    args = parser.parse_args()
    win.APP = args.viewer.resolve()
    cases = {
        "history": history,
        "precision": lambda w: precision(w, (args.extra_x, args.extra_y)),
        "gestures": gestures,
        "delayed": delayed,
        "performance": performance,
    }
    with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DESCRIPTION\System\CentralProcessor\0") as cpu:
        info = {"cpu": winreg.QueryValueEx(cpu, "ProcessorNameString")[0], "os": platform.platform()}
    for f in (win.APP, win.APP.with_name("world.dll")):
        info[f.name] = hashlib.sha256(f.read_bytes()).hexdigest()
    for name in ["movie"] if args.movie else [args.only] if args.only else cases:
        options = ["--delay-result-ms", "1500"] if name == "delayed" else []
        with win.launch(args.root, name, "start", "--hz", "60", *options) as w:
            save(w.folder / "machine.json", info)
            if name == "movie":
                with recording(w):
                    history(w)
            else:
                cases[name](w)


if __name__ == "__main__":
    main()
