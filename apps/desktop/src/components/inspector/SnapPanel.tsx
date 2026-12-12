import { useMemo, useState } from "react";
import { ArrowRight, ChevronDown, ChevronLeft, ChevronRight, ChevronUp, Info, Magnet, Unlink } from "lucide-react";
import type { EngineStateSnapshot, PartInstance, SnapRecommendation } from "../../types/engine";
import { Tool, PartIcon } from "../Controls";
import { instanceName } from "../parts";
import { portLabel } from "../portLabel";

type SnapProps = {
  snapshot: EngineStateSnapshot;
  selectedInst: PartInstance | null;
  busy: boolean;
  onSnapMate: (params: Pick<SnapRecommendation, "child_instance_id" | "child_port_uuid" | "parent_instance_id" | "parent_port_uuid">) => void;
};

export function SnapPanel({ snapshot, selectedInst, busy, onSnapMate }: SnapProps) {
  const { document: doc, recommendations } = snapshot;
  const [filter, setFilter] = useState(false);
  const [active, setActive] = useState<string | null>(null);
  const [index, setIndex] = useState(0);

  const groups = useMemo(() => {
    const pairs = new Map<string, SnapRecommendation[]>();
    for (const rec of recommendations) {
      const ids = [rec.child_instance_id, rec.parent_instance_id];
      if (filter && !ids.includes(selectedInst?.instance_id ?? "")) continue;
      const key = JSON.stringify(ids);
      if (!pairs.has(key)) pairs.set(key, []);
      pairs.get(key)!.push(rec);
    }
    return Array.from(pairs);
  }, [recommendations, filter, selectedInst]);

  const expanded = active === "" || groups.some(([key]) => key === active) ? active : groups[0]?.[0];
  return <div className="suggestions">
    <div className="segment">
      {["全部推荐", "当前零件"].map((label, i) => <button key={label} aria-pressed={filter === !!i}
        onClick={() => { setFilter(!!i); setActive(null); setIndex(0); }}>{label}</button>)}
    </div>
    {!groups.length && <div className="empty-state">
      <Unlink size={26} />
      <strong>暂无可用配合</strong>
      <span>{filter ? "试试选择其他零件，或切换到全部推荐。" : "在接口工具中检查零件的装配接口。"}</span>
    </div>}
    {groups.map(([key, options]) => {
      const open = expanded === key;
      const current = open && index < options.length ? index : 0;
      const rec = options[current];
      const child = doc.instances[rec.child_instance_id], parent = doc.instances[rec.parent_instance_id];
      if (!child || !parent) return null;
      const kind = rec.mate_kind === "coincident" ? "重合配合" : rec.mate_kind === "concentric" ? "同轴配合" : rec.mate_kind;
      const endpoint = (inst: PartInstance, uuid: string) => {
        const def = doc.definitions[inst.definition_id];
        const port = def.ports.find(p => p.port_uuid === uuid);
        return <div className="endpoint" title={(port?.name ?? "") + " · " + uuid}>
          <span className="part-tile"><PartIcon color={def.color_hex} size={23}/></span>
          <div>
            <b>{instanceName(doc, inst)}</b>
            <div className="muted">{port ? portLabel(def, port) : uuid}
              {port?.anchor_face_id != null && <span className="face-ref"> #{port.anchor_face_id}</span>}
            </div>
          </div>
        </div>;
      };
      return <section className={"pair" + (open ? " expanded" : "")} key={key}>
        <button className="pair-heading" aria-expanded={open} onClick={() => {
          setActive(open ? "" : key);
          setIndex(0);
        }}>
          <div className="pair-title">
            <div><span className="truncate">{instanceName(doc, child)}</span>
              <ArrowRight size={14}/><span className="truncate">{instanceName(doc, parent)}</span></div>
            {!open && <small>{kind} · {options.length} 种方案</small>}
          </div>
          <span className="score" title="接口匹配分数">{Math.round(rec.score * 100)}%</span>
          {open ? <ChevronUp size={16}/> : <ChevronDown size={16}/>}
        </button>
        {open && <div className="pair-body">
          <div className="endpoints">
            {endpoint(child, rec.child_port_uuid)}
            {endpoint(parent, rec.parent_port_uuid)}
          </div>
          <div className="option-bar">
            <span>{kind}</span>
            {options.length > 1 && <>
              <Tool icon={ChevronLeft} label="上一方案" onClick={() => setIndex((current + options.length - 1) % options.length)} />
              <span className="mono">{current + 1} / {options.length}</span>
              <Tool icon={ChevronRight} label="下一方案" onClick={() => setIndex((current + 1) % options.length)} />
            </>}
          </div>
          <button className="btn btn-primary" disabled={busy} onClick={() => onSnapMate({
            parent_instance_id: rec.parent_instance_id, parent_port_uuid: rec.parent_port_uuid,
            child_instance_id: rec.child_instance_id, child_port_uuid: rec.child_port_uuid,
          })}><Magnet size={16} />应用配合</button>
          <div className="pair-note" title={rec.rationale}><Info size={14} />
            {rec.needs_counterpart_holes ? "配合后可在「在位编辑」中投影孔系。" : rec.rationale}
          </div>
        </div>}
      </section>;
    })}
  </div>;
}
