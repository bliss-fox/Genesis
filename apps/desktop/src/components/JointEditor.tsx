import { useState } from "react";
import { Plus, MoveHorizontal, RotateCw } from "lucide-react";
import { Modal } from "./Controls";
import { instanceName, projectSubset } from "./parts";
import { portLabel } from "./portLabel";
import { splitSources, validRange } from "./workflow";
import type { AssemblyDocument, KinematicJoint, PartInstance } from "../types/engine";

export type JointInput = Pick<KinematicJoint, "joint_type" | "parent_instance_id" | "child_instance_id" |
  "parent_port_uuid" | "child_port_uuid" | "limit_min" | "limit_max" | "label" | "is_driven">;

interface Props {
  doc: AssemblyDocument;
  selected: PartInstance | null;
  selectedPort: string | null;
  busy: boolean;
  onAddJoint: (joint: JointInput) => Promise<boolean>;
}

export function JointEditor(props: Props) {
  const [open, setOpen] = useState(false);
  return <div className="joint-entry">
    <button className="btn" disabled={props.busy} onClick={() => setOpen(true)}><Plus size={16}/>建立运动副</button>
    {open && <JointForm {...props} onClose={() => setOpen(false)}/>}
  </div>;
}

function JointForm({doc, selected, selectedPort, busy, onAddJoint, onClose}: Props & {onClose: () => void}) {
  const project = projectSubset(doc);
  const parts = Object.values(doc.instances).filter(i => !i.owner_modifier_id && i.visible);
  const [parent, setParent] = useState(selected?.fixed ? selected.instance_id : "");
  const [child, setChild] = useState(selected && !selected.fixed && !selected.owner_modifier_id && selected.visible ? selected.instance_id : "");
  const [parentPort, setParentPort] = useState(parent ? selectedPort ?? "" : "");
  const [childPort, setChildPort] = useState(child ? selectedPort ?? "" : "");
  const [type, setType] = useState<"prismatic" | "revolute">("prismatic");
  const [low, setLow] = useState("");
  const [high, setHigh] = useState("");
  const hasDrive = Object.values(doc.kinematic_joints).some(j => j.is_driven && j.enabled);
  const [driven, setDriven] = useState(!hasDrive);
  const unit = type === "prismatic" ? "mm" : "°";
  const name = type === "prismatic" ? "平移副" : "旋转副";
  const part = (id: string) => doc.instances[id];
  const definition = (id: string) => part(id) && doc.definitions[part(id).definition_id];
  const ports = (id: string) => definition(id)?.ports.filter(p => p.health !== "broken") ?? [];
  const valid = validRange(low, high) && parent !== child && !splitSources(project, parent, child)
    && ports(parent).some(p => p.port_uuid === parentPort) && ports(child).some(p => p.port_uuid === childPort);
  const end = (base: boolean) => {
    const [id, otherId, setId, port, setPort] = base
      ? [parent, child, setParent, parentPort, setParentPort] as const
      : [child, parent, setChild, childPort, setChildPort] as const;
    const label = base ? "基准件" : "运动件";
    return <div className="joint-end">
      <label className="field">{label}
        <select value={id} onChange={e => {setId(e.target.value);setPort("");}}>
          <option value="">选择零件</option>
          {parts.filter(i => i.instance_id !== otherId && (base || !i.fixed) &&
            (!otherId || !splitSources(project, i.instance_id, otherId))).map(i =>
            <option key={i.instance_id} value={i.instance_id}>
              {project && !project.instances[i.instance_id] ? "示例 · " : ""}{instanceName(doc, i)}
            </option>)}
        </select>
      </label>
      <label className="field">{label}接口
        <select value={port} onChange={e => setPort(e.target.value)} disabled={!id || !ports(id).length}>
          <option value="">{id && !ports(id).length ? "请先从面或边建立接口" : "选择装配接口"}</option>
          {ports(id).map((p, i) => <option key={p.port_uuid} value={p.port_uuid}>
            {i+1} · {portLabel(definition(id), p)}
          </option>)}
        </select>
      </label>
    </div>;
  };
  return <Modal title="建立运动副" className="joint-dialog" onClose={() => { if (!busy) onClose(); }}>
    <div className="segment">
      {(["prismatic","revolute"] as const).map(t => <button key={t} aria-pressed={type === t}
        onClick={() => {if (type !== t) {setLow("");setHigh("");setType(t);}}}>
        {t === "prismatic" ? <><MoveHorizontal size={16}/>平移副</> : <><RotateCw size={16}/>旋转副</>}
      </button>)}
    </div>
    {end(true)}{end(false)}
    <div className="field-grid">
      <label className="field">下限 ({unit})<input type="number" step="any" value={low} onChange={e => setLow(e.target.value)}/></label>
      <label className="field">上限 ({unit})<input type="number" step="any" value={high} onChange={e => setHigh(e.target.value)}/></label>
    </div>
    {low && high && !validRange(low,high) && <p className="warning">上限须大于下限</p>}
    <p><label><input type="checkbox" checked={driven} disabled={hasDrive} onChange={e=> setDriven(e.target.checked)}/> 设为驱动副</label>
      {hasDrive && <span className="muted">　当前装配已有驱动副</span>}</p>
    <div className="muted">基准件决定运动参考系，固定状态不变。建立后可求解自由度，或撤销本次添加。</div>
    <div className="modal-actions">
      <button className="btn" disabled={busy} onClick={onClose}>取消</button>
      <button className="btn btn-primary" disabled={busy || !valid} onClick={async () => {
        const added = await onAddJoint({ joint_type: type, parent_instance_id: parent, child_instance_id: child,
          parent_port_uuid: parentPort, child_port_uuid: childPort, limit_min: Number(low), limit_max: Number(high),
          is_driven: driven, label: instanceName(doc, part(child)) + " · " + name });
        if (added) onClose();
      }}>建立{name}</button>
    </div>
  </Modal>;
}
