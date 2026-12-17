"""M2.2-AI Stage 1 Exit 5 live native-window driver for Genesis.exe.

IMPORTANT AUTHORIZATION BOUNDARY:
- Must ONLY be executed when explicit desktop input/screenshot authorization has been granted.
- Operates EXCLUSIVELY on the spawned Genesis.exe HWND/PID via targeted Win32 messages.
- Never touches other applications, never records the full desktop, never reads D12 private material.
- Runs with `--assist off` (zero model calls) starting from blank stage.
"""

from __future__ import annotations

import argparse
import csv
import json
from pathlib import Path
import sys
import time

import numpy as np

SCRIPTS_DIR = Path(__file__).resolve().parent
if str(SCRIPTS_DIR) not in sys.path:
    sys.path.insert(0, str(SCRIPTS_DIR))

from exercise_m22 import (  # noqa: E402
    LiveDriver,
    VK_ESCAPE,
    VK_RETURN,
    VK_SPACE,
    VK_TAB,
    WM_LBUTTONDOWN,
    WM_LBUTTONUP,
    WM_MOUSEMOVE,
    WM_RBUTTONDOWN,
    WM_RBUTTONUP,
    require,
    sample_process_resources,
    write_json,
)
from recheck_m22_ai_stage1 import verify_bundle  # noqa: E402


def _measure_comparison_preview_latency(rows, expected_targets, *, min_sent=160, min_distinct=120, p95_budget_ms=50.0):
    target_set = set(expected_targets)
    previews = {}
    ordered_seqs = []
    for r in rows:
        if r.get("event") == "comparison_preview":
            xy = (r.get("x"), r.get("y"))
            if xy not in target_set:
                continue
            s = r["seq"]
            require(not ordered_seqs or s > ordered_seqs[-1], f"comparison_preview out-of-order seq {s}")
            previews[s] = r
            ordered_seqs.append(s)
    first_present = {}
    present_times = []
    for r in rows:
        if r.get("event") == "present":
            seq = r.get("comparison_seq", 0)
            if seq in previews and seq not in first_present:
                ref = previews[seq]
                if "mouse_px" in r and r["mouse_px"] != [ref["x"], ref["y"]]:
                    continue
                first_present[seq] = r["wall_ms"]
                present_times.append(r["wall_ms"])
    latencies = sorted(first_present[s] - previews[s]["input_ms"] for s in first_present)
    require(not latencies or latencies[0] >= 0, "negative comparison preview latency")
    sent = len(expected_targets)
    received = len(previews)
    distinct_seq = len(latencies)
    unique_values = len({tuple(previews[s]["cursor_mm"]) for s in first_present})
    merged = received - distinct_seq
    require(sent >= min_sent, f"sent {sent} < {min_sent}")
    require(distinct_seq >= min_distinct, f"distinct_presented {distinct_seq} < {min_distinct}")
    require(unique_values >= min_distinct, f"unique_values {unique_values} < {min_distinct}")
    p50 = float(np.percentile(latencies, 50))
    p95 = float(np.percentile(latencies, 95))
    max_lat = float(max(latencies))
    gaps = [present_times[i + 1] - present_times[i] for i in range(len(present_times) - 1)]
    max_gap = float(max(gaps)) if gaps else 0.0
    span_s = (present_times[-1] - present_times[0]) / 1000.0 if len(present_times) >= 2 else 0.0
    pos_hz = (len(present_times) - 1) / span_s if span_s > 0 else 0.0
    require(p95 <= p95_budget_ms, f"comparison_preview P95 {p95:.3f} ms > {p95_budget_ms} ms")
    return {
        "sent": sent,
        "received": received,
        "not_received": sent - received,
        "not_presented": sent - distinct_seq,
        "distinct_presented": distinct_seq,
        "unique_values": unique_values,
        "merged": merged,
        "p50_ms": p50,
        "p95_ms": p95,
        "max_ms": max_lat,
        "max_gap_ms": max_gap,
        "position_hz": pos_hz,
        "samples_ms": latencies,
    }


def _set_candidate_numeric(drv: LiveDriver, slot_key: str, x_s: str, y_s: str):
    drv.key(ord(slot_key))
    drv.present(comparison_active=True, comparison_active_slot=slot_key)
    drv.key(ord("E"))
    drv.present(comparison_numeric=True, field=0)
    drv.text(x_s)
    drv.key(VK_TAB)
    drv.present(comparison_numeric=True, field=1)
    drv.text(y_s)
    drv.key(VK_RETURN)
    drv.present(comparison_numeric=False)


def run_stage1_window_suite(out_root: Path, viewer_exe: Path, cli_exe: Path) -> dict:
    out_root.mkdir(parents=True, exist_ok=True)
    sessions_dir = out_root / "sessions"
    shots_dir = out_root / "screenshots"
    perf_dir = out_root / "performance"
    for d in (sessions_dir, shots_dir, perf_dir):
        d.mkdir(parents=True, exist_ok=True)

    summary = {
        "passed": False,
        "viewer": str(viewer_exe),
        "cli": str(cli_exe),
        "ai_model_calls": 0,
        "formal_history_preserved": False,
        "non_empty_redo_restored": False,
        "clean_close_while_running": False,
        "layouts_verified": [],
        "perf_rounds": [],
        "perf_p95_ms": 0.0,
        "resources": [],
    }

    # --- Session 1: Full blank-stage workflow, I01/I02, comparison, 1440x900 & 960x900, input isolation, redo preservation ---
    s1_dir = sessions_dir / "main_workflow"
    with LiveDriver(viewer_exe, s1_dir, "--assist", "off") as drv:
        drv.resize_client(1440, 900)
        summary["resources"].append({"phase": "startup", **sample_process_resources(drv.proc.pid)})

        # I01: Try comparison on blank stage -> rejected
        t0 = drv.rows()[-1]["wall_ms"]
        drv.key(ord("C"))
        drv.wait("comparison_rejected", since_ms=t0)

        # Create 120x60x10 mm rho=2700 rectangle from blank stage
        drv.create_polygon([(0, 0), (120, 0), (120, 60), (0, 60)], "10", "2700", expect_rev=2)

        # I02: Try comparison on part_only -> rejected
        t1 = drv.rows()[-1]["wall_ms"]
        drv.key(ord("C"))
        drv.wait("comparison_rejected", since_ms=t1)

        # Place first hinge O at (30, 30) -> R03
        drv.place_hinge("30", "30", expect_rev=3)

        # Formal move to (75, 30) -> R04, then Undo -> R05 (establishes non-empty undo AND redo stacks!)
        drv.key(ord("E"))
        drv.present(edit_mode="numeric", field=0)
        drv.text("75")
        drv.key(VK_TAB)
        drv.present(edit_mode="numeric", field=1)
        drv.text("30")
        drv.key(VK_RETURN)
        drv.present(revision=4, edit_mode="idle")
        drv.key(ord("Z"))
        fr_before_cmp = drv.present(revision=5, can_undo=True, can_redo=True)
        require(fr_before_cmp["pivot_mm"] == [30.0, 30.0, 0.0], "undo did not restore O (30,30)")

        # Enter comparison mode (C)
        drv.key(ord("C"))
        fr_cmp = drv.present(comparison_active=True, revision=5, comparison_ai_model_calls=0)
        require(fr_cmp["comparison_task_valid"] is True, "comparison task invalid on open")
        drv.shot(shots_dir / "01_comparison_open_1440x900.png")

        # Input isolation checks: Space, Z, Y must NOT start formal trial or change revision
        drv.key(VK_SPACE)
        drv.key(ord("Z"))
        drv.key(ord("Y"))
        fr_iso = drv.present(comparison_active=True, revision=5, run=0)
        require(fr_iso["can_undo"] is True and fr_iso["can_redo"] is True, "comparison altered undo/redo flags")

        # Mouse click check for A on viewport left area, then refine A=(90,30) & B=(45,30) via numeric entry
        drv.click((360, 420))
        drv.present(comparison_active=True)
        _set_candidate_numeric(drv, "A", "90", "30")
        _set_candidate_numeric(drv, "B", "45", "30")

        # Start isolated comparison (Enter) & wait for all three results
        t_start = drv.rows()[-1]["wall_ms"]
        drv.key(VK_RETURN)
        drv.wait("comparison_start", since_ms=t_start)
        fr_done = drv.wait(
            "present",
            timeout=45,
            since_ms=t_start,
            comparison_active=True,
            comparison_running=False,
            comparison_conclusion="only_a_reverses",
        )
        require(fr_done["revision"] == 5, "comparison changed formal revision")
        require(fr_done["comparison_ai_model_calls"] == 0, "unexpected AI calls")
        drv.shot(shots_dir / "02_comparison_results_1440x900.png")
        summary["layouts_verified"].append("1440x900")

        # Camera orbit during comparison must not change conclusion
        drv.send(WM_RBUTTONDOWN, 2, (320, 420))
        drv.send(WM_MOUSEMOVE, 2, (420, 390))
        drv.send(WM_RBUTTONUP, 0, (420, 390))
        fr_orb = drv.present(comparison_active=True, comparison_conclusion="only_a_reverses")
        require(fr_orb["revision"] == 5, "orbit during comparison changed revision")

        # Verify 960x900 layout cleanly
        drv.resize_client(960, 900)
        fr_960 = drv.present(width=960, height=900, comparison_active=True)
        drv.shot(shots_dir / "03_comparison_results_960x900.png")
        summary["layouts_verified"].append("960x900")
        drv.resize_client(1440, 900)

        # Modify candidate A -> (105, 30) and re-run
        _set_candidate_numeric(drv, "A", "105", "30")
        t_rerun = drv.rows()[-1]["wall_ms"]
        drv.key(VK_RETURN)
        drv.wait("comparison_start", since_ms=t_rerun)
        drv.wait(
            "present",
            timeout=45,
            since_ms=t_rerun,
            comparison_active=True,
            comparison_running=False,
            comparison_conclusion="only_a_reverses",
        )
        summary["resources"].append({"phase": "after_rerun", **sample_process_resources(drv.proc.pid)})

        # Close comparison (Esc) — must NOT close window! Formal revision stays R05, redo restores R06 (75, 30)!
        drv.key(VK_ESCAPE)
        fr_closed = drv.present(comparison_active=False, revision=5, can_undo=True, can_redo=True)
        summary["formal_history_preserved"] = (fr_closed["pivot_mm"] == [30.0, 30.0, 0.0])
        require(summary["formal_history_preserved"], "formal pivot altered after closing comparison")

        drv.key(ord("Y"))
        fr_redo = drv.present(revision=6, comparison_active=False)
        summary["non_empty_redo_restored"] = (fr_redo["pivot_mm"] == [75.0, 30.0, 0.0])
        require(summary["non_empty_redo_restored"], f"redo did not restore (75,30): {fr_redo['pivot_mm']}")

    # Independently recheck the exported comparison bundle from Session 1!
    cmp_bundle = s1_dir / "comparison"
    recheck_res, recheck_ledger = verify_bundle(cmp_bundle, cli_exe, check_hashes=True, verify_half_step_raw=False)
    write_json(out_root / "window-recheck-results.json", recheck_res)
    write_json(out_root / "window-recheck-ledger.json", recheck_ledger)
    require(recheck_res["passed"], f"window exported comparison failed recheck: {recheck_res['first_mismatch']}")

    # --- Session 2: 3-round 60Hz comparison preview latency measurement (>=160 updates, >=120 distinct, P95<=50ms) ---
    s2_dir = sessions_dir / "preview_latency"
    latency_rows_csv = []
    with LiveDriver(viewer_exe, s2_dir, "--assist", "off") as drv:
        drv.resize_client(1440, 900)
        drv.create_polygon([(0, 0), (120, 0), (120, 60), (0, 60)], "10", "2700", expect_rev=2)
        drv.place_hinge("30", "30", expect_rev=3)
        drv.key(ord("C"))
        drv.present(comparison_active=True, comparison_picking=True)

        for rnd in range(1, 4):
            t_rnd = drv.rows()[-1]["wall_ms"]
            y_base = 280 + (rnd - 1) * 140
            targets = [(370 + (i % 55) * 6, y_base + (i // 55) * 40) for i in range(165)]
            for xy in targets:
                drv.move(xy)
                time.sleep(0.017)
            drv.present(comparison_active=True)
            rnd_rows = [r for r in drv.rows() if r["wall_ms"] > t_rnd]
            stats = _measure_comparison_preview_latency(rnd_rows, targets)
            for idx_s, val in enumerate(stats["samples_ms"]):
                latency_rows_csv.append({"round": rnd, "sample_index": idx_s, "latency_ms": val})
            stats_out = {k: v for k, v in stats.items() if k != "samples_ms"}
            stats_out["round"] = rnd
            summary["perf_rounds"].append(stats_out)

    summary["perf_p95_ms"] = max(r["p95_ms"] for r in summary["perf_rounds"])
    with (perf_dir / "latency.csv").open("w", newline="", encoding="utf-8") as fh:
        w = csv.DictWriter(fh, fieldnames=["round", "sample_index", "latency_ms"])
        w.writeheader()
        w.writerows(latency_rows_csv)

    # --- Session 3: Close window cleanly while comparison trials are running ---
    s3_dir = sessions_dir / "close_while_running"
    with LiveDriver(viewer_exe, s3_dir, "--assist", "off") as drv:
        drv.resize_client(1440, 900)
        drv.create_polygon([(0, 0), (120, 0), (120, 60), (0, 60)], "10", "2700", expect_rev=2)
        drv.place_hinge("30", "30", expect_rev=3)
        drv.key(ord("C"))
        drv.present(comparison_active=True)
        _set_candidate_numeric(drv, "A", "90", "30")
        _set_candidate_numeric(drv, "B", "45", "30")
        t_s3 = drv.rows()[-1]["wall_ms"]
        drv.key(VK_RETURN)
        drv.wait("comparison_start", since_ms=t_s3)
        # Immediately exit LiveDriver -> sends WM_CLOSE while comparison worker is running!
    summary["clean_close_while_running"] = True

    summary["passed"] = True
    write_json(out_root / "summary.json", summary)
    write_json(perf_dir / "summary.json", {"perf_rounds": summary["perf_rounds"], "max_p95_ms": summary["perf_p95_ms"]})
    return summary


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="M2.2-AI Stage 1 live native-window verification driver.")
    parser.add_argument("out", type=Path, help="New output evidence directory")
    parser.add_argument("--viewer", type=Path, required=True, help="Path to Genesis.exe")
    parser.add_argument("--cli", type=Path, required=True, help="Path to world_release.exe")
    args = parser.parse_args(argv)
    run_stage1_window_suite(args.out.resolve(), args.viewer.resolve(), args.cli.resolve())
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
