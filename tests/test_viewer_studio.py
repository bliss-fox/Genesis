"""Exercise the same native workers, scene inputs and WinHTTP paths as Genesis."""
from decimal import Decimal, localcontext
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import subprocess
import threading
import wave

VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"
CONTRACT = VIEWER / "viewer_studio_contract.exe"


def test_studio_materials_are_packaged():
    source = VIEWER.parents[1] / "apps" / "world_viewer" / "materials"
    packaged = VIEWER / "materials"
    for scene in ("engine", "rose", "train", "bird", "sketch", "wiper", "pen", "pendulum"):
        name = f"scenes/{scene}.jpg"
        data = (packaged / name).read_bytes()
        assert data == (source / name).read_bytes()
        assert data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9")
    for name in ("machine_shop_02_2k.hdr", "wood_table_worn_arm_2k.jpg",
                 "wood_table_worn_diff_2k.jpg", "wood_table_worn_nor_gl_2k.jpg", "link_click.wav", "valve.wav"):
        data = (packaged / name).read_bytes()
        assert data == (source / name).read_bytes()
        if name.endswith(".jpg"):
            assert data.startswith(b"\xff\xd8") and data.endswith(b"\xff\xd9")
        elif name.endswith(".hdr"):
            assert b"FORMAT=32-bit_rle_rgbe" in data[:1024]
        elif name.endswith(".wav"):
            with wave.open(str(packaged / name), "rb") as sound:
                assert (sound.getnchannels(), sound.getsampwidth(), sound.getframerate()) == (1, 2, 48000)
                assert 0 < sound.getnframes() < sound.getframerate()


def test_studio_enamel_examples():
    source = VIEWER.parents[1] / "apps" / "world_viewer" / "materials" / "enamel"
    for specimen in ("quill", "wreath"):
        for name in ("Folio.json", "Enamel.png"):
            path = Path(specimen) / name
            assert (VIEWER / "materials" / "enamel" / path).read_bytes() == (source / path).read_bytes()
    subprocess.run([CONTRACT, "--enamel", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=240)


def test_editable_studio_scenes():
    subprocess.run([CONTRACT, VIEWER / "examples"], cwd=VIEWER, check=True, timeout=300)


def test_single_cylinder_engine():
    subprocess.run([CONTRACT, "--engine", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=120)


def test_studio_local_voice_commands():
    subprocess.run([CONTRACT, "--voice", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=30)

def test_studio_station_transfer():
    subprocess.run([CONTRACT, "--transfer", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=150)


def test_studio_gallery_rechecks_inputs():
    subprocess.run([CONTRACT, "--album", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=150)

def test_studio_gallery_publication(tmp_path):
    subprocess.run([CONTRACT, "--album-files", tmp_path / "Gallery"], cwd=VIEWER, check=True, timeout=30)

def test_studio_notebook(tmp_path):
    destination = tmp_path / "Drafts"
    subprocess.run([CONTRACT, "--drafts", VIEWER / "examples", destination],
                   cwd=VIEWER, check=True, timeout=90)
    assert len(list(destination.glob("*.json"))) == 9


def test_studio_free_assembly():
    subprocess.run([CONTRACT, "--sketch", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=120)

def test_planetary_drawing_machine():
    subprocess.run([CONTRACT, "--rose", VIEWER / "examples"], cwd=VIEWER, check=True, timeout=180)


def _check_gear_section(record, pi):
    """Integrate the polygon and subtract the seven circular through holes in mm."""
    contour = record["outline"]
    assert len(contour) == 180 and len(record["holes"]) == 7
    area = polar = Decimal(0)
    for (x, y), (u, v) in zip(contour, contour[1:] + contour[:1]):
        cross = Decimal(x * v - u * y)
        area += cross / 2
        polar += cross * (x*x + x*u + u*u + y*y + y*v + v*v) / 12
    for hole in record["holes"]:
        x, y = hole["center_mm"]
        radius_sq = hole["radius_mm"] ** 2
        area -= pi * radius_sq
        polar -= pi * radius_sq * (radius_sq / 2 + x*x + y*y)
    # 6 mm thick sheet, 2700 kg/m³. Six equally spaced bores put the centroid on the axis.
    rotor = record["rotors"][0]
    assert abs(rotor["mass"] - area * 6 * 2700 * Decimal("1e-9")) < Decimal("1e-11")
    assert abs(rotor["inertia"] - polar * 6 * 2700 * Decimal("1e-15")) < Decimal("1e-14")


def _check_transmission(record, pi):
    """Reduce the ideal gears to one finite-torque inertia, independent of Chrono."""
    plan = record["plan"]
    motor, brake = plan["motor"], plan["brake"]
    wheels = plan["wheels"]
    # Build the signed velocity ratios along edges starting at the root.
    ratios = [Decimal(1)]
    for w in wheels[1:]:
        parent = w["parent"]
        ratios.append(-ratios[parent] * wheels[parent]["teeth"] / w["teeth"])
    ratios = [q / ratios[motor] for q in ratios]
    assert len(ratios) == len(record["rotors"])
    inertia = Decimal(0)
    for q, part in zip(ratios, record["rotors"]):
        # Local OCCT coordinates use a bounding-box origin. Odd tooth counts
        # shift that origin away from the actual bore, so use the global axis.
        x, y, _ = (Decimal(a) - Decimal(b) / 1000 for a, b in zip(part["com_m"], part["seat_mm"]))
        assert abs(x) + abs(y) < Decimal("1e-10")
        # The kernel uses a 1e-12 kg m² shaft on each grounded revolute.
        inertia += q*q * (part["inertia"] + part["mass"] * (x*x+y*y) + Decimal("1e-12"))
    damping = ratios[brake] ** 2 * plan["damping_mnms_per_rad"] / 1000
    steady = Decimal(plan["torque_mnm"]) / 1000 / damping
    tau = inertia / damping
    dt = Decimal(record["step_us"]) / 1_000_000
    assert record["step_us"] == plan["step_us"]
    assert dt <= tau / 12
    assert dt * abs(steady) * max(map(abs, ratios)) <= Decimal("0.03")
    for q in record["samples"]:
        t = Decimal(q["t_us"]) / 1_000_000
        rise = 1 - (-t / tau).exp()
        rpm = steady * rise * 30 / pi
        angle = steady * (t - tau * rise) * ratios[brake] * 180 / pi
        # O(dt) error against the continuous solution, scaled by one time step.
        speed_bound = abs(steady * 30 / pi) * dt / tau
        assert abs(q["input_rpm"] - rpm) < speed_bound
        assert abs(q["output_rpm"] - ratios[brake] * rpm) < abs(ratios[brake]) * speed_bound
        assert abs(q["out_deg"] - angle) < 2 * dt * abs(steady * ratios[brake]) * 180 / pi


def test_free_gear_assembly():
    run = subprocess.run([CONTRACT, "--train", VIEWER / "examples"], cwd=VIEWER,
                         stdout=subprocess.PIPE, timeout=240, check=True)
    with localcontext() as ctx:
        ctx.prec = 50
        pi = Decimal("3.1415926535897932384626433832795028841971693993751")
        cases = [json.loads(line[6:], parse_float=Decimal)
                 for line in run.stdout.splitlines() if line.startswith(b"TRAIN ")]
        assert len(cases) == 17
        _check_gear_section(next(c for c in cases if "outline" in c), pi)
        for case in cases:
            _check_transmission(case, pi)

def test_separate_model_profiles(tmp_path):
    subprocess.run([CONTRACT, "--profiles", tmp_path / "settings"], cwd=VIEWER, check=True, timeout=15)


def test_native_model_transport_on_loopback():
    """No credentials and no external service. Exercise success, refusal and cancellation."""
    seen = set()
    finish = threading.Event()

    class Model(BaseHTTPRequestHandler):
        def do_POST(self):
            scenario, protocol = self.path.lstrip("/").split("/", 1)
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            assert "Authorization" not in self.headers and body["model"] == "test"
            assert "secret" not in str(body) and "pins_mm" not in str(body)
            if protocol == "messages":
                assert self.headers.get("anthropic-version") == "2026-10-21"
                rules, request = body["system"], body["messages"][0]["content"]
            elif protocol == "responses":
                assert body["store"] is False and "max_output_tokens" in body
                rules, request = body["instructions"], body["input"]
            else:
                assert protocol == "chat/completions"
                assert body["messages"][0]["role"] == "system"
                rules, request = (m["content"] for m in body["messages"])
            data = json.loads(request)
            assert data["scene"] == "雨刷摇杆" and data["intent"] == "pause"
            options = json.loads(rules.splitlines()[-1])
            pause = next(i["id"] for i in options[data["scene"]] if i["label"] == "暂停")
            plan = dict(scene=data["scene"], steps=[pause], idea="", pending="", bars=[], fixed=[])
            text = json.dumps(plan, ensure_ascii=False)
            seen.add((scenario, protocol))
            if scenario == "delay":
                finish.wait(timeout=8)
            bad = scenario == "refuse"
            if protocol == "messages":
                reply = dict(role="assistant", content=[dict(type="text", text=text)],
                             stop_reason="refusal" if bad else "end_turn")
            elif protocol == "responses":
                message = dict(type="message", content=[dict(type="output_text", text=text)])
                reply = dict(status="incomplete" if bad else "completed", output=[message])
            else:
                choice = dict(finish_reason="length" if bad else "stop", message=dict(content=text))
                reply = dict(choices=[choice])
            output = json.dumps(reply, ensure_ascii=False).encode()
            try:
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(output)))
                self.end_headers()
                self.wfile.write(output)
            except ConnectionError:
                if scenario != "delay":
                    raise

    with ThreadingHTTPServer(("127.0.0.1", 0), Model) as server:
        thread = threading.Thread(target=server.serve_forever, daemon=True)
        thread.start()
        try:
            url = f"http://127.0.0.1:{server.server_port}"
            subprocess.run([CONTRACT, "--loopback", url], cwd=VIEWER, check=True, timeout=30)
            assert seen == {(s, p) for s in ("v1", "delay", "refuse")
                            for p in ("messages", "responses", "chat/completions")}
        finally:
            finish.set()
            server.shutdown()
            thread.join()
