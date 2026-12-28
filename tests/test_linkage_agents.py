"""Exercise the same stdio and one-shot tools used by an external client."""
from contextlib import contextmanager
import json
from queue import Queue
import subprocess
import sys
from threading import Thread

import pytest

from physics_reference import ROOT
from test_linkage import EXAMPLES, example, question

SERVER = ROOT / "scripts/linkage_mcp.py"
LAB = ROOT / "scripts/linkage_lab.py"
PEN = EXAMPLES / "ask-pen.json"


class Client:
    def __init__(self, proc):
        self.proc = proc
        self.lines = Queue()
        self.seq = 0
        self.reader = Thread(target=self.read, daemon=True)
        self.reader.start()

    def read(self):
        for line in self.proc.stdout:
            self.lines.put(line)
        self.lines.put(None)

    def write(self, *messages):
        for message in messages:
            wire = message if isinstance(message, bytes) else json.dumps(message).encode()
            self.proc.stdin.write(wire + b"\n")
        self.proc.stdin.flush()

    def next(self):
        line = self.lines.get(timeout=90)
        assert line, "Server closed before responding"
        data = json.loads(line)
        assert data["jsonrpc"] == "2.0"
        return data

    def request(self, method, **params):
        self.seq += 1
        self.write(dict(jsonrpc="2.0", id=self.seq, method=method, params=params))
        reply = self.next()
        assert reply["id"] == self.seq
        return reply

    def initialize(self):
        init = self.request("initialize", protocolVersion="2025-11-25", capabilities={},
                            clientInfo={"name": "local-test", "version": "1"})["result"]
        assert init["protocolVersion"] == "2025-11-25"
        assert init["capabilities"] == {"tools": {}}
        self.write({"jsonrpc": "2.0", "method": "notifications/initialized"})

    def tool(self, name, fail=False, **arguments):
        r = self.request("tools/call", name=name, arguments=arguments)["result"]
        out = r["structuredContent"]
        assert r["isError"] is fail, str(out)[:400]
        assert out == json.loads(r["content"][0]["text"])
        if fail:
            assert out["status"] == "not_checked" and out["diagnostic"]
        return out


@contextmanager
def server(*args):
    with subprocess.Popen([sys.executable, SERVER, *args], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as p:
        try:
            yield Client(p)
        finally:
            p.stdin.close()
            try:
                assert p.wait(timeout=10) == 0, p.stderr.read()
            except subprocess.TimeoutExpired:
                p.kill()
                raise


def once(*args, expected=0):
    p = subprocess.run([sys.executable, LAB, *args], capture_output=True, timeout=90)
    assert p.returncode == expected, (p.stdout[:600], p.stderr[:400])
    return json.loads(p.stdout)


def test_stdio_bounds_and_read_only_tools(tmp_path):
    with server() as rpc:
        assert rpc.request("tools/list")["error"]["code"] == -32600
        rpc.initialize()
        for bad in (b'{"a":0,"a":1}', b'{"x":NaN}', b'{"x":1e400}', b'"\\ud800"', b'"\xff"'):
            rpc.write(bad)
            assert rpc.next()["error"]["code"] == -32700
        rpc.write(b" " * 131072)
        assert rpc.next()["error"]["code"] == -32600
        tools = rpc.request("tools/list")["result"]["tools"]
        assert {x["name"] for x in tools} == {
            "genesis_inspect", "genesis_observe", "genesis_compare", "genesis_probe_pen",
            "genesis_check_interference"}
        for t in tools:
            assert t["annotations"]["readOnlyHint"] and not t["annotations"]["openWorldHint"]
            assert t["inputSchema"]["additionalProperties"] is False
            assert "selected" not in t["inputSchema"]["properties"]["source"]["enum"]
        assert "error" in rpc.request("tools/call", name="export")
        raw = rpc.tool("genesis_inspect", source="ink")
        assert raw["status"] == "input_only" and raw["sketch"] == example()
        raw = rpc.tool("genesis_inspect", source="bored")
        assert raw["status"] == "input_only" and raw["sketch"] == example("bored")
        check = rpc.tool("genesis_check_interference", source="bored")
        assert check["scope"] == "initial_world_placement" and check["status"] == "separated"
        assert check["pair_count"] == 6 and check["swept_motion"] == check["fabrication"] == "not_checked"
        plain = rpc.tool("genesis_check_interference", sketch=example("quick"))
        assert plain["status"] == "overlap" and plain["overlap_count"] == 5
        rpc.tool("genesis_check_interference", source="bored", out=str(tmp_path), fail=True)
        rpc.tool("genesis_check_interference", sketch=dict(example("bored"), format_version=1), fail=True)
        path = tmp_path / "no-exports"
        for kwargs in [
            {"source": str(PEN)}, {"source": "selected"}, {"source": "ink", "out": str(path)},
            {"sketch": example(), "source": "ink"}, {"sketch": {"format": "genesis.linkage.study"}},
        ]:
            rpc.tool("genesis_inspect", fail=True, **kwargs)
        assert not path.exists()


def test_observe_actual_frames_or_diagnose():
    s = dict(example(), steps=100)
    with server() as rpc:
        rpc.initialize()
        data = rpc.tool("genesis_observe", sketch=s, times_us=[0, 40000],
                        measurement={"tracer": {"bar": 1, "fraction": .5, "normal_mm": 0}})
        first, last = data["readings"]
        assert data["status"] == "completed" and data["sample_count"] == 101
        assert data["original_evaluation"]["target_status"] == "failed"
        assert first["pen_mm"] == pytest.approx([137.5, 12.5])
        assert last["time_us"] == 40000 and last["pen_mm"] == data["tracer"]["last"]["xy_mm"]
        split = rpc.tool("genesis_observe", sketch=s, measurement={"swing_window_us": 20000})
        assert split["status"] == "completed" and split["swing"]["finding"] == "missed"
        assert split["swing"]["rolling"]["start_count"] == 51
        assert split["swing"]["windows"][1]["from_us"] == 20000
        interval = rpc.tool("genesis_observe", sketch=s,
                            measurement={"swing_window_us": 20000, "swing_from_us": 1200})
        assert interval["swing"]["selected"]["through_us"] == 21200
        assert interval["swing"]["rolling"] == split["swing"]["rolling"]
        rpc.tool("genesis_observe", fail=True, sketch=s, measurement={"swing_from_us": 1200})
        rpc.tool("genesis_observe", fail=True, sketch=s, measurement={"swing_window_us": 401})
        for times in ([1], [40400], [-1], [True], [0]*9):
            rpc.tool("genesis_observe", fail=True, sketch=s, times_us=times)
        rpc.tool("genesis_observe", fail=True, sketch=dict(s, steps=0))
        data = rpc.tool("genesis_probe_pen", fail=True, sketch=s, pin=3, offsets_mm=[[1, 0]],
                        stroke={"travel_mm": 3000, "direction_deg": 0, "band_mm": .5})
        assert data["simulation_status"] == "completed"
        assert data["pen_test"]["status"] == "not_checked"


def test_desktop_question_also_runs_over_stdio():
    request = json.loads((EXAMPLES/"ask-swing-picked.json").read_bytes())
    assert request["arguments"]["sketch"] == dict(example("swing"), torque_nm=.036)
    with server() as rpc:
        rpc.initialize()
        report = rpc.tool(request["name"], **request["arguments"])
    assert [r["time_us"] for r in report["readings"]] == request["arguments"]["times_us"]
    assert report["swing"]["finding"] == "within_samples"
    assert report["swing"]["selected"]["finding"] == "missed"
    assert report["swing"]["selected"]["span_deg"] == pytest.approx(64.6740765)


def test_shift_report_keeps_the_load_confound():
    with server() as rpc:
        rpc.initialize()
        data = rpc.tool("genesis_compare", source="ink", **dict(example("probe"), double_duration=False))
        assert data["measured"] == data["attempted"] == 4
        move = data["windows"][0]["moves"][0]
        assert move["finding"] == "reversal"
        assert move["reference"]["delta_deg"] > 6 and move["alternate"]["delta_deg"] < -3
        assert move["reference"]["target_status"] == "failed"


def test_compact_answer_includes_what_could_refute_it():
    request = json.loads(PEN.read_bytes())
    with server() as rpc:
        rpc.initialize()
        data = rpc.tool(request["name"], **request["arguments"])
        assert data["original_evaluation"]["outcome"] == "target_not_met"
        before, fit, guarded = data["pen_test"]["options"]
        assert before["later_totals"]["outside_count"] == 1
        divergent = fit["later"][2]["shown_pass"]
        assert divergent["status"] == "disagreement"
        assert divergent["original_step"]["travel_outside_count"] == 0
        assert divergent["original_step"]["peak_in_travel"] is False
        assert guarded["later_totals"]["inside_count"] == guarded["later_totals"]["not_checked_count"] == 3
        assert guarded["marker"]["fraction"] == pytest.approx(.6502)
        assert "samples" not in data and len(json.dumps(data)) < 16000


def test_cancel_then_reuse_the_same_connection():
    with server() as rpc:
        rpc.initialize()
        rpc.write(
            {"jsonrpc": "2.0", "method": "tools/call", "id": "trial", "params": json.loads(PEN.read_bytes())},
            {"jsonrpc": "2.0", "method": "notifications/cancelled", "params": {"requestId": "trial"}},
        )
        assert rpc.request("ping")["result"] == {}
        # The sequential worker has processed the cancellation before this answer.
        assert rpc.tool("genesis_inspect", source="branch")["sketch"] == example("branch")


def test_human_evidence_is_new_only_and_selected_study_is_reverified(tmp_path):
    path = question(tmp_path, {"name": "genesis_observe", "arguments": {"sketch": dict(example(), steps=100)}})
    folder = tmp_path / "我的试验"
    data = once(path, "--out", folder)
    assert json.loads((folder / "answer.json").read_bytes()) == data
    recording = folder / "study.json"
    original = recording.read_bytes()
    assert once(path, "--out", folder, expected=1)["status"] == "not_checked"
    assert recording.read_bytes() == original
    with server("--input", recording) as rpc:
        rpc.initialize()
        review = rpc.tool("genesis_inspect", source="selected")
        previous = review["verified_source"]
        assert review["previous"]["original_evaluation"] == data["original_evaluation"]
        assert previous["status"] == "reproduced"
        assert previous["experiment_fingerprint"] == data["experiment_fingerprint"]
    bad = json.loads(original)
    bad["samples"][1]["input_deg"] += 1
    with server("--input", question(tmp_path, bad)) as rpc:
        rpc.initialize()
        rpc.tool("genesis_inspect", fail=True, source="selected")
