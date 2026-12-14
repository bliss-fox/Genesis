import assert from "node:assert/strict";
import test from "node:test";
import type { AssemblyDocument, SnapRecommendation } from "../types/engine";
import { groupRecommendations, indexAssembly, projectionPairs, searchParts } from "./assembly.ts";

function scene(): AssemblyDocument {
  const definitions = Object.fromEntries(["demo", "plate", "hub", "bolt"].map(id => [id, {
    definition_id: id,
    name: id,
    source: { kind: id === "bolt" ? "standard_fastener" : "step_file", generator_params: id === "demo" ? {demo_preset: "baseplate"} : {} },
    modifiers: id === "demo" ? [{ op_id: "holes" }] : [],
    ports: [{ port_uuid: id, kind: "plane", pattern: id === "hub" ? { count: 4 } : null }],
  }]));
  const instances = Object.fromEntries(["demo", "a", "b", "hub", "d-bolt", "p-bolt"].map(id => [id, {
    instance_id: id, name: id, definition_id: id.endsWith("bolt") ? "bolt" : ["a", "b"].includes(id) ? "plate" : id,
    visible: id !== "b", owner_modifier_id: id === "d-bolt" ? "holes" : null,
    parent_subassembly_id: ["a", "b"].includes(id) ? "sub" : null,
    instancing_group_id: ["a", "b"].includes(id) ? "xcaf" : null,
  }]));
  return { definitions, instances, mates: {}, name: "STEP", subassemblies: {
    root: { node_id: "root", parent_node_id: null },
    sub: { node_id: "sub", parent_node_id: "root" },
    empty: { node_id: "empty", parent_node_id: null },
  } } as AssemblyDocument;
}

function pair(child: string, parent: string, port = "hub") {
  return { child_instance_id: child, parent_instance_id: parent, child_port_uuid: port, parent_port_uuid: "plate" } as SnapRecommendation;
}

test("recommendations prefer the selected part and preserve interface order within each pair", () => {
  const input = [pair("hub", "a"), pair("hub", "b"), pair("hub", "b", "alternate"), pair("b", "hub")];
  const result = groupRecommendations(scene(), input, "b");
  assert.deepEqual(result.groups.map(group => group.options), [[input[1], input[2]], [input[3]], [input[0]]]);
  assert.deepEqual(groupRecommendations(scene(), input, "b", { currentOnly: true }).groups.length, 2);
  assert.equal(input[0].parent_instance_id, "a");
});

test("mixed scenes count excluded cross-origin pairs, including generated demo fasteners", () => {
  const input = [pair("hub", "demo"), pair("hub", "d-bolt"), pair("hub", "p-bolt"), pair("d-bolt", "demo"), pair("missing", "a")];
  const result = groupRecommendations(scene(), input, "hub");
  assert.equal(result.crossCount, 2);
  assert.deepEqual(result.groups.map(group => group.origin), ["project", "demo"]);
  assert.deepEqual(result.groups.map(group => group.options[0]), [input[2], input[3]]);
  const current = groupRecommendations(scene(), input, "hub", { currentOnly: true });
  assert.equal(current.groups.length, 1);
  assert.equal(current.crossCount, 2);
});

test("nested selection reveals its path and searches hidden instances without changing quantities", () => {
  const doc = scene();
  const index = indexAssembly(doc);
  assert.equal(index.counts.get("root"), 2);
  assert.equal(index.counts.has("empty"), false);
  assert.deepEqual(index.path(doc.instances.b), ["", "root", "sub", "sub/xcaf"]);
  const result = searchParts(index.groups, "plate");
  assert.equal(result.length, 1);
  assert.equal(result[0].rows[0].instances.length, 2);
  assert.equal(result[0].rows[0].planned, null);
  assert.equal(result[0].rows[0].number, "待确认");
  assert.equal(searchParts(index.groups, "P-BOLT")[0].demo, false);
  assert.equal(searchParts(index.groups, "nonexistent").length, 0);
});

test("projection chooses a valid mating pair for the current part, with reverse direction supported", () => {
  const doc = scene();
  doc.mates = {
    first: { ...pair("hub", "a"), mate_id: "first", health: "valid" },
    reverse: { ...pair("b", "hub", "plate"), parent_port_uuid: "hub", mate_id: "reverse", health: "valid" },
    broken: { ...pair("hub", "b"), mate_id: "broken", health: "broken" },
  } as AssemblyDocument["mates"];
  const candidates = projectionPairs(doc, "b");
  assert.deepEqual(candidates.map(p => p.id), ["reverse", "first"]);
  assert.equal(candidates[0].source.instance_id, "hub");
  assert.equal(candidates[0].target.instance_id, "b");
});

test("a legacy cross-origin mate cannot project a project hole pattern onto a demonstration part", () => {
  const doc = scene();
  doc.mates = {
    cross: { ...pair("hub", "demo"), parent_port_uuid: "demo", mate_id: "cross", health: "valid" },
  } as AssemblyDocument["mates"];
  assert.deepEqual(projectionPairs(doc, "hub"), []);
});
