"""Win32 HWND-only WGC capture. No desktop pixel or input API is used."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager
import ctypes as ct
from ctypes.wintypes import HWND, POINT, RECT
from fractions import Fraction
import hashlib
from importlib import metadata, util
import json
import threading
import time

from PIL import Image
from recheck_m22 import decode, digest, require

USER = ct.WinDLL("user32", use_last_error=True)
DWM = ct.WinDLL("dwmapi")
USER.SetProcessDpiAwarenessContext(ct.c_void_p(-4))
USER.WindowFromPoint.restype = HWND
USER.GetForegroundWindow.restype = HWND
SOURCE = "Windows.Graphics.Capture/HWND"
MAX_GAP_MS = 500


def native_capture():
    # The Python convenience wrapper imports OpenCV even on the native path.
    # Load only the pinned distribution's WGC extension (also usable offline).
    dist = metadata.distribution("windows-capture")
    if dist.version != "2.0.1":
        raise RuntimeError("Install windows-capture==2.0.1 for the validated native WGC API")
    path = dist.locate_file("windows_capture/windows_capture.pyd")
    spec = util.spec_from_file_location("windows_capture", path)
    module = util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module.NativeWindowsCapture


def client_rect(hwnd):
    h = HWND(hwnd)
    origin, size = POINT(), RECT()
    if not USER.GetClientRect(h, ct.byref(size)) or not USER.ClientToScreen(h, ct.byref(origin)):
        raise RuntimeError("Window client no longer available")
    return origin.x, origin.y, size.right, size.bottom


def visibility(hwnd, rect):
    """Foreground and 3x3 hit test samples. Neither proves user attention."""
    x, y, w, h = rect
    occluded = bool(USER.IsIconic(HWND(hwnd))) or not USER.IsWindowVisible(HWND(hwnd))
    for i in (1, 5, 9):
        for j in (1, 5, 9):
            p = POINT(x + w * i // 10, y + h * j // 10)
            if USER.WindowFromPoint(p) != hwnd:
                occluded = True
    return USER.GetForegroundWindow() == hwnd, occluded


def _client_offset(hwnd, width, height, rect):
    x, y, w, h = rect
    if (width, height) == (w, h):
        return 0, 0
    # WGC may include the non-client border. Use only a matching frame,
    # never an inferred desktop rectangle or an unrelated surface.
    bounds, outer = RECT(), RECT()
    DWM.DwmGetWindowAttribute(HWND(hwnd), 9, ct.byref(bounds), ct.sizeof(bounds))
    USER.GetWindowRect(HWND(hwnd), ct.byref(outer))
    for b in (bounds, outer):
        if (b.right - b.left, b.bottom - b.top) == (width, height):
            if b.left <= x and b.top <= y and x + w <= b.right and y + h <= b.bottom:
                return x - b.left, y - b.top
    return None  # A stale-size frame during a resize is not a client image.


class WindowCapture:
    """Bind once to the child window. Every grab waits for a fresh client frame."""

    def __init__(self, hwnd, proc, *, cursor=False):
        self.hwnd = hwnd
        self.proc = proc
        self.cursor = cursor
        self.thread_id = self._owner()
        self.closed = threading.Event()
        self._ready = threading.Event()
        self._requested = threading.Event()
        self.stop_reason = None
        self._image = None
        self.frame_time = None
        self.surface_time = None
        self.rect = None
        self._control = None

    def _owner(self):
        pid = ct.c_ulong()
        tid = USER.GetWindowThreadProcessId(HWND(self.hwnd), ct.byref(pid))
        if not tid or pid.value != self.proc.pid or self.proc.poll() is not None:
            raise RuntimeError("HWND absent, owner changed or process exited")
        return tid

    def check_owner(self):
        if self.closed.is_set():
            raise RuntimeError(self.stop_reason or "Capture ended")
        if self._owner() != self.thread_id:
            raise RuntimeError("HWND creator thread changed")

    def _end(self, reason="window_closed"):
        if not self.closed.is_set():
            self.stop_reason = reason
        self.closed.set()
        self._ready.set()

    def _frame(self, frame, length, fw, fh, ctl, timestamp):
        try:
            self.check_owner()
            if not self._requested.is_set() or USER.IsIconic(HWND(self.hwnd)):
                return
            now = time.perf_counter_ns()
            rect = client_rect(self.hwnd)
            offset = _client_offset(self.hwnd, fw, fh, rect)
            _, _, w, h = rect
            if not offset or min(w, h) < 2:
                return
            x, y = offset
            stride = frame.bytes_per_row
            if fw * 4 > stride or fh * stride > length:
                raise RuntimeError("Bad WGC buffer stride")
            start = y * stride + x * 4
            # Detach pixels from native mapping before returning from this callback.
            buf = frame.buffer_view()[start:start + h * stride]
            image = Image.frombytes("RGB", (w, h), buf, "raw", "BGRX", stride, 1)
            self.check_owner()
            if rect != client_rect(self.hwnd):
                return
            self._image, self.frame_time, self.surface_time, self.rect = image, now, timestamp, rect
            self._requested.clear()
            self._ready.set()
        except Exception as exc:
            self._end(str(exc))
            ctl[0] = True

    def __enter__(self):
        self.check_owner()
        self._native = native_capture()(self._frame, self._end, self.cursor, None, None,
                                        None, None, None, None, self.hwnd)
        self._control = self._native.start_free_threaded()
        return self

    def grab(self, timeout=3.0):
        self.check_owner()
        self._ready.clear()
        self._requested.set()
        deadline = time.monotonic() + timeout
        while not self._ready.wait(0.05):
            self.check_owner()
            if self._control.is_finished():
                raise RuntimeError("WGC source stopped")
            if time.monotonic() >= deadline:
                raise TimeoutError(f"WGC timeout for HWND {self.hwnd} at {client_rect(self.hwnd)}")
        self.check_owner()
        return self._image

    def __exit__(self, *args):
        if self._control.is_finished():
            self._control.wait()
        else:
            self._control.stop()
        self._end("capture_stopped")


def screenshot(hwnd, proc):
    with WindowCapture(hwnd, proc) as capture:
        return capture.grab()


def surface_times(ticks, pts_ms, *, origin_ns):
    """Windows Graphics Capture SystemRelativeTime is QPC in 100 ns units."""
    require(len(ticks) == len(pts_ms) >= 2 and type(origin_ns) is int
            and all(type(x) is int for x in (*ticks, *pts_ms)), "invalid WGC clock types")
    surface = [Fraction(t * 100 - origin_ns, 1_000_000) for t in ticks]
    for i, (t, pts) in enumerate(zip(surface, pts_ms, strict=True)):
        delta = t - pts
        require(abs(delta) <= MAX_GAP_MS and abs(delta - (surface[0] - pts_ms[0])) <= MAX_GAP_MS,
                f"capture_discontinuity: WGC/PTS drift at frame {i}, {float(delta):.4f} ms")
        if i:
            gap = t - surface[i-1]
            require(0 < gap <= MAX_GAP_MS and 0 < pts - pts_ms[i-1] <= MAX_GAP_MS,
                    f"capture_discontinuity: WGC/PTS interval at frame {i}, {float(gap):.4f} ms")
    return surface


def _decoded_hash(frame):
    return hashlib.sha256(frame.to_ndarray()).hexdigest()


def verify_movie(folder):
    """Decode the automated run's actual file. Zero-based PTS are in client acquisition time."""
    import av

    path = folder / "operation.mp4"
    table = decode((folder / "frames.json").read_bytes())
    ms = decode((folder / "capture-ms.json").read_bytes())
    ticks = table["wgc_ticks"]
    require(table["source"] == SOURCE and table["mp4_sha256"] == digest(path)
            and table["session"].endswith(f"-{table['pid']}") and table["input_injection"] is True,
            f"{folder}: bad automated movie source or digest")
    require(ms == table["timestamps_ms"] and len(ms) == len(ticks) == table["frame_count"] > 1
            and ms[0] == 0 and ms[-1] == table["duration_ms"]
            and all(a < b for a, b in zip(ticks, ticks[1:])), f"{folder}: bad frame index")
    gaps = [b-a for a, b in zip(ms, ms[1:])]
    require(min(gaps) > 0 and max(gaps) == table["max_gap_ms"] <= 500,
            f"{folder}: non-monotonic or interrupted capture")
    surface_times(ticks, ms, origin_ns=table["first_frame_qpc_ns"])
    with av.open(str(path)) as movie:
        require(len(movie.streams) == len(movie.streams.video) == 1
                and movie.streams.video[0].codec_context.name == "h264"
                and movie.metadata["comment"] == f"{SOURCE} {table['session']} {table['hwnd']}",
                f"{folder}: wrong video or source")
        for i, (pts, frame, sha) in enumerate(zip(ms, movie.decode(video=0), table["decoded_sha256"], strict=True)):
            require(not frame.is_corrupt and [frame.width, frame.height] == table["size"]
                    and frame.pts * frame.time_base * 1000 == pts and _decoded_hash(frame) == sha,
                    f"{folder}: decoded frame {i} mismatch")
    return table


class _DeveloperMovie:
    """Continuous capture independent of the driver's waits for edits, builds and solves."""

    def __init__(self, window, folder, fps, stills):
        self.window = window
        self.folder = folder
        self.fps = fps
        self.stills = stills
        self.stop = threading.Event()
        self.started = threading.Event()
        self.timestamps = []

    def run(self):
        import av

        w = self.window
        ready = w.wait("ready")
        require(ready["hwnd"] == w.hwnd and ready["session"].endswith(f"-{w.proc.pid}"), "wrong process")
        path = self.folder / "operation.mp4"
        require(not path.exists(), f"recording already exists: {path}")
        ticks, chosen = [], {}
        base = Fraction(1, 1000)
        with WindowCapture(w.hwnd, w.proc) as cap, av.open(str(path), "w") as movie:
            movie.metadata["comment"] = f"{SOURCE} {ready['session']} {w.hwnd}"
            stream = movie.add_stream("h264_mf", rate=self.fps)
            stream.cctx.pix_fmt = "yuv420p"
            stream.cctx.bit_rate = 8_000_000
            stream.time_base = stream.cctx.time_base = base
            while not self.stop.is_set():
                # Preserve each driver's ownership, foreground and visibility checks.
                image = w.capture(cap) if hasattr(w, "capture") else cap.grab()
                if not self.timestamps:
                    self.origin_ns = cap.frame_time
                    origin_utc_ns = time.time_ns() - (time.perf_counter_ns() - self.origin_ns)
                    size = image.size
                    stream.cctx.width, stream.cctx.height = size
                require(image.size == size, "client resized during automated movie")
                pts = round((cap.frame_time - self.origin_ns) / 1e6)
                for label, target in self.stills.items():
                    if label not in chosen or abs(pts-target) < abs(chosen[label][0]-target):
                        chosen[label] = (pts, image)
                frame = av.VideoFrame.from_image(image)
                frame.pts, frame.time_base = pts, base
                for packet in stream.encode(frame):
                    movie.mux(packet)
                self.timestamps.append(pts)
                ticks.append(cap.surface_time)
                self.started.set()
                elapsed = (time.perf_counter_ns() - cap.frame_time) / 1e9
                self.stop.wait(max(0, 1 / self.fps - .003 - elapsed))
            for packet in stream.encode():
                movie.mux(packet)
        for label, (_, image) in chosen.items():
            image.save(self.folder / (label + ".png"))
        ms = self.timestamps
        require(len(ms) > 1, "empty movie")
        table = dict(source=SOURCE, session=ready["session"], hwnd=w.hwnd, pid=w.proc.pid,
                     thread_id=cap.thread_id, input_injection=True, human_verified=False,
                     first_frame_qpc_ns=self.origin_ns, first_frame_utc_ns=origin_utc_ns,
                     frame_count=len(ms), timestamps_ms=ms, duration_ms=ms[-1], wgc_ticks=ticks,
                     max_gap_ms=max(b-a for a, b in zip(ms, ms[1:])), size=size, fps_target=self.fps,
                     stills_ms={k: v[0] for k, v in chosen.items()}, mp4_sha256=digest(path))
        with av.open(str(path)) as decoded:
            table["decoded_sha256"] = [_decoded_hash(frame) for frame in decoded.decode(video=0)]
        for filename, data in (("capture-ms.json", ms), ("frames.json", table)):
            with (self.folder / filename).open("x", encoding="utf-8") as f:
                json.dump(data, f, indent=2)
        verify_movie(self.folder)
        print("Decoded", len(ms), "frames,", ms[-1], "ms, max gap", table["max_gap_ms"], flush=True)

    def hold(self, n=1, delay=.04):
        """Retain the caller's minimum dwell and frame count without pausing capture."""
        count = len(self.timestamps) + n
        self.wait(n * delay)
        while len(self.timestamps) < count:
            self.wait(.005)

    def wait(self, seconds):
        self.stop.wait(max(0, seconds))
        if self.job.done():
            self.job.result()
            raise RuntimeError("Capture stopped before the test ended")


@contextmanager
def developer_movie(window, *, folder=None, fps=30, stills=None):
    recording = _DeveloperMovie(window, folder or window.folder, fps, stills or {})
    with ThreadPoolExecutor(1) as pool:
        recording.job = pool.submit(recording.run)
        try:
            while not recording.started.wait(.02):
                recording.wait(0)
            yield recording
        finally:
            recording.stop.set()
            recording.job.result()
