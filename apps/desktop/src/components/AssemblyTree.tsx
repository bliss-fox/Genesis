import { useEffect, useMemo, useRef, useState, type ReactNode } from "react";
import {
  Boxes, ChevronDown, ChevronRight, CircleDot, Eye, EyeOff, FlipHorizontal2, Focus, Folder,
  Layers3, Link2, LockKeyhole, PanelLeftClose, RotateCw, Search, TriangleAlert, X,
} from "lucide-react";
import type { AssemblyDocument, PartInstance } from "../types/engine";
import { PartIcon, Tool } from "./Controls";
import { instanceName, type PartGroup } from "./parts";
import { indexAssembly, searchParts } from "./assembly";
import "./assembly.css";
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
  onFocusInstances?: (ids: string[]) => void;
  busy: boolean;
}

function PartsList({ groups, query, selectedId, onSelect }: {
  groups: PartGroup[]; query: string; selectedId: string | null; onSelect: (id: string) => void;
}) {
  const matches = searchParts(groups, query);
  if (!matches.length) return <div className="empty-state">未找到匹配零件</div>;
  return <div className="asm-list">
    <p className="muted">计划量待项目 BOM 确认，实例数含隐藏零件。</p>
    {matches.map(({ demo, category, rows }, i) => (
      <section key={String(demo) + category}>
        {(!i || matches[i - 1].demo !== demo) && <div className="asm-origin">
          <Boxes size={15} />{demo ? "示例零件" : "项目零件"}
        </div>}
        <div className="asm-list-group">
          {category}
          <small>{query && "匹配 "}{rows.length} 种 · {rows.reduce((sum, row) => sum + row.instances.length, 0)} 件</small>
        </div>
        {!!rows.length && <div className="asm-list-row muted">
          <span>名称 / 编号</span><span>计划</span><span>实例</span>
        </div>}
        {rows.map(row => {
          const active = row.instances.some(inst => inst.instance_id === selectedId);
          const isGroup = row.instances.length > 1;
          const cells = <>
            <span><b>{row.name}</b><small>编号 {row.number}</small></span>
            <span>{row.planned ?? "待确认"}</span>
            <b>{row.instances.length}{isGroup && <ChevronDown size={13}/>}</b>
          </>;
          return isGroup ? (
            <details className="asm-occurrences" key={row.definitionId}>
              <summary className="asm-list-row" data-current={active} title="展开并选择实例">{cells}</summary>
              {row.instances.map((inst, index) => (
                <button key={inst.instance_id} className="asm-occurrence" aria-pressed={inst.instance_id === selectedId}
                  title={inst.name + " · " + inst.instance_id} onClick={() => onSelect(inst.instance_id)}>
                  <span className="mono">{index + 1}</span>
                  <span className="truncate">{inst.name}</span>
                  {!inst.visible && <EyeOff size={14} aria-label="已隐藏" />}
                </button>
              ))}
            </details>
          ) : (
            <button className="asm-list-row" key={row.definitionId} data-current={active}
              title={row.name + " · " + row.instances[0].instance_id} onClick={() => onSelect(row.instances[0].instance_id)}>
              {cells}
            </button>
          );
        })}
      </section>
    ))}
  </div>;
}

export function AssemblyTree(p: AssemblyTreeProps) {
  const { doc, selectedInstanceId, selectedPortUuid } = p;
  const [list, setList] = useState(false);
  const [search, setSearch] = useState("");
  const [expanded, setExpanded] = useState<Record<string, boolean>>({});
  const scene = useMemo(() => doc && indexAssembly(doc), [doc]);
  const activeRow = useRef<HTMLDivElement>(null);
  const activePort = useRef<HTMLButtonElement>(null);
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

  // Reveal nested instances picked in the viewport or from the parts list.
  useEffect(() => {
    if (query || list || !selected || !scene) return;
    const path = scene.path(selected);
    setExpanded(prev => {
      const keys = path.filter(id => prev[id] === false || (id.includes("/") && !prev[id]));
      if (selectedPortUuid && !prev[selected.instance_id]) keys.push(selected.instance_id);
      return keys.length ? { ...prev, ...Object.fromEntries(keys.map(key => [key, true])) } : prev;
    });
    const frame = requestAnimationFrame(() => (activePort.current ?? activeRow.current)?.scrollIntoView({ block: "nearest" }));
    return () => cancelAnimationFrame(frame);
  }, [query, list, scene, selected, selectedPortUuid]);

  const selectedGroup = selected && scene?.groups.find(group =>
    group.rows.some(row => row.instances.includes(selected)));
  const selectedRow = selected && selectedGroup?.rows.find(row => row.instances.includes(selected));
  const focus = p.onFocusInstances;
  const renderPart = (inst: PartInstance) => {
    if (!doc) return null;
    const def = doc.definitions[inst.definition_id];
    const id = inst.instance_id;
    const active = selectedInstanceId === id;
    const name = instanceName(doc, inst);
    const open = expanded[id] ?? (active && (!!selectedPortUuid || def.ports.length <= 5));
    return <div key={id}>
      <div ref={active ? activeRow : null} className={"tree-row" + (active ? " active" : "") + (inst.visible ? "" : " hidden-part")}>
        {def.ports.length ? <button className="twist" aria-expanded={open} aria-label={name + "的接口"}
          onClick={() => toggle(id, open)}>{open ? <ChevronDown/> : <ChevronRight/>}</button> : <span className="twist"/>}
        <button className="part-name" title={inst.name + " · " + id} onClick={() => select(id)} aria-pressed={active}
          onDoubleClick={() => inst.visible && focus?.([id])}>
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
          ref={active && port.port_uuid === selectedPortUuid ? activePort : null}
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
      <button className="tree-row tree-folder" data-root={!id} aria-expanded={open} onClick={() => toggle(id, open)}>
        {open ? <ChevronDown size={15}/> : <ChevronRight size={15}/>}<Icon size={18}/>
        <span className="truncate" title={name}>{name}</span>
        {!id && !!scene?.examples.size && !scene.mixed && <span className="demo-label">示例</span>}
        {count != null && <span className="count" title="装配实例数">{count} 件</span>}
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
      {scene?.nodes.get(key)?.map(sub => branch(sub.node_id, sub.name, () => subtree(sub.node_id), scene.counts.get(sub.node_id)))}
      {parts.filter(inst => !inst.instancing_group_id).map(renderPart)}
      {Array.from(grouped, ([id, items]) => branch(key + "/" + id,
        doc!.definitions[items[0].definition_id].name, () => items.map(renderPart), items.length, true))}
    </>;
  };
  const matches = doc && query ? Object.values(doc.instances).filter(inst =>
    [inst.name, instanceName(doc, inst), doc.definitions[inst.definition_id].name, inst.instance_id, inst.definition_id]
      .some(v => v.toLowerCase().includes(query))) : [];
  return <aside className="side-panel left asm-sidebar" aria-label="装配侧栏">
    <div className="panel-header">
      <button aria-pressed={!list} onClick={() => setList(false)}>装配树</button>
      <button aria-pressed={list} onClick={() => setList(true)}>零件清单</button>
      <div className="grow"/><Tool label="收起装配侧栏" icon={PanelLeftClose} onClick={p.onClose} />
    </div>
    <div className="search"><Search size={16}/><input placeholder="搜索名称或编号" aria-label="搜索零件" value={search}
      onKeyDown={e => {
        if (e.key === "Escape") setSearch("");
        if (e.key === "Enter" && !list && matches.length === 1 && !e.nativeEvent.isComposing) select(matches[0].instance_id);
      }} onChange={e => setSearch(e.target.value)}/>
      {search && <Tool label="清除搜索" icon={X} onClick={() => setSearch("")}/>}
    </div>
    <div className="tree-scroll">
      {!doc || !scene ? <div className="empty-state">等待装配数据</div> :
        list ? <PartsList groups={scene.groups} query={query} selectedId={selectedInstanceId} onSelect={select}/> :
        query ? matches.length ? <>
          <p className="asm-results muted">匹配 {matches.length} 个实例</p>
          {matches.map(renderPart)}
        </> : <div className="empty-state">未找到匹配零件</div> :
        <>
          {scene.mixed && <p className="asm-results muted">
            项目 {(scene.counts.get("") ?? 0) - scene.examples.size} 件 · 示例 {scene.examples.size} 件
          </p>}
          {branch("", scene.title, () => subtree(""), scene.mixed ? undefined : scene.counts.get("") ?? 0)}
          <details open className="mates">
            <summary><Link2 size={16}/>配合关系<span className="count">{mates.length}</span><ChevronDown size={15}/></summary>
            {!mates.length && <span className="muted">尚未建立配合</span>}
            {mates.map(m => {
              const label = (id: string) => doc.instances[id] ? instanceName(doc, doc.instances[id]) : id;
              return <div className="mate" key={m.mate_id} title={m.health_note || m.mate_kind}>
                <div><b>{label(m.child_instance_id)} → {label(m.parent_instance_id)}</b>
                  <small className={m.health === "valid" ? "muted" : "warning"}>{{ valid: "有效", broken: "失效", warning: "警告" }[m.health]} · {m.step_rotation_deg}° {m.flipped && "· 已翻转"}</small>
                </div>
                {focus && <Tool icon={Focus} label="定位配合"
                  disabled={!doc.instances[m.child_instance_id]?.visible || !doc.instances[m.parent_instance_id]?.visible}
                  onClick={() => focus([m.child_instance_id, m.parent_instance_id])} />}
                <Tool icon={FlipHorizontal2} disabled={p.busy} label="翻转配合 (F)" onClick={() => p.onFlipMate(m.mate_id)} />
                <Tool icon={RotateCw} disabled={p.busy} label="旋转 90° (R)" onClick={() => p.onRotateMate(m.mate_id)} />
              </div>;
            })}
          </details>
        </>}
    </div>
    {!list && definition && selected && doc && <details className="part-info" open>
      <summary>零件属性
        {selectedGroup?.demo && <span className="demo-label">示例</span>}
        <ChevronDown size={16}/>
      </summary>
      <div className="part-id" title={selected.name}>
        <PartIcon size={21} color={definition.color_hex}/>
        <b className="truncate">{instanceName(doc, selected)}</b>
        {selected.fixed && <LockKeyhole size={13} aria-label="已固定" />}
        <div className="grow"/>
        {focus && <Tool icon={Focus} label="定位零件" disabled={!selected.visible} onClick={() => focus([selected.instance_id])} />}
      </div>
      <dl>
        <dt>零件类别</dt><dd>{selectedGroup?.category ?? "待确认"}</dd>
        <dt>装配实例</dt><dd>{selectedRow ? `${selectedRow.instances.length} 件` : "待确认"}</dd>
        <dt>模型材质</dt><dd>{definition.material_name || "待确认"}</dd>
        <dt>体积</dt><dd>{(definition.geometry_cache.volume_mm3 / 1000).toLocaleString("zh-CN", { maximumFractionDigits: 3 })} cm³</dd>
        <dt>拓扑</dt><dd>{definition.geometry_cache.face_count} 面 · {definition.geometry_cache.edge_count} 边</dd>
        <dt>装配接口</dt><dd>{definition.ports.length} 个</dd>
        {definition.source.path && <>
          <dt>源文件</dt>
          <dd className="truncate" title={definition.source.path}>{definition.source.path.split(/[\\/]/).at(-1)}</dd>
        </>}
      </dl>
    </details>}
  </aside>;
}
