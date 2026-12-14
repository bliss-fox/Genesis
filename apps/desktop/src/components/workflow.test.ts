import test from "node:test";
import assert from "node:assert/strict";
import { driveFraction, checkState, validTargets, modeFor, exactFrame, validRange, mateTransform, tabsFor, splitSources } from "./workflow.ts";

test("each existing inspector tool has a workflow, no duplicate entries", () => {
  const all = Object.values(tabsFor).flat().sort();
  assert.deepEqual(all, ["edit","l2","l3","l4a","l4b","ports","snap","stack","stm"]);
  assert.equal(modeFor("l4a"), "motion");
  assert.equal(modeFor("l4b"), "review");
  assert.equal(modeFor("stack"), "assembly");
});

test("a swept substep must not be displayed at a different main frame", () => {
  const frames = [{ step_index: 12, fraction: 0.75 }, { step_index: 13, fraction: 0.8125 }];
  assert.equal(exactFrame(frames, 0.7708), null);
  assert.equal(exactFrame(frames, 0.75), 12);
  assert.equal(exactFrame(frames, null), null);
  assert.equal(exactFrame([{ step_index: 0, fraction: 0 }], 0), 0);
});

test("a live solve updates the playhead from the driven coordinate, including negative travel", () => {
  const joints = [
    {joint_id:"lead", enabled:true, is_driven:false, joint_type:"revolute"},
    {joint_id:"rail", enabled:true, is_driven:true, joint_type:"prismatic", limit_min:-20, limit_max:80}
  ];
  assert.equal(driveFraction(joints, {lead:180, rail:5}), 0.25);
  assert.equal(driveFraction(joints, {lead:180}), null);
  assert.equal(driveFraction(joints.slice(0,1), {lead:180}), 0.5);
  assert.equal(driveFraction([], {}), null);
});

test("drive travel requires explicit finite limits in order", () => {
  assert.equal(validRange("", "20"), false);
  assert.equal(validRange("0", ""), false);
  assert.equal(validRange("10", "10"), false);
  assert.equal(validRange("100", "40"), false);
  assert.equal(validRange("0", "Infinity"), false);
  assert.equal(validRange("-25", "50.25"), true);
});

test("a preview requires the exact chosen port and both occurrences, no fallback", () => {
  const target = { parent_instance_id: "host", parent_port_uuid: "hole", child_instance_id: "screw-1", child_port_uuid: "axis" };
  const aligned_transform = { translation_mm: [1,2,3], quaternion_xyzw: [0,0,0,1] };
  const c = { ...target, compatible: true, aligned_transform };
  for (const field of Object.keys(target)) {
    assert.equal(mateTransform(target, [{ ...c, [field]: "other" }]), null);
  }
  assert.equal(mateTransform(target, [{ ...c, compatible: false }]), null);
  assert.equal(mateTransform(target, [c]), aligned_transform);
});

test("sample and project occurrences must not be joined by dragging or creating a joint", () => {
  const project = { instances: { p1: {}, p2: {} } };
  assert.ok(splitSources(project, "p1", "example"));
  assert.ok(!splitSources(project, "p1", "p2"));
  assert.ok(!splitSources(null, "a", "b"));
});

test("manual mates only offer visible compatible parent ports in the same source", () => {
  const target = { parent_instance_id: "p2", parent_port_uuid: "hole", child_instance_id: "p1",
    child_port_uuid: "axis", compatible: true, aligned_transform: {} };
  const doc = { instances: { p1: {visible:true}, p2: {visible:true}, p3: {visible:false}, demo: {visible:true} } };
  const project = { instances: {p1:{},p2:{},p3:{}} };
  assert.deepEqual(validTargets(doc, project, "p1", "axis", [target, {...target,compatible:false},
    {...target, parent_instance_id:"p3"}, {...target, parent_instance_id:"demo"},
    {...target, child_port_uuid:"other"}, {...target, aligned_transform:null}]), [target]);
});

test("verification rows distinguish missing required checks, optional checks and stale results", () => {
  const input = {checks:{stale:true, bad:false, unknown:null, fine:true, skipped:null},
    stale_checks: ["l3_static"], required_checks:["unknown"]};
  assert.equal(checkState(input,"stale","l3_static"),"已过期");
  assert.equal(checkState(input,"bad"),"未通过");
  assert.equal(checkState(input,"unknown"),"必检未完成");
  assert.equal(checkState(input,"skipped"),"未执行");
  assert.equal(checkState(input,"fine"),"通过");
});
