"""D01 and D13 on an extracted M2.2 client. One group at a time, always a new path.

Pass --review build/m21c-fix/review from a checkout. Packaged scripts use ../review.
The keyboard, C and V groups require an idle, unlocked, Chinese-layout desktop.
"""
import argparse
import datetime
from hashlib import sha256
from pathlib import Path
import shutil
import subprocess
import sys

from check_viewer import check_shutdown, digest, read, require
import exercise_m22 as ex
import recheck_m21c as legacy
from record_m22_session import _identity

SCRIPTS = Path(__file__).resolve().parent
GROUPS = ("startup", "headless", "gate", "a", "b", "keyboard", "keyboard-movie", "c", "v")


def stamp():
    return datetime.datetime.now().astimezone().isoformat()


def run(out, name, *argv, cwd=None):
    command = [sys.executable, "-B", "-u", "-X", "utf8", *map(str, argv)]
    entry = dict(command=command, cwd=str(cwd or SCRIPTS), start=stamp())
    print(stamp(), "Running", subprocess.list2cmdline(command), flush=True)
    with (out / f"{name}.log").open("xb") as log:
        result = subprocess.run(command, cwd=cwd or SCRIPTS, stdout=log, stderr=subprocess.STDOUT)
    entry.update(end=stamp(), exit=result.returncode)
    legacy.write(out / f"{name}.json", entry)
    result.check_returncode()


def startup(out, client):
    blank = ex.stage_blank_client(client, out / "_blank_client")
    with ex.LiveDriver(blank, out / "empty", "--assist", "off") as w:
        w.key(ex.VK_SPACE)
        key = w.wait("key_message", vk=ex.VK_SPACE, message=ex.WM_KEYUP)
        f = w.present(since_ms=key["wall_ms"], design_state="empty", run=0)
        require(not f["sample_mode"] and not f["formal_part_count"] and not f["part_id"] and
                not f["hinge_id"] and f["trajectory"] != "passed" and f["evaluation"] != "passed", "false start")
        w.shot(w.folder / "empty.png")
        w.click((635, 445))
        first = w.wait("sketch_point", index=0)
        begin, = [r for r in w.rows() if r["event"] == "creation_begin"]
        require(first["input_ms"] <= begin["wall_ms"] <= first["wall_ms"], "first click clock reversed")
        require(not any(r["event"] in {"start", "commit"} for r in w.rows()), "empty action wrote history")
    app = client / "Genesis.exe"
    for name in ("start", "tee"):
        sample = client / f"cases/{name}.json"
        simulation = read(sample)["simulation"]
        end_us = simulation["step_us"] * simulation["steps"]
        with ex.LiveDriver(app, out / name, sample) as w:
            frame = w.present(design_state="hinged", sample_mode=True)
            w.move(tuple(map(round, frame["pin_px"])))
            w.present(hover=frame["hinge_id"])
            w.shot(w.folder / "sample.png")
            pin = tuple(map(round, frame["pin_px"]))
            w.click(pin)
            hit = w.wait("pick", since_ms=frame["wall_ms"], x=pin[0], y=pin[1])
            require(hit["id"] == frame["hinge_id"], f"{name} missed hinge")
            w.wait("pointer_up", since_ms=hit["wall_ms"])
            w.present(revision=1, run=0)
            if name == "start":
                _, result = w.run_trial(1)
            else:
                # The original T sample has only 80 ticks (20 ms), shorter
                # than two 60 Hz refresh periods. Keep its exact input.
                w.send(ex.WM_KEYDOWN, ex.VK_SPACE)
                result = w.wait("result", result_run=1)
                w.wait("present", run=1, time_us=end_us, done=True)
                w.send(ex.WM_KEYUP, ex.VK_SPACE)
                w.wait("release", run=1)
                w.present(run=0, time_us=0)
            report = read(w.folder / "run-1.json")
            require(result["applied"] and result["status"] == "completed"
                    and len(report["records"][0]["snapshots"]) == simulation["steps"] + 1,
                    f"{name} result or sample count mismatch")
    for name in ("missing", "broken"):
        source = out / f"{name}.json"
        if name == "broken":
            source.write_bytes(b"{")
        with ex.LiveDriver(app, out / name, source, expected_exit=1) as w:
            w.key(ex.VK_SPACE)
            key = w.wait("key_message", vk=ex.VK_SPACE, message=ex.WM_KEYUP)
            w.present(since_ms=key["wall_ms"], state="invalid", run=0, trajectory="incomplete",
                      evaluation="incomplete")
            require(read(w.folder / "error.json")["diagnostic"], f"{name} diagnostic missing")
            w.shot(w.folder / "invalid.png")
        require(not list(w.folder.glob("run-*.json")) and not (w.folder / "view.json").exists(), name)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("group", choices=GROUPS)
    ap.add_argument("out", type=Path)
    ap.add_argument("--client", type=Path, required=True)
    ap.add_argument("--review", type=Path, default=SCRIPTS.parent / "review")
    args = ap.parse_args()
    out, client = args.out.resolve(), args.client.resolve(strict=True)
    group = args.group
    out.mkdir(parents=True)
    review = args.review.resolve(strict=True)
    kit = review / "M2.1"
    gate = review / "M21a-review-e0e54d7/gate.py"
    helper = kit / "check_headless.py"
    require(digest(helper) == "37a21e90415de1cb2dac59bff30513774d874c468f7f42d6dd0bc47f29d71e6d",
            "unexpected M2.1 reference")
    require(digest(gate) == "ff0bc90692df2a7ee5412e686a40cdde571510d9fe6ad7e6967bb767c9f0db69",
            "unexpected observation/target gate")
    cases = "".join(f"{p.name} {digest(p)}\n" for p in sorted((kit / "cases").glob("*.json")))
    require(sha256(cases.encode()).hexdigest() == "968bd04b0fc09b331cd0594e7a0d7eb0ba7c70c110aec498b9990d17fd1604ee",
            "unexpected M2.1 cases")
    version = read(client / "version.json")
    identity = _identity(client)
    legacy.write(out / "identity.json", identity)
    for k, expected in version["sha256"].items():
        require(digest(client / k) == expected, f"client differs: {k}")
    app, cli = client / "Genesis.exe", client / "world_release.exe"
    pair = ["--viewer", app, "--exe", cli]
    folder = out / "sessions"
    if group == "startup":
        startup(folder, client)
    elif group == "headless":
        run(out, "headless", helper, "--exe", cli, "--self-test")
    elif group == "gate":
        # gate.py resolves the CLI and validation scripts through its working directory.
        root = out / "gate-root"
        (root / "build/world").mkdir(parents=True)
        (root / "scripts").mkdir()
        for path in [cli, *client.glob("*.dll")]:
            dest = root / "build/world" / path.name
            shutil.copyfile(path, dest)
            require(digest(dest) == version["sha256"][path.name], "gate copy changed")
        for name in ("exercise_viewer", "check_viewer", "capture_m22", "record_m22_session", "recheck_m22", "m22_target"):
            shutil.copyfile(SCRIPTS / f"{name}.py", root / "scripts" / f"{name}.py")
        shutil.copytree(client / "cases", root / "apps/world_viewer/cases")
        run(out, "gate", gate, folder, "--app", app, cwd=root)
    elif group in ("a", "b"):
        run(out, group, SCRIPTS / "recheck_m21c_windows.py", group, folder, app, cli)
        sessions = sorted(p for p in folder.iterdir() if p.is_dir())
        if group == "a":
            require(len(sessions) == 20, "missing A sessions")
            run(out, "check-a", SCRIPTS / "check_viewer.py", *pair, *sessions)
            run(out, "pixels", SCRIPTS / "check_viewer_pixels.py", folder / "picking")
        else:
            require(len(sessions) == 6, "missing B sessions")
            run(out, "check-b", SCRIPTS / "check_pivot.py", folder, *pair)
    elif group.startswith("keyboard"):
        extra = ["--only", "movie"] if group == "keyboard-movie" else []
        run(out, group, SCRIPTS / "check_m22_keyboard.py", folder, "--client", client, *extra)
    elif group == "c":
        run(out, "assist", SCRIPTS / "exercise_assist.py", folder, *pair, "--kit", kit)
        run(out, "metrics", SCRIPTS / "assist_metrics.py", folder)
    elif group == "v":
        run(out, "visibility", SCRIPTS / "exercise_visibility.py", folder, *pair, "--kit", kit)
        run(out, "visibility-verify", SCRIPTS / "exercise_visibility.py", folder, "--verify")
    if group in ("c", "v"):
        run(out, "layout", SCRIPTS / "recheck_m21c_assist.py", folder, "--layout", "--out", out / "requests.json")
    count = 0
    for log in sorted(folder.rglob("events.jsonl")):
        events = legacy.rows(log)
        check_shutdown(events, log.parent.name, folder=log.parent, exe=cli, strict_window=True)
        runtime = read(log.parent / "runtime.json")
        ready, = [r for r in events if r["event"] == "ready"]
        require(runtime["hwnd"] == ready["hwnd"] and ready["session"].endswith("-" + str(runtime["pid"])),
                f"{log}: process")
        for filename in ("Genesis.exe", "world.dll"):
            require(runtime["sha256"][filename] == version["sha256"][filename], f"{log}: {filename}")
        if group in ("b", "keyboard", "keyboard-movie"):
            require(all(e.get("assist_mode", "off") == "off" and e["event"] not in
                        ("assist_request", "assist_visible") for e in events), f"assistance active {log}")
        count += 1
    required = {"startup": 5, "headless": 0, "gate": 3, "a": 20, "b": 6, "keyboard": 6,
                "keyboard-movie": 1, "c": 17, "v": 10}
    require(count == required[group], f"missing real window logs {group}: {count} of {required[group]}")
    if group in ("a", "b", "c", "keyboard-movie"):
        from capture_m22 import verify_movie
        movie = folder / ("demo" if group == "c" else "movie") / "operation.mp4"
        require(movie.is_file() and movie.stat().st_size > 0, f"missing recording {movie}")
        video = verify_movie(movie.parent)
        print("Decoded", video["frame_count"], "frames, maximum gap ms", video["max_gap_ms"])
    if group in ("startup", "a", "b", "c", "keyboard", "keyboard-movie"):
        audit = legacy.audit([folder], cli)
        legacy.write(out / "physical-replay.json", audit)
        print(audit["counts"], audit["frames"], "snapshots")
    require(_identity(client) == identity, "changed client")
    legacy.write(out / "completed.json", dict(group=group, sessions=count, end=stamp()))
    print("PASS", group, count, "sessions")


if __name__ == "__main__":
    main()
