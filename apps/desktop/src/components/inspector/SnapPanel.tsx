import { useMemo, useState } from "react";
import { ArrowRight, ChevronDown, ChevronLeft, ChevronRight, Focus, Magnet, ScanEye, Unlink } from "lucide-react";
import type { EngineStateSnapshot, PartInstance, SnapRecommendation } from "../../types/engine";
import { Tool, PartIcon } from "../Controls";
import { groupRecommendations } from "../assembly";
import { instanceName } from "../parts";
import { portLabel } from "../portLabel";
import type { MateRequest } from "../workflow";
import "../assembly.css";

type SnapProps = {
  snapshot: EngineStateSnapshot;
  selectedInst: PartInstance | null;
  busy: boolean;
  onSnapMate: (params: MateRequest) => void;
  onPreviewMate?: (params: MateRequest) => void;
  onFocusInstances?: (ids: string[]) => void;
};

const mateKinds: Record<string, string> = {
  coincident: "重合配合", coaxial: "同轴配合", concentric: "同轴配合", cylindrical: "圆柱配合",
  revolute: "旋转配合", prismatic: "滑动配合", fixed: "固定配合", parallel: "平行配合",
};

function reason(rec: SnapRecommendation) {
  if (rec.needs_counterpart_holes) return "配合后可在「编辑」中投影孔组。";
  if (rec.rationale.startsWith("Exact Decimal bolt pattern")) return "螺栓孔组与螺纹规格匹配。";
  if (rec.rationale.startsWith("Compatible ")) return "两端接口类型兼容。";
  return rec.rationale
    .replace(/^Exact nominal diameter journal fit/, "轴与轴承孔的公称直径匹配")
    .replace(/^Precision spigot register/, "定位止口的公称直径匹配")
    .replace(/^Coaxial shaft coupling/, "两轴同轴配合");
}

export function SnapPanel(props: SnapProps) {
  const { snapshot, selectedInst } = props;
  const selectedId = selectedInst?.instance_id ?? null;
  const [currentOnly, setCurrentOnly] = useState(false);
  const { groups, crossCount } = useMemo(() => groupRecommendations(
    snapshot.document, snapshot.recommendations, selectedId, { currentOnly: currentOnly && !!selectedId }
  ), [snapshot, selectedId, currentOnly]);
  const count = groups.reduce((sum, pair) => sum + pair.options.length, 0);

  return <div className="snap-panel">
    <div className="snap-filter">
      <button aria-pressed={!currentOnly || !selectedId} onClick={() => setCurrentOnly(false)}>全部推荐</button>
      <button aria-pressed={currentOnly && !!selectedId} disabled={!selectedId}
        onClick={() => setCurrentOnly(true)}>仅当前零件</button>
    </div>
    {crossCount > 0 && <p className="muted">已排除项目与示例之间的 {crossCount} 种方案。</p>}
    {groups.length ? <>
      <div className="snap-summary" aria-live="polite">
        <span>{groups.length} 对零件 · {count} 种方案</span>
        {selectedInst && <span className="truncate" title={selectedInst.name}>
          {groups[0].current ? (currentOnly ? "" : "优先 · ") + instanceName(snapshot.document, selectedInst) : "当前零件暂无推荐"}
        </span>}
      </div>
      <PairCards key={JSON.stringify([selectedId, currentOnly])} {...props} groups={groups} />
    </> : <div className="empty-state">
      <Unlink size={26} /><strong>暂无匹配方案</strong>
      <span>{currentOnly && selectedInst ? "选择其他零件，或切换到全部推荐。"
        : "在「接口」中检查零件是否有可用的装配接口。"}</span>
    </div>}
  </div>;
}

function PairCards({ snapshot, busy, onSnapMate, onPreviewMate, onFocusInstances, groups }:
  SnapProps & { groups: ReturnType<typeof groupRecommendations>["groups"] }) {
  const doc = snapshot.document;
  const [active, setActive] = useState<string | null>(null);
  const [index, setIndex] = useState(0);
  const expanded = active === "" || groups.some(group => group.key === active) ? active : groups[0]?.key;

  const endpoint = (inst: PartInstance, uuid: string, role: string) => {
    const def = doc.definitions[inst.definition_id];
    const port = def.ports.find(p => p.port_uuid === uuid);
    return <div className="snap-endpoint" title={[inst.name, port?.name, uuid].filter(Boolean).join(" · ")}>
      <span className="snap-cube"><PartIcon color={def.color_hex} size={23} /></span>
      <div>
        <div><small>{role}</small><b className="truncate">{instanceName(doc, inst)}</b></div>
        <div className="muted">
          <span className="truncate">{port ? portLabel(def, port) : uuid}</span>
          {port?.anchor_face_id != null && <span className="mono">#{port.anchor_face_id}</span>}
        </div>
      </div>
    </div>;
  };

  return groups.map(({ key, origin, options }) => {
    const open = expanded === key;
    const current = open && index < options.length ? index : 0;
    const rec = options[current];
    const child = doc.instances[rec.child_instance_id], parent = doc.instances[rec.parent_instance_id];
    const kind = mateKinds[rec.mate_kind] ?? rec.mate_kind;
    const params: MateRequest = {
      parent_instance_id: rec.parent_instance_id, parent_port_uuid: rec.parent_port_uuid,
      child_instance_id: rec.child_instance_id, child_port_uuid: rec.child_port_uuid,
    };
    return <section className="snap-pair" key={key} data-open={open}>
      <button className="snap-heading" aria-expanded={open}
        title={child.name + " → " + parent.name} onClick={() => {
          setActive(open ? "" : key);
          setIndex(0);
        }}>
        <span>
          <b><span className="truncate">{instanceName(doc, child)}</span>
            <ArrowRight size={14}/><span className="truncate">{instanceName(doc, parent)}</span></b>
          <small>{origin === "demo" ? "示例 · " : ""}
            {kind} · {options.length} 种方案</small>
        </span>
        <span className="snap-score" title="内核匹配分数" aria-label={`匹配分 ${rec.score.toFixed(2)}`}>
          <small>匹配分</small>{rec.score.toFixed(2)}
        </span>
        <ChevronDown size={15}/>
      </button>
      {open && <div className="snap-body">
        <div className="snap-endpoints">
          {endpoint(child, rec.child_port_uuid, "移动件")}
          {endpoint(parent, rec.parent_port_uuid, "基准件")}
        </div>
        <div className="snap-options">
          {onFocusInstances && <button disabled={!child.visible || !parent.visible}
            title={!child.visible || !parent.visible ? "请先显示这两个零件" : "在视口中定位两件"}
            onClick={() => onFocusInstances([child.instance_id, parent.instance_id])}>
            <Focus size={15} />定位两件
          </button>}
          <div className="grow"/>
          {options.length > 1 && <>
            <Tool icon={ChevronLeft} label="上一方案" onClick={() => setIndex((current + options.length - 1) % options.length)} />
            <span className="mono" aria-live="polite">{current + 1} / {options.length}</span>
            <Tool icon={ChevronRight} label="下一方案" onClick={() => setIndex((current + 1) % options.length)} />
          </>}
        </div>
        <p className="muted" title={rec.rationale}>{reason(rec)}</p>
        <div className="snap-actions">
          {onPreviewMate && <button className="btn" disabled={busy || !child.visible || !parent.visible}
            onClick={() => onPreviewMate(params)}><ScanEye size={15} />预览落位</button>}
          <button className="btn btn-primary" disabled={busy}
            onClick={() => onSnapMate(params)}><Magnet size={15} />应用配合</button>
        </div>
      </div>}
    </section>;
  });
}
