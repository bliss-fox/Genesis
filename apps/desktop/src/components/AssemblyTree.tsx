import { useMemo, useState, type ReactNode } from "react";
import {
  Boxes, ChevronDown, ChevronRight, CircleDot, Eye, EyeOff, FlipHorizontal2, Folder,
  Layers3, Link2, LockKeyhole, PanelLeftClose, RotateCw, Search, TriangleAlert, X,
} from "lucide-react";
import type { AssemblyDocument, PartInstance, SubAssemblyNode } from "../types/engine";
import { PartIcon, Tool } from "./Controls";
import { assemblyName, instanceName, partGroups, type PartGroup } from "./parts";
import { portLabel } from "./portLabel";

interface AssemblyTreeProps {
  doc: AssemblyDocument | null;
  selectedInstanceId: string | null;
  selectedPortUuid: string | null;
  onSelectInstance: (instanceId: string) => void;
  onSelectPort: (instanceId: string, portUuid: string) => void;
  onFlipMate: (mateId: string) => void;
  onRotateMate: (mateId: string) => void;
  onVisibility: (instance: PartInstance) => void;
  onClose: () => void;
  busy: boolean;
}

function PartsList({ groups, query, onSelect }: {
  groups: PartGroup[]; query: string; onSelect: (id: string) => void;
}) {
  return <div className="parts-list">
    {groups.map(({ demo, category, rows }, i) => <section key={i}>
      {(!i || groups[i - 1].demo !== demo) && <div className="list-heading">
        {demo ? "示例零件" : "项目零件"}
        <div>计划量待 BOM 确认，实例数含隐藏零件。</div>
      </div>}
      <div className="group-title">{category}
        <small>{rows.length} 种 · {rows.reduce((n, row) => n + row.instances.length, 0)} 件</small>
      </div>
      {rows.length > 0 && <div className="parts-row muted"><span>名称 / 编号</span><span>计划</span><span>实例</span></div>}
      {rows.filter(row => [row.name, row.number, row.definitionId, ...row.instances.map(i => i.name)]
        .some(v => v.toLowerCase().includes(query))).map(row =>
        <button className="parts-row" key={row.definitionId} onClick={() => onSelect(row.instances[0].instance_id)}>
          <span>{row.name}<small>{row.number}</small></span><span>{row.planned ?? "待确认"}</span><b>{row.instances.length}</b>
        </button>)}
    </section>)}
  </div>;
}

function indexScene(doc: AssemblyDocument) {
  const subs = doc.subassemblies ?? {};
  const nodes = new Map<string, SubAssemblyNode[]>();
  const children = new Map<string, PartInstance[]>();
  // The kernel may retain empty folders from an earlier import after a demo switch.
  const occupied = new Set<string>();
  for (const inst of Object.values(doc.instances)) {
    let parent = inst.parent_subassembly_id;
    while (parent && subs[parent] && !occupied.has(parent)) {
      occupied.add(parent);
      parent = subs[parent].parent_node_id;
    }
  }
  for (const sub of Object.values(subs)) {
    if (!occupied.has(sub.node_id)) continue;
    const key = sub.parent_node_id && subs[sub.parent_node_id] ? sub.parent_node_id : "";
    if (!nodes.has(key)) nodes.set(key, []);
    nodes.get(key)!.push(sub);
  }
  for (const inst of Object.values(doc.instances)) {
    const key = inst.parent_subassembly_id && subs[inst.parent_subassembly_id] ? inst.parent_subassembly_id : "";
    if (!children.has(key)) children.set(key, []);
    children.get(key)!.push(inst);
  }
  const groups = partGroups(doc);
  const examples = new Set(groups.filter(g => g.demo).flatMap(g => g.rows.flatMap(row => row.instances)));
  const mixed = examples.size > 0 && groups.some(g => !g.demo);
  return { nodes, children, groups, examples, mixed, title: assemblyName(doc) };
}

export function AssemblyTree(p: AssemblyTreeProps) {
  const { doc, selectedInstanceId, selectedPortUuid } = p;
  const [list, setList] = useState(false);
  const [search, setSearch] = useState("");
  const [expanded, setExpanded] = useState<Record<string, boolean>>({});
  const scene = useMemo(() => doc && indexScene(doc), [doc]);
  const query = search.trim().toLowerCase();
  const select = (id: string) => {
    p.onSelectInstance(id);
    setList(false);
    setSearch("");
  };
  const toggle = (id: string, value: boolean) => setExpanded(prev => ({ ...prev, [id]: !value }));
  const selected = doc && selectedInstanceId ? doc.instances[selectedInstanceId] : null;
  const definition = doc && selected && doc.definitions[selected.definition_id];
  const mates = Object.values(doc?.mates ?? {});
  const renderPart = (inst: PartInstance) => {
    if (!doc) return null;
    const def = doc.definitions[inst.definition_id];
    const id = inst.instance_id;
    const active = selectedInstanceId === id;
    const name = instanceName(doc, inst);
    const open = expanded[id] ?? (active && def.ports.length <= 5);
    return <div key={id}>
      <div className={"tree-row" + (active ? " active" : "") + (inst.visible ? "" : " hidden-part")}>
        {def.ports.length ? <button className="twist" aria-expanded={open} aria-label={name + "的接口"}
          onClick={() => toggle(id, open)}>{open ? <ChevronDown/> : <ChevronRight/>}</button> : <span className="twist"/>}
        <button className="part-name" title={inst.name + " · " + id} onClick={() => select(id)} aria-pressed={active}>
          <PartIcon color={def.color_hex}/><span className="truncate">{name}</span>
          {scene?.mixed && scene.examples.has(inst) && <span className="demo-label">示例</span>}
          {inst.fixed && <LockKeyhole size={13} aria-label="固定"/>}
          {!!def.modifiers.length && <span className="count" title="修饰操作">{def.modifiers.length}</span>}
        </button>
        <Tool label={(inst.visible ? "隐藏" : "显示") + name + "（改变装配可见性并更新校核状态）"}
          icon={inst.visible ? Eye : EyeOff} disabled={p.busy} onClick={() => p.onVisibility(inst)}/>
      </div>
      {def.hot_reload_warnings.map((warning, i) => <div className="warning" key={i}><TriangleAlert size={14}/>{warning}</div>)}
      {open && !!def.ports.length && <div className="tree-branch">
        {def.ports.map(port => <button key={port.port_uuid} className={"tree-port " + port.health}
          aria-pressed={active && port.port_uuid === selectedPortUuid}
          title={[port.name, port.interface_type, port.health_note].filter(Boolean).join(" · ")}
          onClick={() => p.onSelectPort(id, port.port_uuid)}>
          <CircleDot size={13}/><span className="truncate">{portLabel(def, port)}</span>
        </button>)}
      </div>}
    </div>;
  };

  const branch = (id: string, name: string, content: () => ReactNode, count?: number, grouped = false) => {
    const open = expanded[id] ?? !grouped;
    const Icon = grouped ? Layers3 : id ? Folder : Boxes;
    return <div key={id}>
      <button className="tree-row tree-folder" aria-expanded={open} onClick={() => toggle(id, open)}>
        {open ? <ChevronDown size={15}/> : <ChevronRight size={15}/>}<Icon size={18}/>
        <span className="truncate" title={name}>{name}</span>{count != null && <span className="count">{count}</span>}
      </button>
      {open && <div className="tree-branch">{content()}</div>}
    </div>;
  };
  const subtree = (key: string): ReactNode => {
    const grouped = new Map<string, PartInstance[]>();
    const parts = scene?.children.get(key) ?? [];
    for (const inst of parts) {
      const group = inst.instancing_group_id;
      if (!group) continue;
      if (!grouped.has(group)) grouped.set(group, []);
      grouped.get(group)!.push(inst);
    }
    return <>
      {scene?.nodes.get(key)?.map(sub => branch(sub.node_id, sub.name, () => subtree(sub.node_id)))}
      {parts.filter(inst => !inst.instancing_group_id).map(renderPart)}
      {Array.from(grouped, ([id, items]) => branch(key + "/" + id,
        doc!.definitions[items[0].definition_id].name, () => items.map(renderPart), items.length, true))}
    </>;
  };
  const matches = doc && query ? Object.values(doc.instances).filter(inst =>
    [inst.name, instanceName(doc, inst), inst.instance_id, inst.definition_id].some(v => v.toLowerCase().includes(query))) : [];
  return <aside className="side-panel left" aria-label="装配侧栏">
    <div className="panel-header">
      <button aria-pressed={!list} onClick={() => setList(false)}>装配树</button>
      <button aria-pressed={list} onClick={() => setList(true)}>零件清单</button>
      <div className="grow"/><Tool label="收起装配侧栏" icon={PanelLeftClose} onClick={p.onClose} />
    </div>
    <label className="search"><Search size={16}/><input placeholder="搜索零件名称或编号" aria-label="搜索零件" value={search}
      onKeyDown={e => { if (e.key === "Escape") setSearch(""); }} onChange={e => setSearch(e.target.value)}/>
      {search && <Tool label="清除搜索" icon={X} onClick={() => setSearch("")}/>}
    </label>
    <div className="tree-scroll">
      {!doc || !scene ? <div className="empty-state">等待装配数据</div> :
        list ? <PartsList groups={scene.groups} query={query} onSelect={select}/> :
        query ? matches.length ? matches.map(renderPart) : <div className="empty-state">未找到匹配零件</div> :
        <>
          {branch("", scene.title, () => subtree(""), Object.keys(doc.instances).length)}
          <details open className="mates">
            <summary><Link2 size={16}/>配合关系<span className="count">{mates.length}</span><ChevronDown size={15}/></summary>
            {!mates.length && <span className="muted">尚未建立配合</span>}
            {mates.map(m => {
              const label = (id: string) => doc.instances[id] ? instanceName(doc, doc.instances[id]) : id;
              return <div className="mate" key={m.mate_id} title={m.health_note || m.mate_kind}>
                <div><b>{label(m.child_instance_id)} → {label(m.parent_instance_id)}</b>
                  <small className={m.health === "valid" ? "muted" : "warning"}>{{ valid: "有效", broken: "失效", warning: "警告" }[m.health]} · {m.step_rotation_deg}° {m.flipped && "· 已翻转"}</small>
                </div>
                <Tool icon={FlipHorizontal2} disabled={p.busy} label="翻转配合 (F)" onClick={() => p.onFlipMate(m.mate_id)} />
                <Tool icon={RotateCw} disabled={p.busy} label="旋转 90° (R)" onClick={() => p.onRotateMate(m.mate_id)} />
              </div>;
            })}
          </details>
        </>}
    </div>
    {!list && definition && selected && doc && <details className="part-info" open>
      <summary>零件属性<ChevronDown size={16}/></summary>
      <div className="part-id" title={selected.name}>
        <PartIcon size={21} color={definition.color_hex}/>
        <b className="truncate">{instanceName(doc, selected)}</b>
        {selected.fixed && <span className="chip">已固定</span>}
      </div>
      <dl>
        <dt>材质</dt><dd>{definition.material_name || "待确认"}</dd>
        <dt>体积</dt><dd>{(definition.geometry_cache.volume_mm3 / 1000).toLocaleString("zh-CN", { maximumFractionDigits: 3 })} cm³</dd>
        <dt>拓扑</dt><dd>{definition.geometry_cache.face_count} 面 · {definition.geometry_cache.edge_count} 边</dd>
        <dt>装配接口</dt><dd>{definition.ports.length} 个</dd>
      </dl>
    </details>}
  </aside>;
}
