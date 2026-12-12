import React, { useState } from "react";
import { Anchor, ChevronDown, ChevronRight, FlipHorizontal2, FolderTree, Layers, Link2, Lock, RotateCw } from "lucide-react";
import type { AssemblyDocument, PartInstance, SubAssemblyNode } from "../types/engine";

interface AssemblyTreeProps {
  doc: AssemblyDocument | null;
  selectedInstanceId: string | null;
  selectedPortUuid: string | null;
  onSelectInstance: (instanceId: string) => void;
  onSelectPort: (instanceId: string, portUuid: string) => void;
  onFlipMate: (mateId: string) => void;
  onRotateMate: (mateId: string) => void;
}

export const AssemblyTree: React.FC<AssemblyTreeProps> = ({
  doc,
  selectedInstanceId,
  selectedPortUuid,
  onSelectInstance,
  onSelectPort,
  onFlipMate,
  onRotateMate,
}) => {
  const [collapsedSubs, setCollapsedSubs] = useState<Record<string, boolean>>({});

  if (!doc) {
    return (
      <aside className="side-panel">
        <div className="panel-header">Assembly Tree</div>
        <div className="panel-scroll muted">Waiting for local microkernel...</div>
      </aside>
    );
  }

  const subassemblies = doc.subassemblies ?? {};
  const standalone: PartInstance[] = [];
  const instancedCounts = new Map<string, { label: string; count: number; defId: string }>();

  for (const inst of Object.values(doc.instances)) {
    if (inst.instancing_group_id) {
      const existing = instancedCounts.get(inst.instancing_group_id);
      if (existing) existing.count += 1;
      else {
        const defn = doc.definitions[inst.definition_id];
        instancedCounts.set(inst.instancing_group_id, {
          label: defn?.name || inst.name,
          count: 1,
          defId: inst.definition_id,
        });
      }
    } else {
      standalone.push(inst);
    }
  }

  const subChildren = new Map<string | null, SubAssemblyNode[]>();
  for (const sub of Object.values(subassemblies)) {
    const parentKey = sub.parent_node_id && subassemblies[sub.parent_node_id] ? sub.parent_node_id : null;
    const list = subChildren.get(parentKey) ?? [];
    list.push(sub);
    subChildren.set(parentKey, list);
  }

  const instBySub = new Map<string | null, PartInstance[]>();
  for (const inst of standalone) {
    const subKey =
      inst.parent_subassembly_id && subassemblies[inst.parent_subassembly_id]
        ? inst.parent_subassembly_id
        : null;
    const list = instBySub.get(subKey) ?? [];
    list.push(inst);
    instBySub.set(subKey, list);
  }

  const toggleSub = (nodeId: string) =>
    setCollapsedSubs((prev) => ({ ...prev, [nodeId]: !prev[nodeId] }));

  const renderInstanceCard = (inst: PartInstance) => {
    const defn = doc.definitions[inst.definition_id];
    if (!defn) return null;
    const active = inst.instance_id === selectedInstanceId;
    return (
      <div
        key={inst.instance_id}
        className={`card ${active ? "card-active" : ""}`}
        onClick={() => onSelectInstance(inst.instance_id)}
        style={{ cursor: "pointer" }}
      >
        <div className="card-title">
          <span style={{ display: "flex", alignItems: "center", gap: 6, minWidth: 0 }}>
            <span
              style={{
                width: 9,
                height: 9,
                borderRadius: 2,
                background: defn.color_hex,
                flexShrink: 0,
              }}
            />
            <span style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
              {inst.name}
            </span>
          </span>
          {inst.fixed && (
            <span className="chip">
              <Lock size={9} /> FIX
            </span>
          )}
        </div>

        <div className="muted mono" style={{ display: "flex", justifyContent: "space-between" }}>
          <span>
            {defn.geometry_cache.face_count}F / {defn.geometry_cache.edge_count}E ·{" "}
            {(defn.geometry_cache.volume_mm3 / 1000).toFixed(1)} cm³
          </span>
          {defn.modifiers.length > 0 && (
            <span style={{ color: "#38bdf8" }}>{defn.modifiers.length} mod</span>
          )}
        </div>

        {defn.hot_reload_warnings.length > 0 && (
          <div className="chip chip-warn" style={{ borderRadius: 4, whiteSpace: "normal" }}>
            ⚠ {defn.hot_reload_warnings[0]}
          </div>
        )}

        <div style={{ display: "flex", flexDirection: "column", gap: 3 }}>
          {defn.ports.map((p) => (
            <div
              key={p.port_uuid}
              className={`port-row ${selectedPortUuid === p.port_uuid && active ? "selected" : ""}`}
              onClick={(ev) => {
                ev.stopPropagation();
                onSelectPort(inst.instance_id, p.port_uuid);
              }}
            >
              <span style={{ display: "flex", alignItems: "center", gap: 5, overflow: "hidden" }}>
                <Anchor size={10} color={p.health === "broken" ? "#f87171" : "#38bdf8"} />
                <span style={{ overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                  {p.name}
                </span>
              </span>
              <span
                className={`chip ${
                  p.health === "broken" ? "chip-err" : p.health === "evolved" ? "chip-ok" : ""
                }`}
              >
                {p.interface_type}
              </span>
            </div>
          ))}
        </div>
      </div>
    );
  };

  const renderSubTree = (parentKey: string | null, depth: number): React.ReactNode => {
    const subs = subChildren.get(parentKey) ?? [];
    return subs.map((sub) => {
      const isCollapsed = !!collapsedSubs[sub.node_id];
      const directParts = instBySub.get(sub.node_id) ?? [];
      const childSubs = subChildren.get(sub.node_id) ?? [];
      return (
        <div
          key={sub.node_id}
          style={{
            marginLeft: depth > 0 ? 10 : 0,
            paddingLeft: depth > 0 ? 6 : 0,
            borderLeft: depth > 0 ? "1px solid rgba(148,163,184,0.22)" : undefined,
            marginBottom: 6,
          }}
        >
          <div
            className="port-row"
            onClick={() => toggleSub(sub.node_id)}
            style={{ cursor: "pointer", marginBottom: 4, background: "rgba(56,189,248,0.08)" }}
          >
            <span style={{ display: "flex", alignItems: "center", gap: 5, overflow: "hidden" }}>
              {isCollapsed ? <ChevronRight size={12} /> : <ChevronDown size={12} />}
              <FolderTree size={11} color="#38bdf8" />
              <span style={{ fontWeight: 600, overflow: "hidden", textOverflow: "ellipsis", whiteSpace: "nowrap" }}>
                {sub.name}
              </span>
            </span>
            <span className="chip">{directParts.length}P{childSubs.length > 0 ? `/${childSubs.length}S` : ""}</span>
          </div>
          {!isCollapsed && (
            <div style={{ display: "flex", flexDirection: "column", gap: 6 }}>
              {renderSubTree(sub.node_id, depth + 1)}
              {directParts.map((inst) => renderInstanceCard(inst))}
            </div>
          )}
        </div>
      );
    });
  };

  const mates = Object.values(doc.mates);
  const rootParts = instBySub.get(null) ?? [];

  return (
    <aside className="side-panel">
      <div className="panel-header">
        <span>Assembly Scene Graph (L0)</span>
        <span className="mono">rev {doc.revision}</span>
      </div>

      <div className="panel-scroll">
        {renderSubTree(null, 0)}
        {rootParts.map((inst) => renderInstanceCard(inst))}

        {instancedCounts.size > 0 && (
          <div className="card">
            <div className="card-title">
              <span style={{ display: "flex", alignItems: "center", gap: 5 }}>
                <Layers size={12} color="#34d399" /> Hardware Instanced Fasteners
              </span>
              <span className="chip chip-ok">GPU InstancedMesh</span>
            </div>
            {Array.from(instancedCounts.entries()).map(([gid, info]) => (
              <div key={gid} className="port-row" style={{ cursor: "default" }}>
                <span>{info.label}</span>
                <span className="chip chip-accent">×{info.count}</span>
              </div>
            ))}
          </div>
        )}

        <div className="card">
          <div className="card-title">
            <span style={{ display: "flex", alignItems: "center", gap: 5 }}>
              <Link2 size={12} color="#38bdf8" /> Active Mates (Port UUID Bound)
            </span>
            <span className="mono">{mates.length}</span>
          </div>
          {mates.length === 0 ? (
            <div className="muted">No mates yet. Use Snap Mate tab or click a recommendation.</div>
          ) : (
            mates.map((m) => (
              <div key={m.mate_id} className="port-row" style={{ flexDirection: "column", alignItems: "stretch" }}>
                <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center" }}>
                  <span className="mono" style={{ fontSize: 10.5 }}>
                    {m.child_instance_id} → {m.parent_instance_id}
                  </span>
                  <span className={`chip ${m.health === "valid" ? "chip-ok" : "chip-err"}`}>
                    {m.health}
                  </span>
                </div>
                <div style={{ display: "flex", justifyContent: "space-between", alignItems: "center", marginTop: 4 }}>
                  <span className="muted mono">
                    {m.mate_kind} · {m.step_rotation_deg}° {m.flipped ? "· FLIP" : ""}
                  </span>
                  <div style={{ display: "flex", gap: 4 }}>
                    <button
                      className="btn btn-xs"
                      onClick={() => onFlipMate(m.mate_id)}
                      title="Flip mate normal (F)"
                    >
                      <FlipHorizontal2 size={10} /> F
                    </button>
                    <button
                      className="btn btn-xs"
                      onClick={() => onRotateMate(m.mate_id)}
                      title="Step-rotate 90° (R)"
                    >
                      <RotateCw size={10} /> R
                    </button>
                  </div>
                </div>
              </div>
            ))
          )}
        </div>
      </div>
    </aside>
  );
};
