import type { AssemblyDocument, PartDefinition, PartInstance } from "../types/engine";

export interface PartGroup {
  demo: boolean;
  category: string;
  rows: {
    name: string;
    number: string;
    definitionId: string;
    instances: PartInstance[];
    planned: number | null;
  }[];
}

const demoNames: Record<string, string> = {
  baseplate: "安装底板",
  servo_motor: "伺服电机",
  bearing_housing: "轴承座",
  drive_shaft: "传动轴",
  gantry_base: "双导轨底座",
  gantry_bridge: "移动横梁",
  gantry_ballscrew: "滚珠丝杠",
  gantry_motor_pulley: "主动同步带轮",
  gantry_obstacle: "行程障碍支架",
};

function demoPreset(def: PartDefinition): string | null {
  const { kind, generator_params: params } = def.source;
  if (kind === "demo_part") return String(params.preset ?? "");
  return typeof params.demo_preset === "string" ? params.demo_preset : null;
}

export function partName(def: PartDefinition): string {
  const preset = demoPreset(def);
  return preset ? demoNames[preset] ?? def.name : def.name;
}

export function instanceName(doc: AssemblyDocument, inst: PartInstance): string {
  const def = doc.definitions[inst.definition_id];
  return def && demoPreset(def) !== null ? partName(def) : inst.name;
}

export function assemblyName(doc: AssemblyDocument): string {
  if (projectSubset(doc)) return "混合装配";
  const hasPreset = (id: string) => Object.values(doc.definitions).some((def) => demoPreset(def) === id);
  if (doc.name === "Actuator Drive Subassembly (M1 Demo)" && hasPreset("baseplate")) return "执行器驱动总成";
  if (doc.name === "Dual-Rail Ballscrew Gantry (M2 L2/L3 Demo)" && hasPreset("gantry_bridge")) return "双导轨龙门机构";
  return doc.name;
}

export function partGroups(doc: AssemblyDocument): PartGroup[] {
  const demoOps = new Set<string>();
  for (const def of Object.values(doc.definitions)) {
    if (demoPreset(def) !== null) def.modifiers.forEach((op) => demoOps.add(op.op_id));
  }

  type Row = PartGroup["rows"][number];
  const project = new Map<string, Row>();
  const example = new Map<string, Row>();
  for (const inst of Object.values(doc.instances)) {
    const def = doc.definitions[inst.definition_id];
    // Generated fasteners can share a definition across project and example hosts.
    const host = "owner_instance_id" in inst && typeof inst.owner_instance_id === "string"
      ? doc.instances[inst.owner_instance_id] : null;
    const demo = demoPreset(def) !== null || (host
      ? demoPreset(doc.definitions[host.definition_id]) !== null
      : demoOps.has(inst.owner_modifier_id ?? ""));
    const rows = demo ? example : project;
    let row = rows.get(def.definition_id);
    if (!row) {
      // The scene protocol has no versioned BOM numbers or planned quantities.
      row = { name: partName(def), number: "待确认", definitionId: def.definition_id, instances: [], planned: null };
      rows.set(def.definition_id, row);
    }
    row.instances.push(inst);
  }

  function classify(rows: Map<string, Row>, demo: boolean) {
    const machined: PartGroup = { demo, category: "加工件", rows: [] };
    const standard: PartGroup = { demo, category: "标准件", rows: [] };
    const unknown: PartGroup = { demo, category: "待确认", rows: [] };
    for (const row of rows.values()) {
      const def = doc.definitions[row.definitionId];
      if (def.source.kind === "standard_fastener") standard.rows.push(row);
      else if (demoPreset(def) === "baseplate") machined.rows.push(row);
      else unknown.rows.push(row);
    }
    return unknown.rows.length ? [machined, standard, unknown] : [machined, standard];
  }
  if (!example.size) return classify(project, false);
  if (!project.size) return classify(example, true);
  return [...classify(project, false), ...classify(example, true)];
}

/** Geometry for a read-only preview of a mixed scene. Never submit this subset to the kernel. */
export function projectSubset(doc: AssemblyDocument): AssemblyDocument | null {
  const groups = partGroups(doc);
  if (!groups.some(g => g.demo) || !groups.some(g => !g.demo)) return null;
  const rows = groups.filter(g => !g.demo).flatMap(g => g.rows);
  const parts = new Set(rows.flatMap(row => row.instances));
  return {
    ...doc,
    name: "项目预览",
    instances: Object.fromEntries(Object.entries(doc.instances).filter(([, instance]) => parts.has(instance))),
    definitions: Object.fromEntries(rows.map(row => [row.definitionId, doc.definitions[row.definitionId]])),
    mates: {}, couplings: {}, kinematic_joints: {}, interference_whitelist: [],
  };
}
