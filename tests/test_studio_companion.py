"""Exercise opt-in read-only conversation on localhost without real model credentials."""
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
import subprocess
import threading


VIEWER = Path(__file__).resolve().parents[1] / "build" / "world_viewer"


def test_companion_boundaries():
    seen = []
    finish = threading.Event()

    class Model(BaseHTTPRequestHandler):
        def do_POST(self):
            scenario, protocol = self.path.lstrip("/").split("/", 1)
            body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
            assert "Authorization" not in self.headers and body["model"] == "buddy-test"
            assert "private-only" not in str(body)
            if protocol == "messages":
                request = body["messages"][0]["content"]
            elif protocol == "responses":
                assert body["store"] is False
                request = body["input"]
            else:
                assert protocol == "chat/completions"
                request = body["messages"][1]["content"]
            data = json.loads(request)
            question = data["question"]
            expected = dict(scene="我的草图", question=question)
            if question == "second":
                expected["previous"] = dict(question="first", answer="在这里")
            assert data == expected
            seen.append((protocol, question))
            if scenario == "delay":
                finish.wait(timeout=10)
            text = '{"scene":"单缸发动机","steps":[1]}' if question == "second" else "在这里"
            refused = scenario == "refuse"
            if protocol == "messages":
                reply = dict(role="assistant", content=[dict(type="text", text=text)],
                             stop_reason="refusal" if refused else "end_turn")
            elif protocol == "responses":
                message = dict(type="message", content=[dict(type="output_text", text=text)])
                reply = dict(status="incomplete" if refused else "completed", output=[message])
            else:
                choice = dict(finish_reason="length" if refused else "stop", message=dict(content=text))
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
            address = f"http://127.0.0.1:{server.server_port}"
            subprocess.run([VIEWER / "viewer_studio_contract.exe", "--companion", address],
                           check=True, cwd=VIEWER, timeout=30)
            assert seen == [(p, q) for p in ("responses", "messages", "chat/completions")
                            for q in ("first", "second", "third", "讨论一下\n\n我选取的本机读数\n样本\n1.25 mm",
                                      "refused", "cancel")]
        finally:
            finish.set()
            server.shutdown()
            thread.join()
