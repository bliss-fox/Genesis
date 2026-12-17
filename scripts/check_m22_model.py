"""D10 real-model checks on new parts. Use --verify for read-only re-audit."""
import argparse
import json
import math
from pathlib import Path
import time

import numpy as np
from PIL import Image

import audit_m22 as history
import exercise_m22 as ex
from capture_m22 import WindowCapture
import recheck_m21c_assist as model
from record_m22_session import _identity, _loaded, _verify_runs, write_json
from recheck_m22 import decode, digest, require

WEIGHTS = Path(__file__).resolve().parents[1] / "apps/world_viewer/intent_weights.hpp"
CASES = {"clear": [(3, "accept")], "persistent": [(3, "blocked")],
         "control": [(3, "ignore"), (5, "accept")]}
RECTANGLE = [(0, 0), (250, 0), (250, 200), (0, 200)]
NOTICE = "请先确认试摆轴后再试摆"


def _setup(w, case):
    w.resize_client(1440, 900)
    w.create_polygon(ex.TRI_PTS if case == "control" else RECTANGLE, "8", "2500", 2)
    if case == "control":
        w.place_hinge("20", "30", 3)
    w.key(ord("1"))
    w.present(at=[0, 0, 1])
    if case != "control":
        w.key(ord("P"))
        w.present(creation_stage="place_hinge")
        w.key(ord("E"))
        w.present(creation_numeric=True, field=0)
        w.text("220")
        w.key(ex.VK_TAB)
        w.present(field=1)
        w.text("169")
        w.key(ex.VK_RETURN)
        w.present(hinge_pinned=True)
        w.key(ex.VK_SPACE)
        w.present(hinge_pinned=True, status_notice=NOTICE)
        w.key(ex.VK_RETURN)
        w.present(revision=3, status_notice=NOTICE if case == "persistent" else "")


def _drag(w, capture, case, revision, action):
    row = w.present(revision=revision, edit_mode="idle")
    x, y = map(round, ex.project_world_mm(row, row["pivot_mm"]))
    require(math.dist([x, y], row["pin_px"]) <= 1, "wrong pin projection")
    # Reproject after fitting the new part. Reproduce both original drag directions.
    scale = row["width"] / 1440
    dx, dy = (140, -6) if case == "control" else (round(19 * row["width"] / 36) - x, 29)
    w.send(ex.WM_LBUTTONDOWN, 1, (x, y))
    for i in range(1, 11):
        end = (round(x + dx * i / 10), round(y + dy * scale * i / 10))
        w.move(end, 1)
        time.sleep(.015)
    hidden = action == "blocked"
    w.wait("assist_reply", revision=revision, status="level")
    before = w.present(revision=revision, edit_mode="drag", candidate_acceptable=not hidden,
                       candidate_occluded=hidden, suppression_reason="transient_hud" if hidden else "")
    image = w.folder / f"drag-r{revision}.png"
    capture.grab().save(image)
    after = w.present(revision=revision, draft_id=before["draft_id"], seq=before["seq"],
                      request_id=before["request_id"], suggestion_id=before["suggestion_id"])
    write_json(image.with_suffix(".json"), dict(first=before["wall_ms"], last=after["wall_ms"],
                                               sha256=digest(image), end=list(end)))
    if action != "ignore":
        w.send(ex.WM_KEYDOWN, ex.VK_TAB, lparam=1)
        w.send(ex.WM_KEYDOWN, ex.VK_TAB, lparam=(1 << 30) | 1)
        w.send(ex.WM_KEYUP, ex.VK_TAB, lparam=1)
        w.wait("key_message", since_ms=after["wall_ms"], message=ex.WM_KEYUP, vk=ex.VK_TAB)
        w.present(revision=revision + int(not hidden), edit_mode="drag" if hidden else "idle")
    w.send(ex.WM_LBUTTONUP, 0, end)
    w.wait("pointer_up", since_ms=after["wall_ms"], x=end[0], y=end[1])
    return w.present(revision=revision + 1, edit_mode="idle")


def _live(root, case, client, identity):
    options = ["--assist", "model"]
    if case == "persistent":
        options.append("--test-persist-notice")
    with (ex.LiveDriver(client / "Genesis.exe", root / case, *options) as w,
          WindowCapture(w.hwnd, w.proc) as capture):
        loaded = _loaded(w.proc, client, identity["runtime_sha256"])
        write_json(w.folder / "source.json", dict(input_injection=True, human_verified=False,
                                                   loaded=loaded, identity=identity, options=options))
        _setup(w, case)
        for revision, action in CASES[case]:
            final = _drag(w, capture, case, revision, action)
            if action == "ignore":
                w.key(ord("Z"))
                w.present(revision=revision+2, pivot_mm=[20, 30, 0])
        if case == "control":
            w.run_trial(1)
            pivot = final["pivot_mm"]
            w.key(ord("Z"))
            w.present(revision=7, pivot_mm=[20, 30, 0])
            w.key(ord("E"))
            w.present(edit_mode="numeric", field=0)
            w.text(str(pivot[0]))
            w.key(ex.VK_TAB)
            w.present(field=1)
            w.text(str(pivot[1]))
            w.key(ex.VK_RETURN)
            w.present(revision=8, edit_mode="idle", pivot_mm=pivot)
            w.run_trial(2)


def _pixels(image, frame):
    level = [frame["draft_mm"][0], *frame["pivot_mm"][1:]]
    marker = ex.project_world_mm(frame, level)
    free = ex.project_world_mm(frame, frame["draft_mm"])
    require(math.dist(free, frame["draft_px"]) <= 2 and math.dist(marker, frame["suggestion_px"]) <= 2,
            "camera projection mismatch")
    scale = min(1.12 * frame["dpi"] / 96, frame["width"] / 1020, frame["height"] / 620)
    radius = 17 if math.dist(free, marker) >= 17 * scale else 24
    span = math.ceil((radius + 5) * scale)
    with Image.open(image) as img:
        require(img.size == (frame["width"], frame["height"]), "not a client image")
        rgb = np.asarray(img.convert("RGB"), dtype=int)
    yy, xx = np.ogrid[-span:span, -span:span]
    diamond = abs(abs(xx) + abs(yy) - radius * scale) < 3 * scale
    ring = abs(np.hypot(xx, yy) - 9.5 * scale) < 2.5 * scale

    def count(point, color, mask):
        x, y = map(round, point)
        region = rgb[y-span:y+span, x-span:x+span]
        return int(((np.max(abs(region - color), axis=2) < 25) & mask).sum())

    mint = count(free, (95, 232, 201), ring)
    lilac = count(marker, (202, 183, 255), diamond)
    require(mint >= 16 and (lilac == 0 if frame["candidate_occluded"] else lilac >= 16),
            f"{image}: inconsistent mint ({mint}) or lilac ({lilac}) pixels")
    return dict(marker_px=marker, free_px=free, lilac=lilac, mint=mint)


def _ticket(folder, lines, rows, revision, action, weights, model_id):
    ids = [i for i, e in enumerate(rows) if e["event"] == "assist_request" and e["revision"] == revision]
    idx, = ids
    ticket = rows[idx]
    rid, draft = ticket["request_id"], ticket["draft_id"]
    binding = model.binding(folder, revision)
    before = rows[:idx]
    edit, = [e for e in before if e["event"] == "edit_begin" and e["draft_id"] == draft]
    previews = [e for e in before if e["event"] == "preview" and e["draft_id"] == draft]
    positions = [edit["pivot_mm"]] + [e["draft_mm"] for e in previews]
    length = sum(math.dist(a, b) for a, b in zip(positions, positions[1:]))
    commit_at_start, = [e for e in before if e["event"] == "commit" and e["revision"] == revision]
    history.check_drag_binding(edit, binding, commit_at_start)
    history.same(ticket, edit, ("generation", "revision", "work_id", "part_id", "hinge_id",
                                 "geometry_key", "design_fingerprint", "experiment_fingerprint"), "ticket")
    require(edit["mode"] == "drag" and ticket["interaction_generation"] == edit["generation"]
            and ticket["base_revision"] == revision and ticket["assist_mode"] == "model"
            and ticket["seq"] == previews[-1]["seq"] and all(not p["injected"] for p in previews)
            and ticket["stable_ms"] >= 120 and ticket["timeout_ms"] == 500 and ticket["provider"] == model_id,
            "invalid authority or timing")
    options, candidates = model.check_context(ticket, lines[idx], positions[-1], edit["pivot_mm"], length, 0)
    chain = [e for e in rows[idx:] if e.get("request_id") == rid]
    reply, = [e for e in chain if e["event"] == "assist_reply"]
    commit, = [e for e in chain if e["event"] == "commit"]
    invalid, = [e for e in chain if e["event"] == "assist_invalidate"]
    require(model.infer(weights, ticket["context"]) == model.decoded(reply["raw"], options)
            == reply["model_intent"] == reply["status"] == "level"
            and reply["provider"] == model_id and 0 <= reply["elapsed_ms"] < 500, "model mismatch")
    history.same(reply, ticket, ("generation", "revision"), "reply")
    visible = [e for e in chain if e["event"] == "assist_visible"]
    hidden, accepted = action == "blocked", action == "accept"
    require((not visible if hidden else len(visible) == 1 and visible[0]["candidate_id"] == options["level"])
            and invalid["pending"] is False and invalid["visible"] is (not hidden)
            and invalid["reason"] == ("commit" if accepted else "release"), "bad visibility lifecycle")
    marker = folder / f"drag-r{revision}.png"
    capture = history.read(marker.with_suffix(".json"))
    require(capture["sha256"] == digest(marker), "image digest mismatch")
    frames = [e for e in chain if e["event"] == "present" and
              capture["first"] <= e["wall_ms"] <= capture["last"]]
    require(frames[0]["wall_ms"] == capture["first"] < capture["last"] == frames[-1]["wall_ms"],
            "unbound capture")
    for frame in frames:
        history.same(frame, ticket, ("draft_id", "revision", "seq", "generation", "part_id", "geometry_key",
                                     "hinge_id"), "frame")
        model.check_layout(frame, ticket)
        require(frame["assist_mode"] == "model" and frame["selected"] == ticket["hinge_id"]
                and frame["candidate_visible"] is (not hidden) and frame["candidate_acceptable"] is (not hidden)
                and frame["draft_mm"] == candidates["free"] and frame["mouse_px"] == capture["end"]
                and frame["suggestion_id"] == ("" if hidden else options["level"])
                and frame.get("suggestion_mm") == (None if hidden else candidates["level"])
                and frame["suppression_reason"] == ("transient_hud" if hidden else "")
                and frame["status_notice"] == (NOTICE if hidden else ""), "wrong layout or context")
    require(ticket["wall_ms"] <= reply["wall_ms"] <= capture["first"] < capture["last"]
            <= invalid["wall_ms"] <= commit["wall_ms"], "out-of-order permission")
    if not hidden:
        require(visible[0]["wall_ms"] <= capture["first"], "unpresented candidate")
    else:
        require(all(not e["candidate_acceptable"] and not e["suggestion_id"]
                    for e in chain if e["event"] == "present"), "hidden authority")
    release = next(e for e in rows[idx:] if e["event"] == "pointer_up")
    keys = [e for e in rows[idx:rows.index(release)] if e["event"] == "key_message"]
    if action == "ignore":
        require(not keys, "ignore test used a shortcut")
    else:
        require([(e["vk"], e["message"], e["repeat"]) for e in keys] ==
                [(9, 256, False), (9, 256, True), (9, 257, False)]
                and capture["last"] <= keys[0]["wall_ms"] <= invalid["wall_ms"], "missing Tab sequence")
    require(release["grabbed"] is (not accepted) and [release["x"], release["y"]] == capture["end"]
            and (commit["wall_ms"] < release["wall_ms"] if accepted else release["wall_ms"] <= commit["wall_ms"])
            and commit["action"] == "move" and commit["base_revision"] == revision
            and commit["revision"] == revision+1 and commit["draft_id"] == draft
            and commit["source"] == ("model" if accepted else "manual")
            and commit["pivot_mm"] == candidates["level" if accepted else "free"], "wrong commit")
    return dict(request_id=rid, level_id=options["level"], action=action, suppression=frames[0]["suppression_reason"],
                selected=commit["pivot_mm"], source=commit["source"], revision=commit["revision"],
                **_pixels(marker, frames[0]))


def _control_trials(folder, cli, kit):
    pairs = history.audit_history(folder, strict_window=True)
    require(len(pairs) == 2 and all(r["applied"] and r["status"] == "completed" for _, r in pairs),
            "expected two applied complete trials")
    outputs = []
    analyses = []
    for start, _ in pairs:
        rev, geom = start["revision"], start["geometry_revision"]
        request = history.read(folder / f"input-{rev}.json")
        view = history.read(folder / f"view-{rev}.json")
        report = history.read(folder / f"run-{start['run']}.json")
        analyses.append(ex.independent_prism_analysis(request, view, report, cli, rev, geom))
        outputs.append(report["records"][0])
    a, b = outputs
    history.same(a, b, ("design", "geometry", "simulation", "snapshots"), "manual/model")
    require([a["revision"], b["revision"]] == [6, 8] and len(a["snapshots"]) == 4001,
            "missing same-point manual or model samples")
    official = []
    if kit is not None:
        _verify_runs(folder, cli, kit, official)
        require(len(official) == 2 and all("independent" in e for e in official), "missing official checks")
    return dict(equal_ticks=len(a["snapshots"]), analyses=analyses, kit_checks=official)


def verify(root, client, identity, kit):
    key, weights = model.load_weights(WEIGHTS)
    version = history.read(client / "version.json")
    require("PivotIntent-MLP-4x8x3-v1-" + key[:12] == identity["model_id"]
            and version["model_sha256"] == digest(WEIGHTS), "wrong MLP weights")
    checked = {}
    for case, scenarios in CASES.items():
        folder = root / case
        source = history.read(folder / "source.json")
        require(source["identity"] == identity and source["input_injection"] is True
                and ("--test-persist-notice" in source["options"]) == (case == "persistent"),
                f"{case}: stale binary or wrong hook")
        lines = (folder / "events.jsonl").read_text(encoding="utf-8").splitlines()
        rows = [decode(line) for line in lines]
        ready, = [e for e in rows if e["event"] == "ready"]
        require(not ready["sample_mode"] and not ready["test_drag"] and ready["assist_mode"] == "model"
                and ready["provider"] == identity["model_id"] and ready["design_state"] == "empty"
                and rows[-1]["event"] == "close", f"{case}: unexpected session")
        commits = [e for e in rows if e["event"] == "commit"]
        expected = (["creation", "numeric", "manual", "undo", "model", "undo", "numeric"]
                    if case == "control" else ["creation", "numeric", "model" if case == "clear" else "manual"])
        require([c["source"] for c in commits] == expected, f"{case}: extra or missing commit")
        for rev, commit in enumerate(commits, 2):
            require(commit["revision"] == rev and commit["base_revision"] == rev-1, "revision drift")
            doc = history.read(folder / f"design-r{rev}.json")
            history.check_revision(folder, doc, commit, ready["work_id"])
            if rev == 2:
                history.check_creation(rows, commit, doc)
                part = doc["design"]["part"]
                shape = ex.TRI_PTS if case == "control" else RECTANGLE
                require(part["outline_mm"] == list(map(list, shape)) and part["thickness_mm"] == 8
                        and part["density_kg_m3"] == 2500, "wrong test part")
        require(commits[1]["pivot_mm"] == ([20, 30, 0] if case == "control" else [220, 169, 0]),
                "wrong first pivot")
        if case != "control":
            require(any(e["event"] == "present" and e["revision"] == 2 and e.get("hinge_pinned")
                        and e["status_notice"] == NOTICE for e in rows), "missing Space notice")
            require(not any(e["event"] == "start" for e in rows), "unexpected trial")
        requests = [e for e in rows if e["event"] == "assist_request"]
        require([e["revision"] for e in requests] == [rev for rev, _ in scenarios]
                and all(e["request_id"] == e["candidate_version"] == i for i, e in enumerate(requests, 1))
                and all(e["work_id"] == ready["work_id"] for e in requests), "bad request lifecycle")
        require(len(requests) == sum(e["event"] == "assist_reply" for e in rows), "extra reply")
        checked[case] = [_ticket(folder, lines, rows, rev, action, weights, identity["model_id"])
                         for rev, action in scenarios]
        print(case, checked[case], flush=True)
    checked["same_point"] = _control_trials(root / "control", client / "world_release.exe", kit)
    print("Manual/model 4001 matching primary ticks. Official kit trials:",
          len(checked["same_point"]["kit_checks"]), flush=True)
    return checked


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("--client", type=Path, required=True)
    parser.add_argument("--kit", type=Path, help="add original main/half-step verification")
    parser.add_argument("--verify", action="store_true", help="read-only re-audit of recorded sessions")
    args = parser.parse_args()
    root, client = args.root.resolve(), args.client.resolve()
    identity = _identity(client)
    if not args.verify:
        root.mkdir(parents=True)
        for case in CASES:
            _live(root, case, client, identity)
    results = verify(root, client, identity, args.kit.resolve() if args.kit else None)
    if not args.verify:
        write_json(root / "model-checks.json", results)


if __name__ == "__main__":
    main()
