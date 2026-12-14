import assert from "node:assert/strict";
import test from "node:test";
import type { NarrowphasePairResult, StaticVerificationReport, SweptVerificationReport } from "../types/engine";
import { describeDrive, groupPairs, insertionAxis, pairMeasure, reviewVerdict, trialIssue } from "./review.ts";

const pair: NarrowphasePairResult = {
  instance_a_id: "left", instance_b_id: "right", status: "interference", is_failure: true,
  interference_volume_mm3: 1.25, outside_whitelist_volume_mm3: 1.25, min_distance_mm: 0,
  witness_point_a_mm: null, witness_point_b_mm: null, whitelist_reason: "", frame_index: 0, fraction: 0,
};
const single: StaticVerificationReport = {
  passed: true, broadphase_candidate_count: 0, interference_count: 0, whitelisted_count: 0,
  touching_count: 0, elapsed_ms: 5, pairs: [],
};
const sweep: SweptVerificationReport = { ...single, drive_joint_id: "rail", frames_checked: 17 };

test("absence of collisions alone cannot certify an unresolved or empty sweep", () => {
  assert.equal(reviewVerdict(null, true), "pending");
  assert.equal(reviewVerdict(sweep, false), "unconfirmed");
  assert.equal(reviewVerdict(sweep, null), "unconfirmed");
  assert.equal(reviewVerdict({ ...sweep, frames_checked: 0 }, true), "unconfirmed");
  assert.equal(reviewVerdict(sweep, true), "clear");
  assert.equal(reviewVerdict(single, null), "clear");
});

test("failures stay visible when convergence is unknown or the report is inconsistent", () => {
  assert.equal(reviewVerdict({ ...sweep, passed: false, interference_count: 1 }, false), "failed");
  assert.equal(reviewVerdict({ ...single, pairs: [pair] }, null), "failed");
  assert.equal(reviewVerdict({ ...single, passed: false }, null), "failed");
});

test("review separates exempt and touching pairs, preserving original selection references", () => {
  const fit: NarrowphasePairResult = { ...pair, is_failure: false, status: "whitelisted_press_fit" };
  const thread: NarrowphasePairResult = { ...fit, status: "whitelisted_thread" };
  const contact: NarrowphasePairResult = { ...fit, status: "touching", interference_volume_mm3: 0 };
  const grouped = groupPairs([contact, fit, pair, thread]);
  assert.deepEqual(grouped.exempt, [fit, thread]);
  assert.deepEqual(grouped.other, [contact]);
  assert.equal(grouped.failures[0], pair);
  assert.equal(grouped.failures[0].frame_index, 0);
  assert.equal(pairMeasure(contact).unit, "mm");
  assert.equal(pairMeasure(pair).unit, "mm³");
  assert.notEqual(Number(pairMeasure({ ...pair, interference_volume_mm3: 0.00001 }).value), 0);
});

test("rotation uses degrees despite the legacy stroke_mm wire field", () => {
  assert.equal(describeDrive("revolute").unit, "°");
  assert.equal(describeDrive("prismatic").unit, "mm");
  assert.equal(describeDrive(undefined).unit, "待确认");
  assert.equal(describeDrive("unknown").unit, "待确认");
});

test("stall depth belongs only to the measured axis and never to the command axis", () => {
  const trace = [
    { z_cmd_mm: -1, z_actual_mm: -1 },
    { z_cmd_mm: 5, z_actual_mm: 2 },
    { z_cmd_mm: 8, z_actual_mm: 1.5 },
  ];
  const actual = insertionAxis(trace, 6, 2, "actual");
  assert.equal(actual.depths[1], 2);
  assert.equal(actual.min, -1);
  assert.equal(actual.stall, 2);
  const command = insertionAxis(trace, 6, 2, "command");
  assert.equal(command.depths[1], 5);
  assert.equal(command.stall, null);
  assert.equal(command.max, 8);
  assert.equal(insertionAxis(trace, 6, null, "actual").stall, null);
});

test("trial parameters reject silent clamping while allowing a press fit", () => {
  const input = { hole_diameter_mm: 14, peg_diameter_mm: 14.003, hole_chamfer_mm: 0,
    peg_chamfer_mm: 0.5, friction_mu: 0.01 };
  assert.equal(trialIssue(input), null);
  assert.match(trialIssue({ ...input, friction_mu: 0 })!, /0.01/);
  assert.match(trialIssue({ ...input, peg_chamfer_mm: -0.2 })!, /倒角/);
  assert.match(trialIssue({ ...input, hole_diameter_mm: 0 })!, /直径/);
});
