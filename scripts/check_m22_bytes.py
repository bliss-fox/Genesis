"""D01/D04. Replay the unmodified 79-document corpus in file and binary pipe modes.

--windows additionally needs a reserved desktop. Uses only the tested client for
the real window and runs --verify-view against an artifact from the same build.
"""
import argparse
import datetime
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import traceback


INDEX = "c12b3efa2e86ce195211076d759d0f8290248e018944b4708bc54f2d43b482b1"
SUFFIX = {"nul_only": b"\0", "nul_suffix": b"\0X", "sub_suffix": b"\x1aX",
          "plain_suffix": b"X", "trailing_ws": b"\t\r\n"}


def require(ok, message):
    if not ok:
        raise ValueError(message)


def timestamp():
    return datetime.datetime.now().astimezone().isoformat()


def dump(path, row):
    with path.open("x", encoding="utf-8") as f:
        json.dump(row, f, indent=2, ensure_ascii=False)


def read(path):
    return json.loads(path.read_bytes().decode("utf-8"))


def digest(path):
    return sha256(path.read_bytes()).hexdigest()


def same_json(a, b):
    # Do not permit Python bool/int equality or erase integer vs float types.
    return json.dumps(a, sort_keys=True, allow_nan=False) == json.dumps(b, sort_keys=True, allow_nan=False)


def cli_case(path, spec, exe, folder, mode):
    tag = spec["name"] + "." + mode
    raw = path.read_bytes()
    cmd = [str(exe), str(path) if mode == "file" else "-"]
    start = timestamp()
    with subprocess.Popen(cmd, cwd=folder, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                          creationflags=subprocess.CREATE_NO_WINDOW) as child:
        try:
            out, err = child.communicate(raw if mode == "stdin" else None, timeout=60)
        except subprocess.TimeoutExpired:
            child.kill()
            out, err = child.communicate()
    (folder / (tag + ".json")).write_bytes(out)
    (folder / (tag + ".err")).write_bytes(err)
    report = dict(cmd=cmd, start=start, end=timestamp(), pid=child.pid, exit=child.returncode, cwd=str(folder),
                  input_sha256=spec["sha256"], stdout_sha256=sha256(out).hexdigest(), stderr_sha256=sha256(err).hexdigest())
    try:
        data = json.loads(out.decode("utf-8"))
        records = data["records"]
        report.update(diagnostic=data.get("diagnostic", ""), evaluation=data["evaluation"]["status"],
                      trajectory=data["trajectory"]["status"], frames=sum(len(r["snapshots"]) for r in records))
        if spec["expected"]:
            require(child.returncode == 0 and len(records) == 1 and report["frames"] == 4001 and
                    report["trajectory"] == "passed" and report["evaluation"] == "not_checked"
                    and not report["diagnostic"], "legal control did not finish")
            require(same_json(records[0]["design"], read(path)["design"]), "source or design changed")
        else:
            msg = report["diagnostic"]
            require(child.returncode == 1 and records == [] and report["frames"] == 0 and
                    report["trajectory"] == report["evaluation"] == "incomplete", "invalid document ran")
            require(msg and spec["field"] in msg and "\ufffd" not in msg, "missing or lossy diagnostic")
            if spec["group"] == "bad_raw_UTF8_or_control":
                pos = raw.index(b'"density_source": "') + len(b'"density_source": "')
                fragment = raw[pos:raw.index(b'"', pos)].hex(" ").upper()
                require("density_source" in msg and str(pos) in msg and fragment in msg, "unlocated invalid bytes")
    except Exception:
        report["error"] = traceback.format_exc()
    return report


def window_case(path, spec, client, output, reference, verify=None):
    from exercise_m22 import LiveDriver, VK_SPACE, WM_KEYDOWN, WM_KEYUP
    folder = output / spec["name"]
    args = [path] if path else []
    if verify:
        args.extend(["--verify-view", verify])
    expected = spec["expected"]
    w = LiveDriver(client / "Genesis.exe", folder, *args, expected_exit=int(not expected))
    info = dict(cmd=list(map(str, [w.exe, *args, "--out", folder])), start=timestamp(), cwd=os.getcwd(),
                input_sha256=spec["sha256"])
    try:
        with w:
            info.update(pid=w.proc.pid, session=w.ready["session"], hwnd=w.hwnd)
            frame = w.present()
            require(w.ready["sample_mode"] is True and frame["sample_mode"] is True, "not an explicit document")
            if expected:
                require(frame["design_state"] == "hinged" and frame["revision"] == 1 and not w.ready["input_error"],
                        "legal input did not load as hinged R1")
                _, result = w.run_trial(1)
                require(result["applied"] is True and same_json(read(folder / "run-1.json"), read(reference)),
                        "live trial differs from full CLI report")
                info.update(run_id=result["run_id"], frames=4001)
            else:
                error = read(folder / "error.json")
                info["diagnostic"] = error["diagnostic"]
                require(error["records"] == [] and error["evaluation"]["status"] == error["trajectory"]["status"]
                        == "incomplete" and error["diagnostic"] == w.ready["input_error"] != "", "unreadable diagnostic")
                if reference:
                    require(read(reference)["diagnostic"] == error["diagnostic"], "diagnostic differs from CLI")
                for message in (WM_KEYDOWN, WM_KEYUP):
                    w.send(message, VK_SPACE)
                    key = w.wait("key_message", message=message, vk=VK_SPACE, since_ms=frame["wall_ms"])
                    frame = w.present(since_ms=key["wall_ms"])
                    require(frame["state"] == frame["design_state"] == "invalid" and
                            frame["trajectory"] == frame["evaluation"] == "incomplete" and
                            frame["run"] == frame["formal_part_count"] == frame["revision"] == 0, "invalid state lost")
                if spec.get("reason"):
                    require(spec["reason"] in error["diagnostic"], "wrong failure reason")
                if spec["group"] in ("bad_raw_UTF8_or_control", "JSON_suffix"):
                    w.shot(folder / "diagnostic.png")
        events = [json.loads(line) for line in (folder / "events.jsonl").read_bytes().decode().splitlines()]
        require(events[-1]["event"] == "close" and all(e["event"] != "commit" for e in events), "end or commit")
        if not expected:
            require(not any(e["event"] in ("start", "result") for e in events)
                    and not any(next(folder.glob(p), None) for p in ("run-*.json", "design-*.json", "view*.json")),
                    "unexpected trial or published design")
    except Exception:
        info["error"] = traceback.format_exc()
    info.update(end=timestamp(), exit=w.proc.poll() if w.proc else None)
    require(info["exit"] is not None, f"unsettled process for {folder}")
    return info


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("out", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--inputs", type=Path, required=True)
    ap.add_argument("--windows", action="store_true", help="Requires explicit reserved-desktop permission")
    args = ap.parse_args()
    out, client, inputs = (p.resolve() for p in (args.out, args.client, args.inputs))
    index = inputs / "index.json"
    require(digest(index) == INDEX, "wrong original input index")
    cases = read(index)
    version = read(client / "version.json")
    for name in ("world_release.exe", "world.dll", "Genesis.exe"):
        require(digest(client / name) == version["sha256"][name], f"wrong client identity {name}")
    out.mkdir(parents=True)
    cli = out / "cli"
    cli.mkdir()
    dump(out / "identity.json", dict(client=str(client), version=version, index=INDEX, driver=digest(Path(__file__)),
                                    environment={k: os.environ.get(k) for k in ("PATH", "TEMP", "TMP", "PYTHONPATH")}))
    failed = []
    totals = {}

    def collect(name, route, report):
        with (out / "commands.jsonl").open("a", encoding="utf-8") as f:
            print(json.dumps(dict(name=name, route=route, **report)), file=f)
        totals.setdefault(route, 0)
        if "error" in report:
            failed.append([name, route])
            print(name, route, report["error"].splitlines()[-1], flush=True)
        else:
            totals[route] += 1

    for spec in cases:
        path = inputs / spec["path"]
        name = spec["name"]
        require(digest(path) == spec["sha256"], f"{name}: input hash mismatch")
        first = cli_case(path, spec, client / "world_release.exe", cli, "file")
        second = cli_case(path, spec, client / "world_release.exe", cli, "stdin")
        if first["stdout_sha256"] != second["stdout_sha256"]:
            second.setdefault("error", "stdin and file output differ")
        collect(name, "file", first)
        collect(name, "stdin", second)
    if args.windows:
        for spec in cases:
            name = spec["name"]
            report = window_case(inputs / spec["path"], spec, client, out / "windows", cli / (name + ".file.json"))
            collect(name, "windows", report)
            print(name, "window exit", report["exit"], flush=True)
        valid = inputs / "valid0.json"
        artifact = (out / "windows/valid0/view.json").read_bytes()
        artifacts = {name: artifact + suffix for name, suffix in SUFFIX.items()}
        source = read(valid)["design"]["part"]["density_source"].encode()
        require(source in artifact, "generated view missing original source")
        for spec in cases:
            if spec["group"] == "bad_raw_UTF8_or_control":
                raw = (inputs / spec["path"]).read_bytes()
                fragment = raw.split(b'"density_source": "', 1)[1].split(b'"', 1)[0]
                artifacts[spec["name"]] = artifact.replace(source, fragment, 1)
        for name, data in artifacts.items():
            view = out / (name + ".view.json")
            view.write_bytes(data)
            spec = dict(name=name, expected=name == "trailing_ws", group="verify", sha256=digest(valid))
            if name not in SUFFIX:
                spec["reason"] = "density_source"
            reference = cli / "valid0.file.json" if spec["expected"] else None
            report = window_case(valid, spec, client, out / "verify", reference, view)
            collect(name, "verify", dict(verify_sha256=digest(view), **report))
        view = out / "windows/valid0/view.json"
        spec = dict(name="no-document", expected=False, group="verify", sha256=None, reason="--verify-view")
        report = window_case(None, spec, client, out / "verify", None, view)
        collect(spec["name"], "verify", dict(verify_sha256=digest(view), **report))
    dump(out / "summary.json", dict(matched=totals, failed=failed))
    print(totals, failed)
    return int(bool(failed))


if __name__ == "__main__":
    raise SystemExit(main())
