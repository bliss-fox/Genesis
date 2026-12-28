"""Optional local MCP stdio adapter. No registration, network listener or write tools."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import sys
from threading import Event, Lock

from linkage_lab import Cancelled, EXAMPLE_NAMES, Lab, TOOLS, decode, encode

PROTOCOL = "2025-11-25"
MAX_REQUEST = 128 * 1024
NUMBER = {"type": "number"}
INDEX = {"type": "integer", "minimum": 0}
PAIR = {"type": "array", "minItems": 2, "maxItems": 2, "items": NUMBER}


def obj(properties, required=()):
    return {"type": "object", "properties": properties, "required": list(required), "additionalProperties": False}


SEARCH = obj({
    "travel_mm": {"type": "number", "minimum": .01, "maximum": 50000},
    "band_mm": {"type": "number", "minimum": .000001, "maximum": 10000, "description": "Full width."},
    "direction_deg": {"type": "number", "minimum": -360, "maximum": 360},
    "split_us": INDEX, "bar": INDEX,
}, ("travel_mm", "band_mm", "direction_deg"))
MARKER = obj({"bar": INDEX, "fraction": {**NUMBER, "minimum": -10, "maximum": 10},
              "normal_mm": {**NUMBER, "minimum": -10000, "maximum": 10000}}, ("bar", "fraction", "normal_mm"))
ROUTE_FIELDS = {
    "format": {"const": "genesis.linkage.route"}, "format_version": {"const": 1},
    "center_mm": PAIR, "direction_deg": NUMBER, "travel_mm": NUMBER, "band_mm": NUMBER,
    "through_us": INDEX, "end_us": INDEX, "torque_nm": NUMBER,
    "damping_nm_s_per_rad": NUMBER, "gravity_y_m_s2": NUMBER,
}
ROUTE = obj(ROUTE_FIELDS, ROUTE_FIELDS)
STROKE = {"type": "object", "description": "Search a corridor, or try an existing route on a new bar or given pen.",
          "oneOf": [SEARCH, obj({"route": ROUTE, "bar": INDEX}, ("route", "bar")),
                    obj({"route": ROUTE, "marker": MARKER}, ("route", "marker"))]}
PARAMS = {
    "edits": {"type": "array", "maxItems": 26,
              "description": "Distinct existing pins. Absolute coordinates in mm. An empty list keeps the drawing.",
              "items": obj({"pin": INDEX, "xy_mm": PAIR}, ("pin", "xy_mm"))},
    "pen": {"type": "string", "enum": ["keep", "refit"]},
    "window": obj({"encounters": {"type": "integer", "minimum": 1, "maximum": 16},
                   "finish_by_us": INDEX, "min_duration_us": INDEX, "pin": INDEX,
                   "offsets_mm": {"type": "array", "items": PAIR, "maxItems": 8,
                                  "description": "Additional displacements. Zero is always included."}},
                  ("encounters", "finish_by_us", "min_duration_us", "pin", "offsets_mm")),
    "measurement": obj({"band_deg": PAIR, "from_us": INDEX, "tracer": MARKER, "stroke": STROKE,
                        "swing_from_us": {**INDEX,
                            "description": "Optional exact sample start of a full swing_window_us interval, independent of from_us."},
                        "swing_window_us": {"type": "integer", "minimum": 1,
                            "description": "Output span per time window, in whole samples. Up to 64 windows including any incomplete tail."}}),
    "times_us": {"type": "array", "items": INDEX, "maxItems": 8,
                 "description": "Return these exact samples only. No interpolation."},
    "pin": {**INDEX, "description": "Zero-based index in pins_mm."},
    "offsets_mm": {"type": "array", "items": PAIR, "minItems": 1, "maxItems": 8},
    "test_damping_nm_s_per_rad": {"type": "number", "minimum": 0, "maximum": 1000},
    "minimum_change_deg": {"type": "number", "exclusiveMinimum": 0},
    "double_duration": {"type": "boolean"},
    "stroke": STROKE, "fraction_step": {"type": "number", "minimum": 1e-8, "maximum": .5},
    "each_side": {"type": "integer", "minimum": 1, "maximum": 100},
}
REQUIRED = {"genesis_compare": ("pin", "offsets_mm", "test_damping_nm_s_per_rad"),
            "genesis_probe_pen": ("pin", "offsets_mm", "stroke")}


def catalog(selected, recorded=False):
    sources = list(EXAMPLE_NAMES)+(["selected"] if selected else [])
    items = []
    for name, (description, keys) in TOOLS.items():
        if name == "genesis_try_layout":
            if not recorded:
                continue
            schema = obj({"source": {"type": "string", "enum": ["selected"]},
                          **{key: PARAMS[key] for key in keys}}, ("source", *keys))
        else:
            schema = obj({
                "source": {"type": "string", "enum": sources},
                "sketch": {"type": "object", "description": "Inline genesis.linkage v1 or v2. Inspect ink for a flat drawing or bored for layers and through-holes."},
                **{key: PARAMS[key] for key in keys if key != "window" or recorded},
            }, REQUIRED.get(name, ()))
            schema["oneOf"] = [{"required": ["source"]}, {"required": ["sketch"]}]
        items.append({"name": name, "description": description, "inputSchema": schema,
                      "annotations": {"readOnlyHint": True, "destructiveHint": False,
                                      "openWorldHint": False, "idempotentHint": True}})
    return items


class Session:
    def __init__(self, lab, worker):
        self.lab = lab
        self.worker = worker
        self.pending = {}
        self.state = "new"
        self.lock = Lock()
        self.output = Lock()

    def reply(self, rid, *, result=None, error=None):
        payload = {"error": error} if error else {"result": result}
        raw = encode({"jsonrpc": "2.0", "id": rid, **payload})+b"\n"
        with self.output:
            sys.stdout.buffer.write(raw)
            sys.stdout.buffer.flush()

    def error(self, rid, code, message):
        self.reply(rid, error={"code": code, "message": message})

    def run_tool(self, rid, name, args, stop):
        try:
            if stop.is_set():
                return
            data = self.lab.run(name, args, stop).answer
            failed = data.get("status") == "not_checked"
        except Cancelled:
            return
        except (OSError, ValueError, KeyError, TypeError, RecursionError, OverflowError) as ex:
            failed = True
            data = {"status": "not_checked", "diagnostic": str(ex)[:512]}
        except Exception as ex:
            # An exception on the worker must never leave the client waiting for a reply.
            self.error(rid, -32603, f"Local experiment failed ({type(ex).__name__})")
            return
        finally:
            with self.lock:
                self.pending.pop(rid, None)
        if not stop.is_set():
            self.reply(rid, result={"isError": failed, "structuredContent": data,
                                    "content": [{"type": "text", "text": encode(data).decode()}]})

    def notification(self, method, params):
        if method == "notifications/initialized" and self.state == "negotiated":
            self.state = "ready"
        elif method == "notifications/cancelled":
            key = params.get("requestId")
            if type(key) not in (int, str):
                return
            with self.lock:
                if key in self.pending:
                    self.pending[key].set()

    def receive(self, message):
        if not isinstance(message, dict) or message.get("jsonrpc") != "2.0" or not isinstance(message.get("method"), str):
            self.error(None, -32600, "Expected a JSON-RPC 2.0 request")
            return
        method, params = message["method"], message.get("params", {})
        if "id" not in message:
            if isinstance(params, dict):
                self.notification(method, params)
            return
        rid = message["id"]
        if type(rid) not in (int, str):
            self.error(None, -32600, "Invalid request identifier")
        elif not isinstance(params, dict):
            self.error(rid, -32602, "Expected named parameters")
        elif method == "ping":
            self.reply(rid, result={})
        elif method == "initialize":
            if (self.state != "new" or not isinstance(params.get("protocolVersion"), str)
                    or not isinstance(params.get("clientInfo"), dict)
                    or not isinstance(params.get("capabilities"), dict)):
                self.error(rid, -32602, "Invalid initialization")
                return
            self.state = "negotiated"
            self.reply(rid, result={"protocolVersion": PROTOCOL, "capabilities": {"tools": {}},
                "serverInfo": {"name": "genesis-linkage", "version": "1.0.0"},
                "instructions": "Inspect a sketch before predicting motion. Keep original targets, observations, "
                                "unchecked rows and disagreements distinct. These are sampled simulations."})
        elif self.state != "ready":
            self.error(rid, -32600, "Complete the initialize handshake first")
        elif method == "tools/list":
            source = self.lab.selected
            self.reply(rid, result={"tools": catalog(source is not None,
                       bool(source and source["format"] == "genesis.linkage.study"))})
        elif method == "tools/call":
            name = params.get("name")
            if not isinstance(name, str) or name not in TOOLS:
                self.error(rid, -32602, "Unknown tool")
                return
            with self.lock:
                if rid in self.pending or len(self.pending) >= 8:
                    self.error(rid, -32600, "Duplicate ID or queue full")
                    return
                self.pending[rid] = stop = Event()
            self.worker.submit(self.run_tool, rid, name, params.get("arguments", {}), stop)
        else:
            self.error(rid, -32601, "Method not found")

    def serve(self):
        try:
            stream = sys.stdin.buffer
            while line := stream.readline(MAX_REQUEST+1):
                if len(line) > MAX_REQUEST:
                    while line and not line.endswith(b"\n"):
                        line = stream.readline(MAX_REQUEST+1)
                    self.error(None, -32600, "Request exceeds 128 KiB")
                    continue
                try:
                    request = decode(line)
                    encode(request)  # reject non-finite numbers and unpaired surrogates
                except (ValueError, RecursionError):
                    self.error(None, -32700, "Invalid UTF-8 JSON")
                    continue
                self.receive(request)
        finally:
            with self.lock:
                for stop in self.pending.values():
                    stop.set()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, help="One optional document, read once at startup")
    options = parser.parse_args()
    with ThreadPoolExecutor(max_workers=1) as worker:
        Session(Lab(options.input), worker).serve()


if __name__ == "__main__":
    main()
