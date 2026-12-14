import type { AssemblyDocument, PartInstance, PortDatum, SnapRecommendation, SubAssemblyNode } from "../types/engine";
import { assemblyName, partGroups, type PartGroup } from "./parts.ts";

function demoParts(groups: PartGroup[]) {
  return new Set(groups.filter(g => g.demo).flatMap(g => g.rows.flatMap(row => row.instances)));
}

export function indexAssembly(doc: AssemblyDocument) {
  const subs = doc.subassemblies ?? {};
  const nodes = new Map<string, SubAssemblyNode[]>();
  const children = new Map<string, PartInstance[]>();
  const counts = new Map<string, number>();
  const parentOf = (id?: string | null) => id && subs[id] ? id : "";
  const path = (inst: PartInstance) => {
    const ids = [""];
    for (let key = parentOf(inst.parent_subassembly_id); key; key = parentOf(subs[key].parent_node_id)) {
      if (ids.includes(key)) break;
      ids.splice(1, 0, key);
    }
    if (inst.instancing_group_id) ids.push(ids.at(-1) + "/" + inst.instancing_group_id);
    return ids;
  };
  for (const inst of Object.values(doc.instances)) {
    const key = parentOf(inst.parent_subassembly_id);
    if (!children.has(key)) children.set(key, []);
    children.get(key)!.push(inst);
    for (const id of path(inst)) counts.set(id, (counts.get(id) ?? 0) + 1);
  }
  for (const sub of Object.values(subs)) {
    // Switching to a demo can leave empty folders from an earlier import.
    if (!counts.has(sub.node_id)) continue;
    const key = parentOf(sub.parent_node_id);
    if (!nodes.has(key)) nodes.set(key, []);
    nodes.get(key)!.push(sub);
  }
  const groups = partGroups(doc);
  const examples = demoParts(groups);
  const mixed = examples.size > 0 && groups.some(g => !g.demo);
  return { nodes, children, groups, examples, mixed, counts, path, title: assemblyName(doc) };
}

/** A match on a single occurrence must not change the row's assembly-wide quantity. */
export function searchParts(groups: PartGroup[], search: string): PartGroup[] {
  const query = search.trim().toLowerCase();
  if (!query) return groups;
  const matches = (s: string) => s.toLowerCase().includes(query);
  return groups.map(g => ({
    ...g,
    rows: g.rows.filter(row =>
      [row.name, row.number, row.definitionId].some(matches) ||
      row.instances.some(inst => matches(inst.name) || matches(inst.instance_id))
    ),
  })).filter(group => group.rows.length);
}

type Pair = {
  key: string;
  origin: "demo" | "project";
  current: boolean;
  options: SnapRecommendation[];
};

export function groupRecommendations(
  doc: AssemblyDocument,
  recommendations: SnapRecommendation[],
  selectedId: string | null,
  { currentOnly = false } = {},
) {
  const examples = demoParts(partGroups(doc));
  const pairs = new Map<string, Pair>();
  let crossCount = 0;
  for (const rec of recommendations) {
    const child = doc.instances[rec.child_instance_id];
    const parent = doc.instances[rec.parent_instance_id];
    if (!child || !parent) continue;
    const current = child.instance_id === selectedId || parent.instance_id === selectedId;
    if (currentOnly && !current) continue;
    if (examples.has(child) !== examples.has(parent)) {
      crossCount++;
      continue;
    }
    const key = JSON.stringify([child.instance_id, parent.instance_id]);
    const origin = examples.has(child) ? "demo" : "project";
    if (!pairs.has(key)) pairs.set(key, { key, origin, current, options: [] });
    pairs.get(key)!.options.push(rec);
  }
  // Keep the engine's order within each selection tier and each pair.
  const groups = [...pairs.values()].sort((a, b) => Number(b.current) - Number(a.current));
  return { groups, crossCount };
}

type Projection = {
  id: string;
  source: PartInstance;
  target: PartInstance;
  sourcePort: PortDatum;
  targetPort: PortDatum;
};

export function projectionPairs(doc: AssemblyDocument, selectedId: string | null) {
  const result: Projection[] = [];
  const examples = demoParts(partGroups(doc));
  for (const mate of Object.values(doc.mates)) {
    if (mate.health === "broken") continue;
    const parent = doc.instances[mate.parent_instance_id];
    const child = doc.instances[mate.child_instance_id];
    if (!parent || !child || examples.has(child) !== examples.has(parent)) continue;
    const pp = doc.definitions[parent.definition_id]?.ports.find(p => p.port_uuid === mate.parent_port_uuid);
    const cp = doc.definitions[child.definition_id]?.ports.find(p => p.port_uuid === mate.child_port_uuid);
    if (!pp || !cp || pp.health === "broken" || cp.health === "broken") continue;
    if (cp.pattern && pp.kind === "plane") {
      result.push({ id: mate.mate_id, source: child, sourcePort: cp, target: parent, targetPort: pp });
    } else if (pp.pattern && cp.kind === "plane") {
      result.push({ id: mate.mate_id, source: parent, sourcePort: pp, target: child, targetPort: cp });
    }
  }
  const current = (p: Projection) => Number(p.source.instance_id === selectedId || p.target.instance_id === selectedId);
  return result.sort((a, b) => current(b) - current(a));
}
