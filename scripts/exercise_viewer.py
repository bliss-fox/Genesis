"""Exercise the visible DX12 window via Win32 messages. Never supply a pose or a trajectory."""

import argparse
from contextlib import contextmanager
import ctypes as ct
from ctypes.wintypes import POINT, RECT
from fractions import Fraction
import json
import math
from pathlib import Path
import shutil
import subprocess
import time

import numpy as np
from PIL import Image, ImageGrab

ROOT = Path(__file__).resolve().parents[1]
APP = ROOT / "build/world_viewer/Genesis.exe"
CASES = ROOT / "apps/world_viewer/cases"
USER = ct.windll.user32
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))
SPACE = 32
DOWN, UP, MOVE, LEFT, RIGHT, WHEEL = 0x100, 0x101, 0x200, 0x201, 0x204, 0x20A


def require(condition, reason):
    if not condition:
        raise RuntimeError(reason)


class Window:
    def __init__(self, folder, proc):
        self.folder, self.proc = folder, proc
        self.log = folder / "events.jsonl"
        self.hwnd = self.wait("ready", timeout=60)["hwnd"]
        # Keep only this test window above the desktop during the capture.
        require(USER.SetWindowPos(self.hwnd, ct.c_void_p(-1), 40, 40, 0, 0, 0x11), "SetWindowPos")
        time.sleep(.3)

    def rows(self):
        if not self.log.exists():
            return []
        lines = self.log.read_bytes().split(b"\n")
        return [json.loads(line) for line in lines[:-1]]

    def wait(self, event, timeout=8, **fields):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            require(self.proc.poll() is None, f"unexpected exit {self.proc.returncode}")
            for row in reversed(self.rows()):
                if row["event"] == event and fields.items() <= row.items():
                    return row
            time.sleep(.02)
        raise TimeoutError((self.folder, event, fields))

    def send(self, msg, key=0, point=None):
        param = 1 if point is None else point[0] | (point[1] << 16)
        require(USER.PostMessageW(self.hwnd, msg, key, param), f"Win32 message {msg}")

    def capture(self, recorder=None):
        origin, rect = POINT(), RECT()
        USER.ClientToScreen(self.hwnd, ct.byref(origin))
        USER.GetClientRect(self.hwnd, ct.byref(rect))
        for x in (2, rect.right // 2, rect.right - 2):
            for y in (2, rect.bottom // 2, rect.bottom - 2):
                require(USER.WindowFromPoint(POINT(origin.x+x, origin.y+y)) == self.hwnd, "window obscured")
        # A window DC can contain a stale bitmap with flip-model DX12.
        # Capture the verified visible client rectangle from the desktop.
        bounds = (origin.x, origin.y, origin.x+rect.right, origin.y+rect.bottom)
        if recorder is None:
            return ImageGrab.grab(bbox=bounds)
        shot = recorder.grab(bounds)
        return Image.frombytes("RGB", shot.size, shot.bgra, "raw", "BGRX")

    def shot(self, name):
        self.capture().save(self.folder / (name+".png"))

    def click(self, xy):
        self.send(LEFT, 1, xy)
        self.send(LEFT+1, 0, xy)

    def complete(self, run=1, orbit=False):
        self.send(DOWN, SPACE)
        if orbit:
            self.send(RIGHT, 2, (550, 400))
            for i in range(46):
                self.send(MOVE, 2, (550 + 4*i, 400 + round(40*math.sin(i*.1))))
                time.sleep(.018)
            self.send(RIGHT+1)
        self.wait("result", result_run=run)
        time.sleep(.16)
        last = self.wait("present", run=run, done=True)
        if last["state"] == "completed":
            simulation = json.loads((self.folder / "input.json").read_bytes())["simulation"]
            require(last["time_us"] == simulation["steps"] * simulation["step_us"], "missing final pose")
        self.shot(f"held-{run}")
        self.send(UP, SPACE)
        self.wait("release", run=run)
        time.sleep(.15)
        require(self.wait("present")["run"] == 0, "no restoration")


@contextmanager
def launch(root, name, case="start", *options, invalid=False):
    target = root / name
    print("Launching", target, flush=True)
    require(not target.exists(), f"keep prior evidence, choose a fresh path: {target}")
    proc = subprocess.Popen([APP, CASES / (case+".json"), "--out", target, *options])
    window = None
    try:
        window = Window(target, proc)
        yield window
    finally:
        if window:
            window.send(0x10)
        elif proc.poll() is None:
            proc.terminate()
        code = proc.wait(timeout=15)
        require(code == int(invalid), f"unexpected exit {code}")


def project(row, mm):
    """Independent pixel inputs for known interior/exterior design points, before release."""
    direction = np.array(row["at"])
    right = np.cross(row["up"], direction)
    right /= np.linalg.norm(right)
    up = np.cross(direction, right)
    v = np.array(mm) * [.001, .001, -.001] - row["eye"]
    f = row["height"] / (2 * math.tan(row["fov"]/2))
    x, y = f * np.array([v @ right, -v @ up]) / (v @ direction)
    return round(row["width"]/2+x), round(row["height"]/2+y)


def picking(w):
    # Fixture points in the local mm frame of start.json.
    targets = [((-20,-15,0), "pin-01"), ((35,6,5), "example-01"),
               ((-55,12,5), ""), ((-117,-50,5), "")]
    for size in ("large","small"):
        if size == "small":
            require(USER.SetWindowPos(w.hwnd, None, 0, 0, 1180, 820, 6), "resize failed")
            time.sleep(.35)
        for view, key in (("front",ord("1")), ("oblique",36)):
            w.send(DOWN, key)
            w.send(UP, key)
            if size == "small":
                w.send(WHEEL, 120 << 16)
            time.sleep(.18)
            row = w.wait("present")
            for i, (point, expected) in enumerate(targets):
                xy = project(row, point)
                w.send(MOVE, 0, xy)
                time.sleep(.09)
                hovered = w.wait("present",mouse_px=list(xy))["hover"]
                require(hovered == expected, (size, view, point, hovered, expected))
                w.click(xy)
                time.sleep(.1)
                pick = w.wait("pick")
                require((pick["x"],pick["y"],pick["id"]) == (*xy,expected), pick)
                require(w.wait("present")["selected"] == expected, "selection changed")
                w.shot(f"{size}-{view}-{i}")
            print(size,view,row["width"],row["height"],row["dpi"],"pin, part, cut, background OK",flush=True)
    w.complete()


def record(w):
    import av
    from mss import MSS
    h = w.wait("present")
    part, pin, clear = [project(h, p) for p in ((35,6,5),(-20,-15,0),(-117,-50,5))]
    # Time only the inputs and screen grabs. The simulation has its own time base.
    actions = [
        (.45, w.send, (MOVE,0,part)), (.85, w.click, (part,)),
        (1.4, w.send, (MOVE,0,pin)), (1.8, w.click, (pin,)),
        (2.35, w.send, (MOVE,0,clear)), (2.56, w.click, (clear,)),
        (2.95, w.send, (DOWN,SPACE)), (4.52, w.send, (UP,SPACE)),
        (5.2, w.send, (RIGHT,2,(560,420))),
        *[(5.22+i*.025,w.send,(MOVE,2,(560-i*6,420+i*2))) for i in range(32)],
        (6.06, w.send, (RIGHT+1,)), (6.45, w.send, (DOWN,SPACE)), (7.98,w.send,(UP,SPACE)),
        (8.5, w.send, (DOWN,36)), (8.53, w.send, (UP,36)),
    ]
    frames = []
    with MSS() as recorder:
        start = time.perf_counter()
        while (elapsed := time.perf_counter() - start) < 9.1:
            while actions and actions[0][0] <= elapsed:
                _, callback, args = actions.pop(0)
                callback(*args)
            image = w.capture(recorder)
            frames.append((elapsed, image))
            time.sleep(max(0, start + elapsed + 1/30 - time.perf_counter()))
    for filename, t in [("initial",.3),("middle",3.13),("restored",4.9),("selected",2.15)]:
        min(frames, key=lambda item: abs(item[0]-t))[1].save(w.folder/(filename+".png"))
    require(len({p.read_bytes() for p in w.folder.glob("*.png")}) == 4, "frozen window capture")
    print("Captured",len(frames),"frames",flush=True)
    with av.open(str(w.folder/"operation.mp4"),"w") as out:
        stream = out.add_stream("h264_mf",rate=30)
        stream.codec_context.width, stream.codec_context.height = frames[0][1].size
        stream.codec_context.pix_fmt = "yuv420p"
        stream.codec_context.bit_rate = 8_000_000
        stream.codec_context.time_base = Fraction(1,1000)
        for elapsed, image in frames:
            frame = av.VideoFrame.from_image(image)
            frame.pts = round(1000*elapsed)
            frame.time_base = Fraction(1,1000)
            out.mux(stream.encode(frame))
        out.mux(stream.encode())
    with av.open(str(w.folder/"operation.mp4")) as movie:
        require(sum(1 for _ in movie.decode(video=0)) == len(frames), "recording truncated")
    require(sum(r["event"] == "result" and r["status"] == "completed" for r in w.rows()) == 2,
            "recording did not include two complete runs")


def suite(root):
    with launch(root,"picking") as w:
        picking(w)
    with launch(root,"closing") as w:
        w.send(DOWN,SPACE)
        time.sleep(.22)
        w.shot("before-close")
    with launch(root,"restart") as w:
        for i in range(3):
            w.send(DOWN,SPACE)
            time.sleep(.08)
            w.send(UP,SPACE)
        w.complete(4)
        require([w.wait("result",result_run=i)["status"] for i in range(1,4)] == ["cancelled"]*3,
                "rapid restart did not cancel")
    for hz in (30,60,144):
        with launch(root, f"hz{hz}", "start", "--hz", str(hz)) as w:
            for run in range(1,4):
                w.complete(run)
    with launch(root,"orbit") as w:
        w.complete(orbit=True)
    with launch(root,"slow","start","--slow-ms","90") as w:
        w.complete()
    for case in ("tee","shifted","zero-g","coarse","wrong-target","extreme-density"):
        with launch(root,case,case) as w:
            w.shot("initial")
            w.complete()
    for case in ("missing-density","wrong-pin","zero-axis","bad-solver","mismatch"):
        wrong = root/"tee/view.json"
        options = ["--verify-view",wrong] if case=="mismatch" else []
        with launch(root,case,"start" if options else case,*options,invalid=True) as w:
            if options:
                shutil.copyfile(wrong,w.folder/"rejected-view.json")
            w.send(DOWN,SPACE)
            time.sleep(.15)
            w.shot("rejected")
            require(w.wait("present")["state"] == "invalid", "invalid model displayed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--movie",action="store_true",help="Record two live swings instead of the test matrix")
    args = parser.parse_args()
    if args.movie:
        with launch(args.root,"movie") as client:
            record(client)
    else:
        suite(args.root)
