"""Win32 HWND-only WGC capture. No desktop pixel or input API is used."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, ExitStack
import ctypes as ct
from ctypes.wintypes import HWND, POINT, RECT
from fractions import Fraction
import hashlib
from importlib import metadata, util
import json
import os
from pathlib import Path
import subprocess
import sys
import threading
import time
from uuid import uuid4

from PIL import Image
from recheck_m22 import decode, digest, require

USER = ct.WinDLL("user32", use_last_error=True)
DWM = ct.WinDLL("dwmapi")
KERNEL = ct.WinDLL("kernel32", use_last_error=True)
KERNEL.OpenProcess.restype = ct.c_void_p
OLE = ct.WinDLL("ole32")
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


def _birth(proc):
    created, exited, kernel, user = (ct.c_uint64() for _ in range(4))
    if not KERNEL.GetProcessTimes(ct.c_void_p(int(proc._handle)), ct.byref(created), ct.byref(exited),
                                  ct.byref(kernel), ct.byref(user)):
        raise ct.WinError(ct.get_last_error())
    return created.value


def _module_path(handle, module):
    path = ct.create_unicode_buffer(32768)
    if not KERNEL.K32GetModuleFileNameExW(handle, ct.c_void_p(module), path, len(path)):
        raise ct.WinError(ct.get_last_error())
    return path.value


def _modules(proc):
    """Resolve trusted image paths once. Recheck the live mappings on every callback."""
    handle = ct.c_void_p(int(proc._handle))
    modules, n = (ct.c_void_p * 1024)(), ct.c_ulong()
    require(KERNEL.K32EnumProcessModules(handle, modules, ct.sizeof(modules), ct.byref(n))
            and 0 < n.value <= ct.sizeof(modules), "WGC cannot enumerate target modules")
    exe = Path(proc.args[0]).resolve()
    expected = {exe, exe.with_name("world.dll")}
    require(exe.name.lower() == "genesis.exe" and Path(_module_path(handle, None)).resolve() == exe,
            "WGC target executable mismatch")
    paths = {}
    for module in modules[:n.value // ct.sizeof(ct.c_void_p)]:
        raw = _module_path(handle, module)
        if Path(raw).name.lower() in ("genesis.exe", "world.dll"):
            require(Path(raw).resolve() in expected, "WGC target module mismatch")
            paths[module] = raw
    require(len(paths) == 2 and {Path(v).resolve() for v in paths.values()} == expected,
            "WGC target DLL missing or duplicate")
    return paths


def _apartment():
    kind, qualifier = ct.c_int(), ct.c_int()
    hr = OLE.CoGetApartmentType(ct.byref(kind), ct.byref(qualifier))
    return dict(hr=hr, apartment=kind.value, qualifier=qualifier.value)


class _Target:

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
        self._paths = {}
        self._log = None

    def _trace(self, event, **details):
        if self._log is not None:
            print(json.dumps(dict(event=event, at_ns=time.time_ns(), qpc_ns=time.perf_counter_ns(),
                                  pid=os.getpid(), tid=threading.get_native_id(), **details)),
                  file=self._log, flush=True)

    def _owner(self):
        pid = ct.c_ulong()
        tid = USER.GetWindowThreadProcessId(HWND(self.hwnd), ct.byref(pid))
        if not tid:
            raise _WindowClosed("HWND absent")
        if pid.value != self.proc.pid or self.proc.poll() is not None:
            raise RuntimeError("HWND owner changed or process exited")
        return tid

    def check_owner(self):
        if self.closed.is_set():
            raise RuntimeError(self.stop_reason or "Capture ended")
        if self._owner() != self.thread_id:
            raise RuntimeError("HWND creator thread changed")
        if self._paths:
            handle = ct.c_void_p(int(self.proc._handle))
            for module, path in self._paths.items():
                if _module_path(handle, module) != path:
                    raise RuntimeError("WGC live module changed")

    def _end(self, reason="window_closed"):
        if not self.closed.is_set():
            self.stop_reason = reason
            self._trace("closed", reason=reason)
        self.closed.set()
        self._ready.set()

    def bind_modules(self):
        self._paths = _modules(self.proc)
        self.check_owner()


class _NativeCapture(_Target):
    def _frame(self, frame, length, fw, fh, ctl, timestamp):
        if self._stopping or self.closed.is_set():
            self._late += 1
            return
        try:
            self._callbacks += 1
            if self._callbacks == 1:
                self._trace("callback_begin", com=_apartment())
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
            if self._stopping or rect != client_rect(self.hwnd):
                return
            self._trace("frame", at_qpc_ns=now, surface_ticks=timestamp, rect=rect)
            self._image, self.frame_time, self.surface_time, self.rect = image, now, timestamp, rect
            self._requested.clear()
            self._ready.set()
        except Exception as exc:
            if isinstance(exc, _WindowClosed) or (isinstance(exc, OSError) and not USER.IsWindow(HWND(self.hwnd))):
                self._end()
            else:
                self._end(str(exc))
            ctl[0] = True

    def __enter__(self):
        self._stopping = False
        self._callbacks = self._late = 0
        self.bind_modules()
        init = OLE.CoInitializeEx(None, 0)  # COINIT_MULTITHREADED
        self._trace("com_initialize", init=init, com=_apartment(), hwnd=self.hwnd, owner=self.proc.pid,
                    owner_thread=self.thread_id, loaded=self._paths, created=_birth(self.proc))
        require(init in (0, 1), f"COM MTA initialization failed: {init}")
        try:
            self._native = native_capture()(self._frame, self._end, self.cursor, None, None,
                                            None, None, None, None, self.hwnd)
            self.check_owner()
            self._trace("start_free_threaded")
            self._control = self._native.start_free_threaded()
            self._trace("started")
        except BaseException:
            self._native = None
            OLE.CoUninitialize()
            self._trace("start_failed", com=_apartment())
            raise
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
        self._stopping = True
        self._requested.clear()
        self._trace("stop_requested")
        try:
            if self._control.is_finished():
                self._control.wait()
            else:
                self._control.stop()
            self._end("capture_stopped")
            self._trace("stopped", callbacks=self._callbacks, late=self._late, reason=self.stop_reason)
            if self.stop_reason not in ("capture_stopped", "window_closed"):
                raise RuntimeError(self.stop_reason)
        finally:
            self._control = self._native = None
            OLE.CoUninitialize()
            self._trace("com_uninitialize", com=_apartment())


def _worker_runtime():
    """Bind the worker to exactly the interpreter and media files selected by the caller."""
    dist = metadata.distribution("windows-capture")
    require(dist.version == "2.0.1", "WGC requires windows-capture==2.0.1")
    native = Path(dist.locate_file("windows_capture/windows_capture.pyd")).resolve()
    image = Path(Image.__file__).resolve()
    return dict(base=str(Path(sys._base_executable).resolve()), python=sys.version,
                prefix=str(Path(sys.prefix).resolve()), script=digest(Path(__file__)),
                pillow=metadata.version("Pillow"), image=str(image), image_sha256=digest(image),
                wgc=dist.version, native=str(native), native_sha256=digest(native))


def _verify_worker(pid, runtime, reported):
    require(type(reported["pid"]) is int and reported["pid"] == pid, "WGC helper PID mismatch")
    require(reported["runtime"] == runtime, "WGC helper runtime mismatch")


class _Worker:
    """A private, bounded request/reply pipe. Native crashes must fail the caller."""

    def __init__(self, cmd, path):
        # Windows venv python.exe may only wait on a second Python process.
        # Own the actual interpreter handle, including on startup/timeout failure.
        require(cmd[0] == sys.executable, "unexpected WGC interpreter")
        self.cmd = [sys._base_executable, "-P", *cmd[1:]]
        self.path = path

    def __enter__(self):
        self.start = time.time_ns()
        env = os.environ.copy()
        env["__PYVENV_LAUNCHER__"] = sys.executable
        env["PYTHONNOUSERSITE"] = "1"
        paths = [Path(__file__).resolve().parent, *(Path(p).absolute() for p in sys.path if p)]
        env["PYTHONPATH"] = os.pathsep.join(map(str, dict.fromkeys(paths)))
        with self.path.with_suffix(".stderr").open("xb") as err:
            self.proc = subprocess.Popen(self.cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err,
                                         creationflags=subprocess.CREATE_NO_WINDOW, env=env)
        self.identity = None
        self.pool = ThreadPoolExecutor(1)
        return self

    def send(self, command):
        self.proc.stdin.write(json.dumps(command).encode() + b"\n")
        self.proc.stdin.flush()

    def _read(self, expected):
        line = self.proc.stdout.readline(65536)
        if not line.endswith(b"\n"):
            raise RuntimeError("WGC helper exited without result")
        row = decode(line)
        if row["event"] == "window_closed":
            raise _WindowClosed("window_closed")
        if row["event"] != expected:
            raise RuntimeError(f"Unexpected WGC reply: {row}")
        if expected == "frame":
            count = row["bytes"]
            if type(count) is not int or count <= 0:
                raise RuntimeError("Missing WGC pixels")
            pixels = self.proc.stdout.read(count)
            if len(pixels) != count:
                raise RuntimeError("Truncated WGC frame")
            x, y, w, h = row["rect"]
            require(w * h * 3 == count, "WGC size mismatch")
            row["image"] = Image.frombytes("RGB", (w, h), pixels)
        return row

    def receive(self, expected, timeout):
        try:
            return self.pool.submit(self._read, expected).result(timeout)
        except TimeoutError as exc:
            self.proc.kill()
            raise TimeoutError(f"WGC helper timed out waiting for {expected}") from exc

    def __exit__(self, exc_type, exc, tb):
        p = self.proc
        timed_out = isinstance(exc, TimeoutError)
        try:
            try:
                p.stdin.close()
            except BrokenPipeError:
                pass
            try:
                p.wait(timeout=5)
            except subprocess.TimeoutExpired:
                timed_out = True
                p.kill()
                p.wait()
        finally:
            self.pool.shutdown()
            p.stdout.close()
            with self.path.with_suffix(".exit.json").open("x", encoding="utf-8") as out:
                code = p.returncode
                json.dump(dict(pid=p.pid, start_ns=self.start, end_ns=time.time_ns(), cwd=os.getcwd(),
                               identity=self.identity, launcher=sys.executable,
                               command=self.cmd, exit=code, signed_exit=ct.c_int32(code).value, timed_out=timed_out,
                               exception=repr(exc) if exc else None), out)
        if p.returncode or timed_out:
            raise RuntimeError(f"WGC helper exit {p.returncode}, see {self.path}.stderr") from exc


class _WindowClosed(RuntimeError):
    pass


class _ChildTarget:
    def __init__(self, args):
        self.pid, self.args = args["pid"], [args["exe"]]
        # SYNCHRONIZE, PROCESS_QUERY_INFORMATION, PROCESS_VM_READ
        self._handle = KERNEL.OpenProcess(0x100000 | 0x0400 | 0x0010, False, self.pid)
        if not self._handle:
            raise ct.WinError(ct.get_last_error())

    def poll(self):
        return None if KERNEL.WaitForSingleObject(ct.c_void_p(self._handle), 0) == 258 else 1


def _reply(event, **fields):
    sys.stdout.buffer.write(json.dumps(dict(event=event, **fields)).encode() + b"\n")
    sys.stdout.buffer.flush()


def _serve():
    request = decode(sys.stdin.buffer.readline())
    target = _ChildTarget(request)
    try:
        with Path(request["log"]).open("x", encoding="utf-8") as log:
            cap = _NativeCapture(request["hwnd"], target, cursor=request["cursor"])
            require(_birth(target) == request["created"] and cap.thread_id == request["thread"],
                    "WGC target was replaced")
            identity = dict(pid=os.getpid(), runtime=_worker_runtime())
            _verify_worker(request["worker_pid"], request["runtime"], identity)
            cap._log = log
            with cap:
                _reply("ready", thread=cap.thread_id, **identity)
                for line in sys.stdin.buffer:
                    try:
                        image = cap.grab(decode(line)["grab"])
                    except RuntimeError:
                        if cap.stop_reason == "window_closed" or not USER.IsWindow(HWND(cap.hwnd)):
                            _reply("window_closed")
                            break
                        raise
                    pixels = image.tobytes()
                    _reply("frame", rect=cap.rect, frame_time=cap.frame_time,
                           surface_time=cap.surface_time, bytes=len(pixels))
                    sys.stdout.buffer.write(pixels)
                    sys.stdout.buffer.flush()
            _reply("stopped", reason=cap.stop_reason)
    finally:
        KERNEL.CloseHandle(ct.c_void_p(target._handle))


class WindowCapture(_Target):
    """One WGC process per session. The parent remains responsible for every assertion."""

    def __enter__(self):
        self.check_owner()
        args = list(map(str, self.proc.args))
        out = Path(args[args.index("--out")+1]).resolve()
        path = out / ("wgc-" + uuid4().hex)
        self.trace_path = path.with_suffix(".jsonl")
        with ExitStack() as stack:
            if os.environ.get("GENESIS_WGC_IN_PROCESS") == "1":
                direct = _NativeCapture(self.hwnd, self.proc, cursor=self.cursor)
                direct._log = stack.enter_context(self.trace_path.open("x", encoding="utf-8"))
                self.direct = stack.enter_context(direct)
            else:
                self.direct = None
                cmd = [sys.executable, "-B", "-X", "faulthandler", str(Path(__file__).resolve()), "--wgc-worker"]
                self.worker = stack.enter_context(_Worker(cmd, path))
                runtime = _worker_runtime()
                self.worker.send(dict(hwnd=self.hwnd, pid=self.proc.pid, thread=self.thread_id,
                                      worker_pid=self.worker.proc.pid, runtime=runtime,
                                      created=_birth(self.proc), exe=str(Path(args[0]).resolve()),
                                      cursor=self.cursor, log=str(self.trace_path)))
                row = self.worker.receive("ready", timeout=10)
                self.worker.identity = row
                _verify_worker(self.worker.proc.pid, runtime, row)
                require(row["thread"] == self.thread_id, "wrong capture thread")
            self.check_owner()
            self.stack = stack.pop_all()
        return self

    def grab(self, timeout=3.0):
        self.check_owner()
        if self.direct:
            image = self.direct.grab(timeout)
            cap = self.direct
            self.rect, self.frame_time, self.surface_time = cap.rect, cap.frame_time, cap.surface_time
        else:
            self.worker.send({"grab": timeout})
            try:
                row = self.worker.receive("frame", timeout=timeout + 1)
            except _WindowClosed:
                self._end()
                raise
            image = row["image"]
            self.rect, self.frame_time, self.surface_time = tuple(row["rect"]), row["frame_time"], row["surface_time"]
        self.check_owner()
        return image

    def __exit__(self, exc_type, exc, tb):
        if exc_type is not None:
            return self.stack.__exit__(exc_type, exc, tb)
        with self.stack:
            if self.direct is None:
                self.worker.proc.stdin.close()
                row = self.worker.receive("stopped", timeout=5)
                require(row["reason"] in ("window_closed", "capture_stopped"), "WGC worker aborted")
        self._end("capture_stopped")


if __name__ == "__main__" and sys.argv[1:] == ["--wgc-worker"]:
    _serve()
    sys.exit()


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
