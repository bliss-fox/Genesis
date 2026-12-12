import assert from "node:assert/strict";
import test from "node:test";
import type { AssemblyDocument, PartDefinition, PartInstance } from "../types/engine";
import { assemblyName, instanceName, partGroups, partName, projectSubset } from "./parts.ts";

function part(id: string, kind: string, params = {}, name = id): PartDefinition {
  return {
    definition_id: id, name, source: { kind, generator_params: params }, modifiers: [],
  } as PartDefinition;
}

function instance(id: string, definition: string, owner: string | null = null): PartInstance {
  return { instance_id: id, definition_id: definition, name: id, owner_modifier_id: owner } as PartInstance;
}

function scene(name: string, defs: PartDefinition[], instances: PartInstance[]): AssemblyDocument {
  return {
    name,
    definitions: Object.fromEntries(defs.map((d) => [d.definition_id, d])),
    instances: Object.fromEntries(instances.map((i) => [i.instance_id, i])),
  } as AssemblyDocument;
}

test("project occurrences use STEP names and actual instance counts, never inferred BOM fields", () => {
  const plate = part("def-1", "step_file", {}, "A-23");
  const left = { ...instance("Left", "def-1"), instancing_group_id: "xcaf-grp-1" };
  const right = { ...left, instance_id: "Right", visible: false };
  const doc = scene("Production", [plate], [left, right]);
  assert.equal(assemblyName(doc), "Production");
  assert.equal(instanceName(doc, left), "Left");
  assert.equal(partName(plate), "A-23");
  assert.deepEqual(partGroups(doc), [
    { demo: false, category: "加工件", rows: [] },
    { demo: false, category: "标准件", rows: [] },
    { demo: false, category: "待确认", rows: [
      { definitionId: "def-1", name: "A-23", number: "待确认", planned: null, instances: [left, right] },
    ] },
  ]);
});

test("built-in aliases work for exported demo STEP parts and in-memory presets", () => {
  const plate = part("plate", "step_file", { demo_preset: "baseplate" }, "Machined Baseplate 200x140x16");
  const servo = part("motor", "demo_part", { preset: "servo_motor" });
  const motor = instance("Motor", "motor");
  const doc = scene("Actuator Drive Subassembly (M1 Demo)", [plate, servo], [instance("Base", "plate"), motor]);
  assert.equal(assemblyName(doc), "执行器驱动总成");
  assert.equal(partName(plate), "安装底板");
  assert.equal(projectSubset(doc), null);
  assert.equal(instanceName(doc, motor), "伺服电机");
  const groups = partGroups(doc);
  assert.ok(groups.every((group) => group.demo));
  assert.equal(groups[0].rows[0].name, "安装底板");
  assert.equal(groups[1].category, "标准件");
});

test("a project name alone does not turn an assembly into a demo", () => {
  const doc = scene("Actuator Drive Subassembly (M1 Demo)", [], []);
  assert.equal(assemblyName(doc), doc.name);
  assert.deepEqual(partGroups(doc).map((g) => [g.demo, g.category]), [[false, "加工件"], [false, "标准件"]]);
});

test("shared fastener definitions keep project and demo occurrences separate by host", () => {
  const bridge = part("bridge", "step_file", { demo_preset: "gantry_bridge" });
  bridge.modifiers.push({ op_id: "demo-holes" } as PartDefinition["modifiers"][number]);
  const screw = part("screw", "standard_fastener");
  const demoBolts = Array.from({ length: 4 }, (_, i) => instance("m2-" + i, "screw", "demo-holes"));
  demoBolts[0] = Object.assign(instance("m2-0", "screw"), { owner_instance_id: "gantry" });
  const projectBolt = { ...instance("p-1", "screw"), owner_instance_id: "real" };
  const doc = scene("Dual-Rail Ballscrew Gantry (M2 L2/L3 Demo)", [bridge, screw, part("p", "step_file")], [
    instance("gantry", "bridge"), instance("real", "p"), ...demoBolts, projectBolt,
  ]);
  assert.equal(assemblyName(doc), "混合装配");
  const preview = projectSubset(doc)!;
  assert.deepEqual(Object.keys(preview.instances), ["real", "p-1"]);
  assert.equal(Object.keys(doc.instances).length, 7);
  assert.equal(projectSubset(preview), null);
  const groups = partGroups(doc).filter((group) => group.category === "标准件");
  assert.deepEqual(groups.map((g) => [g.demo, g.rows[0].instances]), [[false, [projectBolt]], [true, demoBolts]]);
});
