import React, { useId, useMemo, useState } from "react";
import { ChevronDown, Eye, EyeOff, Focus, Hammer, Plus, Trash2 } from "lucide-react";
import { instanceName } from "../parts";
import { portLabel } from "../portLabel";
import { projectionPairs } from "../assembly";
import type { MateRequest } from "../workflow";
import { SnapPanel } from "./SnapPanel";
import type {
  EngineStateSnapshot,
  PartDefinition,
  PartInstance,
  PickedTarget,
  PortDatum,
} from "../../types/engine";

interface L1EditAndSnapTabsProps {
  tab: "snap" | "edit" | "stack" | "ports" | null;
  snapshot: EngineStateSnapshot;
  selectedInst: PartInstance | null;
  selectedDef: PartDefinition | null;
  selectedPort: PortDatum | null;
  pickedTarget: PickedTarget | null;
  busy: boolean;
  onFocusInstances?: (ids: string[]) => void;
  onPreviewMate?: (params: MateRequest) => void;
  onSnapMate: (params: MateRequest) => void;
  onProjectHolesAndFasteners: (params: {
    source_instance_id: string;
    source_port_uuid: string;
    target_instance_id: string;
    target_port_uuid?: string;
    hole_kind: string;
    auto_fasteners: boolean;
    include_washers: boolean;
  }) => void;
  onAddModifier: (definitionId: string, modifier: Record<string, unknown>, instanceId?: string) => void;
  onCreateStockBridge: (params: Record<string, unknown>) => void;
  onToggleModifier: (definitionId: string, opId: string, enabled: boolean) => void;
  onRemoveModifier: (definitionId: string, opId: string) => void;
  onCreatePortFromFace: (definitionId: string, faceId: number, interfaceType: string, edgeId?: number) => void;
  onUpdateStiffness: (definitionId: string, portUuid: string, kDiag: number[]) => void;
}

const operations = {
  HolePatternOp: "投影孔组",
  CutoutSlotOp: "避空开槽",
  ChamferFilletOp: "倒角与圆角",
  FaceOffsetOp: "面偏置",
  StockBridgeOp: "过渡件毛坯",
};

const statusLabels = {
  pending: "待应用", applied: "已应用", skipped: "已跳过", warning: "有警告", failed: "失败",
};

function EditSection({ title, open, children }: { title: string; open?: boolean; children: React.ReactNode }) {
  return (
    <section className="card asm-edit">
      <details open={open}>
        <summary className="card-title">{title}<ChevronDown size={16} /></summary>
        <div className="asm-edit-fields">{children}</div>
      </details>
    </section>
  );
}

function NumberField({ label, value, change, step, min }: {
  label: string;
  value: number;
  change: (value: number) => void;
  step?: number;
  min?: number;
}) {
  const id = useId();
  return (
    <div className="field">
      <label htmlFor={id}>{label}</label>
      <input id={id} type="number" step={step ?? "any"} min={min}
        value={value} onChange={(e) => change(Number(e.target.value))} />
    </div>
  );
}

const geometryLabels: Record<string, string> = {
  line: "直边", circle: "圆边", cylinder: "圆柱面", plane: "平面", cone: "圆锥面", sphere: "球面", torus: "环面",
};

function PickInfo({ def, target }: { def: PartDefinition; target: PickedTarget }) {
  const face = def.face_metadata[String(target.brepId)];
  const edge = def.edge_metadata[String(target.brepId)];
  if (target.kind === "edge" && edge) {
    return <>{geometryLabels[edge.curve_kind] ?? edge.curve_kind} · 长度 {edge.length_mm} mm
      {edge.diameter_mm != null && ` · Ø${edge.diameter_mm} mm`}</>;
  }
  if (target.kind === "face" && face) {
    return <>{geometryLabels[face.surface_kind] ?? face.surface_kind} · 面积 {face.area_mm2} mm²
      {face.diameter_mm != null && ` · Ø${face.diameter_mm} mm`}</>;
  }
  return <>未提供几何数据</>;
}

const dimensionLabels: Record<string, string> = {
  diameter: "直径 (mm)", length: "长度 (mm)", chamfer_mm: "倒角 (mm)",
  chamfer_angle_deg: "倒角角度 (°)", counterbore_diameter_mm: "沉孔直径 (mm)",
  counterbore_depth_mm: "沉孔深度 (mm)", kind: "排列方式", count: "孔数", thread: "螺纹",
  pitch_x_mm: "X 向孔距 (mm)", pitch_y_mm: "Y 向孔距 (mm)", pitch_mm: "孔距 (mm)",
  bolt_circle_diameter_mm: "分度圆直径 (mm)", start_angle_deg: "起始角 (°)", positions_mm: "孔位 (mm)",
};

function Dimensions({ data }: { data: Record<string, unknown> }) {
  return (
    <dl className="asm-dimensions">
      {Object.entries(data).map(([name, value]) => (
        <React.Fragment key={name}>
          <dt className="muted">{dimensionLabels[name] ?? name}</dt>
          <dd className="mono">
            {typeof value === "object" ? JSON.stringify(value) : String(value)}
          </dd>
        </React.Fragment>
      ))}
    </dl>
  );
}

export const L1EditAndSnapTabs: React.FC<L1EditAndSnapTabsProps> = ({
  tab,
  snapshot,
  selectedInst,
  selectedDef,
  selectedPort,
  pickedTarget,
  busy,
  onSnapMate,
  onFocusInstances,
  onPreviewMate,
  onProjectHolesAndFasteners,
  onAddModifier,
  onCreateStockBridge,
  onToggleModifier,
  onRemoveModifier,
  onCreatePortFromFace,
  onUpdateStiffness,
}) => {
  const doc = snapshot.document;

  const [holeKind, setHoleKind] = useState("tapped");
  const [autoFasteners, setAutoFasteners] = useState(true);
  const [includeWashers, setIncludeWashers] = useState(true);

  const [cutShape, setCutShape] = useState("obround_slot");
  const [cutWidth, setCutWidth] = useState(12);
  const [cutLength, setCutLength] = useState(32);
  const [cutOffX, setCutOffX] = useState(64);
  const [cutOffY, setCutOffY] = useState(0);

  const [cfMode, setCfMode] = useState("chamfer");
  const [cfSize, setCfSize] = useState(1.0);
  const [faceOffsetMm, setFaceOffsetMm] = useState(4.0);

  const [bridgeKind, setBridgeKind] = useState("plate");
  const [bridgeW, setBridgeW] = useState(90);
  const [bridgeD, setBridgeD] = useState(90);
  const [bridgeT, setBridgeT] = useState(10);

  const [kScale, setKScale] = useState(1.0);

  const selectedId = selectedInst?.instance_id ?? null;
  const projections = useMemo(() => tab === "edit" ? projectionPairs(doc, selectedId) : [], [doc, selectedId, tab]);
  const [choice, setChoice] = useState<{ selectedId: string | null; mateId: string } | null>(null);
  const projectableMate = projections.find(p => choice?.selectedId === selectedId && p.id === choice.mateId) ??
    projections.find(p => p.source.instance_id === selectedId || p.target.instance_id === selectedId);

  if (!tab) return null;
  if (tab === "snap") {
    return <SnapPanel key={doc.document_id} snapshot={snapshot} selectedInst={selectedInst} busy={busy} onSnapMate={onSnapMate}
      onFocusInstances={onFocusInstances} onPreviewMate={onPreviewMate} />;
  }

  const target = pickedTarget && pickedTarget.definitionId === selectedDef?.definition_id &&
    pickedTarget.instanceId === selectedInst?.instance_id &&
    (pickedTarget.kind === "edge" || pickedTarget.kind === "face") ? pickedTarget : null;

  if (tab === "edit") {
    const edge = target?.kind === "edge" ? target.brepId : null;
    const face = target?.kind === "face" ? target.brepId : null;
    const bushing = bridgeKind === "bushing";
    const innerDiameter = Math.min(bridgeD, bridgeW - 4);
    return (
      <React.Fragment key={target ? `${target.instanceId}-${target.kind}-${target.brepId}` : "tools"}>
        <EditSection title={operations.HolePatternOp} open={!!projectableMate && !target}>
          {projections.length > 0 && (
            <div className="field">
              <label htmlFor="projection-pair">孔组来源 → 目标零件</label>
              <select id="projection-pair" value={projectableMate?.id ?? ""}
                onChange={event => setChoice({ selectedId, mateId: event.target.value })}>
                {!projectableMate && <option value="">选择已配合的零件</option>}
                {projections.map(pair => (
                  <option key={pair.id} value={pair.id}>
                    {instanceName(doc, pair.source)}{pair.sourcePort.anchor_face_id != null && ` #${pair.sourcePort.anchor_face_id}`}
                    {" → "}{instanceName(doc, pair.target)}{pair.targetPort.anchor_face_id != null && ` #${pair.targetPort.anchor_face_id}`}
                  </option>
                ))}
              </select>
            </div>
          )}
          {projectableMate ? (
            <>
              {onFocusInstances && <button className="asm-focus-link"
                disabled={!projectableMate.source.visible || !projectableMate.target.visible}
                onClick={() => onFocusInstances([projectableMate.source.instance_id, projectableMate.target.instance_id])}>
                <Focus size={15} />定位两件
              </button>}
              <div className="field">
                <label htmlFor="hole-kind">孔型</label>
                <select id="hole-kind" value={holeKind} onChange={(e) => setHoleKind(e.target.value)}>
                  <option value="tapped">螺纹底孔</option>
                  <option value="through">通孔 · ISO 273</option>
                  <option value="counterbore">沉孔 · DIN 974</option>
                </select>
              </div>
              <div className="field-grid">
                <label>
                  <input type="checkbox" checked={autoFasteners} onChange={(e) => setAutoFasteners(e.target.checked)} />
                  {" "}自动配螺钉
                </label>
                <label>
                  <input type="checkbox" checked={includeWashers} disabled={!autoFasteners}
                    onChange={(e) => setIncludeWashers(e.target.checked)} />
                  {" "}包含垫圈
                </label>
              </div>
              <button className="btn btn-primary" disabled={busy} onClick={() =>
                onProjectHolesAndFasteners({
                  source_instance_id: projectableMate.source.instance_id,
                  source_port_uuid: projectableMate.sourcePort.port_uuid,
                  target_instance_id: projectableMate.target.instance_id,
                  target_port_uuid: projectableMate.targetPort.port_uuid,
                  hole_kind: holeKind,
                  auto_fasteners: autoFasteners,
                  include_washers: includeWashers,
                })}>
                <Hammer size={15} /> {autoFasteners ? "投影孔组并配齐紧固件" : "投影孔组"}
              </button>
            </>
          ) : !projections.length && (
            <p className="muted">先在「配合」中将带孔法兰与底板对齐，再将孔组投影到底板上。</p>
          )}
        </EditSection>

        <EditSection title={operations.CutoutSlotOp} open={!projectableMate && !target}>
          <div className="field">
            <label htmlFor="cut-shape">轮廓</label>
            <select id="cut-shape" value={cutShape} onChange={(e) => setCutShape(e.target.value)}>
              <option value="circle">圆孔</option>
              <option value="obround_slot">腰形槽</option>
              <option value="rect">矩形槽</option>
            </select>
          </div>
          <div className="field-grid">
            <NumberField label={cutShape === "circle" ? "直径 (mm)" : "宽度 (mm)"} value={cutWidth} change={setCutWidth} />
            <NumberField label="长度 (mm)" value={cutLength} change={setCutLength} />
            <NumberField label="X 偏移 (mm)" value={cutOffX} change={setCutOffX} />
            <NumberField label="Y 偏移 (mm)" value={cutOffY} change={setCutOffY} />
          </div>
          <button className="btn btn-primary"
            disabled={busy || !selectedDef || cutWidth <= 0 || cutLength <= 0}
            onClick={() => selectedDef && onAddModifier(selectedDef.definition_id, {
              op_type: "CutoutSlotOp",
              shape: cutShape,
              target_port_uuid: selectedPort?.port_uuid ?? null,
              width_mm: cutWidth,
              length_mm: cutLength,
              offset_2d_mm: [cutOffX, cutOffY],
            }, selectedInst?.instance_id)}>
            {cutShape === "circle" ? "切出圆孔" : "切出避空槽"}
          </button>
        </EditSection>

        <EditSection title={operations.ChamferFilletOp} open={edge !== null}>
          <p className="muted">
            {edge !== null ? `已选边 #${edge}` : selectedDef && selectedPort
              ? portLabel(selectedDef, selectedPort) : "请在视口中点选一条边，或选择圆柱接口。"}
          </p>
          <div className="field-grid">
            <div className="field">
              <label htmlFor="corner-mode">处理方式</label>
              <select id="corner-mode" value={cfMode} onChange={(e) => setCfMode(e.target.value)}>
                <option value="chamfer">引导倒角 C</option>
                <option value="fillet">圆角 R</option>
              </select>
            </div>
            <NumberField label="尺寸 (mm)" step={0.2} value={cfSize} change={setCfSize} />
          </div>
          <button className="btn btn-primary"
            disabled={busy || !selectedDef || cfSize <= 0 || (edge === null && !selectedPort)}
            onClick={() => selectedDef && onAddModifier(selectedDef.definition_id, {
              op_type: "ChamferFilletOp",
              mode: cfMode,
              size_mm: cfSize,
              target_edge_ids: edge === null ? [] : [edge],
              target_port_uuid: edge === null ? selectedPort?.port_uuid ?? null : null,
            })}>
            {cfMode === "chamfer" ? "应用倒角" : "应用圆角"}
          </button>
        </EditSection>

        <EditSection title={operations.FaceOffsetOp} open={face !== null}>
          <p className="muted">
            {face !== null ? `已选面 #${face}` : selectedPort?.anchor_face_id != null
              ? `接口基准面 #${selectedPort.anchor_face_id}` : "请在视口中点选平面，或选择平面接口。"}
          </p>
          <NumberField label="沿外法线偏移 (mm)" step={1} value={faceOffsetMm} change={setFaceOffsetMm} />
          <button className="btn btn-primary"
            disabled={busy || !selectedDef || (face === null && !selectedPort)}
            onClick={() => selectedDef && onAddModifier(selectedDef.definition_id, {
              op_type: "FaceOffsetOp",
              offset_mm: faceOffsetMm,
              target_face_id: face,
              target_port_uuid: face === null ? selectedPort?.port_uuid ?? null : null,
            })}>
            应用偏置 {faceOffsetMm >= 0 ? "+" : ""}{faceOffsetMm} mm
          </button>
        </EditSection>

        <EditSection title={operations.StockBridgeOp}>
          <div className="field-grid">
            <div className="field">
              <label htmlFor="bridge-kind">类型</label>
              <select id="bridge-kind" value={bridgeKind} onChange={(e) => setBridgeKind(e.target.value)}>
                <option value="plate">过渡板</option>
                <option value="shim">精密垫片</option>
                <option value="bushing">圆柱轴套</option>
              </select>
            </div>
            <NumberField label="厚度 (mm)" value={bridgeT} change={setBridgeT} />
            <NumberField label={bushing ? "外径 (mm)" : "宽度 (mm)"} value={bridgeW} change={setBridgeW} />
            <NumberField label={bushing ? "内径 (mm)" : "深度 (mm)"} value={bridgeD} change={setBridgeD} />
          </div>
          {bushing && innerDiameter !== bridgeD && innerDiameter > 0 && (
            <p className="muted">将按当前外径限制生成内径为 {innerDiameter} mm 的轴套。</p>
          )}
          <button className="btn btn-primary"
            disabled={busy || bridgeW <= 0 || bridgeT <= 0 || bridgeD <= 0 || (bushing && innerDiameter <= 0)}
            onClick={() => onCreateStockBridge({
              stock_kind: bridgeKind,
              port_a_instance_id: selectedInst?.instance_id ?? null,
              port_a_uuid: selectedPort?.port_uuid ?? null,
              width_mm: bridgeW,
              depth_mm: bridgeD,
              thickness_mm: bridgeT,
              outer_diameter_mm: bridgeW,
              inner_diameter_mm: innerDiameter,
            })}>
            <Plus size={15} /> 生成过渡件
          </button>
        </EditSection>
      </React.Fragment>
    );
  }

  if (!selectedDef) {
    return <section className="card muted">请在装配树或视口中选择零件。</section>;
  }

  if (tab === "stack") {
    return (
      <>
        <section className="card">
          <div className="card-title">
            <span>编辑步骤</span>
            <span className="chip">{selectedDef.modifiers.length} 项修改</span>
          </div>
          {!selectedDef.modifiers.length && (
            <p className="muted">该零件尚未修改。在「编辑」中添加操作后，可在这里停用或移除。</p>
          )}
          {selectedDef.modifiers.map((op, index) => (
            <div key={op.op_id} className="asm-operation">
              <div className="card-title">
                <span title={op.op_type}>{index + 1} · {operations[op.op_type] ?? op.op_type}</span>
                <span className={`chip ${!op.enabled ? "" : op.status === "applied" ? "chip-ok" : op.status === "failed" ? "chip-err" : "chip-warn"}`}>
                  {op.enabled ? statusLabels[op.status] ?? op.status : "已停用"}
                </span>
              </div>
              {op.label && <p>{op.label}</p>}
              {op.diagnostic && <p className="muted">{op.diagnostic}</p>}
              <div className="field-grid">
                <button className="btn btn-xs" disabled={busy}
                  onClick={() => onToggleModifier(selectedDef.definition_id, op.op_id, !op.enabled)}>
                  {op.enabled ? <EyeOff size={14} /> : <Eye size={14} />}
                  {op.enabled ? "停用" : "启用"}
                </button>
                <button className="btn btn-xs btn-danger" disabled={busy}
                  onClick={() => onRemoveModifier(selectedDef.definition_id, op.op_id)}>
                  <Trash2 size={14} /> 移除
                </button>
              </div>
            </div>
          ))}
        </section>

        <section className="card">
          <div className="card-title">
            接口继承记录
            {selectedDef.inheritance_log.length > 12 && <span className="chip">最近 12 条</span>}
          </div>
          {!selectedDef.inheritance_log.length && (
            <p className="muted">应用修改或重新加载 STEP 后，可查看接口基准面的变化。</p>
          )}
          {selectedDef.inheritance_log.slice(-12).reverse().map((entry, idx) => (
            <div key={idx} className="asm-inheritance">
              <div className="card-title">
                <span>面 #{entry.previous_face_id ?? "—"} → {entry.new_face_id != null ? `#${entry.new_face_id}` : "无关联面"}</span>
                <span className={`chip ${entry.status === "broken" ? "chip-err" : ""}`}>{entry.strategy}</span>
              </div>
              <span className="muted mono">{entry.port_uuid}</span>
              {entry.message && <p className="muted">{entry.message}</p>}
            </div>
          ))}
        </section>
      </>
    );
  }

  const stiffness = selectedPort?.stiffness;
  return (
    <>
      {target && (
        <section className="card card-active">
          <div className="card-title">
            <span>已选{target.kind === "face" ? "面" : "边"} #{target.brepId}</span>
            <span className="chip chip-accent">{target.pickTimeUs} µs</span>
          </div>
          <p className="muted"><PickInfo def={selectedDef} target={target} /></p>
          <button className="btn btn-primary" disabled={busy} onClick={() =>
            target.kind === "edge"
              ? onCreatePortFromFace(selectedDef.definition_id, 0, "", target.brepId)
              : onCreatePortFromFace(selectedDef.definition_id, target.brepId, "")}>
            <Plus size={15} /> 从所选{target.kind === "face" ? "面" : "边"}创建接口
          </button>
        </section>
      )}
      {!target && !selectedPort && (
        <section className="card muted">当前零件暂无接口。请在视口中点选面、圆边或直边，再从这里创建接口。</section>
      )}
      {selectedPort && (
        <section className="card" style={{ overflowWrap: "anywhere" }}>
          <div className="card-title">
            <span title={selectedPort.name}>{portLabel(selectedDef, selectedPort)}</span>
            <span className={`chip ${selectedPort.health === "broken" ? "chip-err" : "chip-accent"}`}>
              {{ valid: "有效", evolved: "已更新", broken: "已失效" }[selectedPort.health]}
            </span>
          </div>
          {selectedPort.health_note && <p className="muted">{selectedPort.health_note}</p>}
          <div className="muted">
            {selectedPort.interface_type}
            {selectedPort.anchor_face_id != null && ` · 基准面 #${selectedPort.anchor_face_id}`}
            {selectedPort.anchor_edge_ids.length > 0 && ` · 基准边 #${selectedPort.anchor_edge_ids.join("、#")}`}
          </div>
          {selectedPort.pattern && <Dimensions data={selectedPort.pattern} />}
          {Object.keys(selectedPort.size).length > 0 && <Dimensions data={selectedPort.size} />}
          <details className="muted">
            <summary style={{ cursor: "pointer" }}>接口标识与来源</summary>
            <p className="mono">UUID {selectedPort.port_uuid}</p>
            <p>来源 {selectedPort.semantic_source === "deterministic" ? "几何识别"
              : selectedPort.semantic_source === "user_promoted" ? "手动创建" : selectedPort.semantic_source}</p>
          </details>
        </section>
      )}
      {selectedPort && stiffness && (
        <section className="card">
          <div className="card-title">接触刚度 <span className="chip">K 6 × 6</span></div>
          <div>
            <div className="muted">平移 X / Y / Z（N/mm）</div>
            <span className="mono">{stiffness.k_diag.slice(0, 3).map((v) => v.toExponential(1)).join(" · ")}</span>
          </div>
          <div>
            <div className="muted">旋转 X / Y / Z（N·mm/rad）</div>
            <span className="mono">{stiffness.k_diag.slice(3).map((v) => v.toExponential(1)).join(" · ")}</span>
          </div>
          <div className="field-grid" style={{ alignItems: "end" }}>
            <NumberField label="刚度倍率" step={0.25} min={0.1} value={kScale} change={setKScale} />
            <button className="btn btn-primary" disabled={busy || kScale < 0.1} onClick={() =>
              onUpdateStiffness(selectedDef.definition_id, selectedPort.port_uuid, stiffness.k_diag.map((v) => Math.round(v * kScale)))}>
              应用倍率
            </button>
          </div>
        </section>
      )}
    </>
  );
};
