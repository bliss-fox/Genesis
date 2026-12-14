import { useEffect, useMemo, useState } from "react";
import { ChevronDown, ScanEye } from "lucide-react";
import type { AssemblyDocument, PartInstance } from "../types/engine";
import { instanceName, projectSubset } from "./parts";
import { portLabel } from "./portLabel";
import { validTargets, type Candidate, type MateRequest } from "./workflow";

export type PreviewTargets = (child: string, port: string) => Promise<{ candidates: Candidate[] }>;

interface Props {
  doc: AssemblyDocument;
  selected: PartInstance | null;
  port: string | null;
  busy: boolean;
  onTargets: PreviewTargets;
  onPreview: (params: MateRequest) => void;
}

export function ManualMate({doc, selected, port, busy, onTargets, onPreview}: Props) {
  const project = useMemo(() => projectSubset(doc), [doc]);
  const parts = Object.values(doc.instances).filter(i => i.visible && !i.fixed && !i.owner_modifier_id);
  const [child, setChild] = useState(selected && parts.includes(selected) ? selected.instance_id : "");
  const [source, setSource] = useState(child ? port ?? "" : "");
  const [choices, setChoices] = useState<Candidate[]>([]);
  const [message, setMessage] = useState("");
  const [choice, setChoice] = useState("");
  const def = (id: string) => doc.definitions[doc.instances[id]?.definition_id];
  const available = def(child)?.ports.filter(p => p.health !== "broken") ?? [];
  const target = choice ? choices[Number(choice)] : null;

  useEffect(() => {
    setChoices([]);
    setChoice("");
    setMessage("");
    if (!source || !child) return;
    let cancelled = false;
    setMessage("正在搜索兼容接口…");
    onTargets(child, source).then(({ candidates }) => {
      if (cancelled) return;
      const hits = validTargets(doc, project, child, source, candidates);
      setChoices(hits);
      setMessage(hits.length ? "" : "当前可见零件中没有兼容目标，请更换接口。");
    }).catch(e => { if (!cancelled) setMessage(String(e)); });
    return () => { cancelled = true; };
  }, [doc, child, source, project, onTargets]);

  return <details className="manual-mate" open={!!project || !!port}>
    <summary>手动选择配合接口<ChevronDown size={16}/></summary>
    <div className="manual-fields">
      <label className="field">移动件
        <select value={child} onChange={e=>{ setChild(e.target.value);setSource(""); }}>
          <option value="">选择可移动零件</option>
          {parts.map(i => <option key={i.instance_id} value={i.instance_id}>
            {project && !project.instances[i.instance_id] ? "示例 · " : ""}{instanceName(doc,i)}
          </option>)}
        </select>
      </label>
      <label className="field">移动件接口
        <select value={source} disabled={!available.length} onChange={e => setSource(e.target.value)}>
          <option value="">{child && !available.length ? "请从面或边建立接口" : "选择装配接口"}</option>
          {available.map((p,i) => <option key={p.port_uuid} value={p.port_uuid}>
            {i+1} · {portLabel(def(child),p)}
          </option>)}
        </select>
      </label>
      <label className="field">基准件与兼容接口
        <select value={choice} disabled={!choices.length} onChange={e => setChoice(e.target.value)}>
          <option value="">{choices.length ? "从 " + choices.length + " 个目标中选择" : "请先选择移动件接口"}</option>
          {choices.map((c,i) => {
            const id = c.parent_instance_id;
            const ref = def(id).ports.find(p => p.port_uuid === c.parent_port_uuid);
            return <option key={i} value={i}>{i+1} · {instanceName(doc,doc.instances[id])} / {ref && portLabel(def(id),ref)}</option>;
          })}
        </select>
      </label>
      {message && <div className="muted">{message}</div>}
      <button className="btn" disabled={!target || busy} onClick={() => target && onPreview({
        child_instance_id: child, child_port_uuid: source,
        parent_instance_id: target.parent_instance_id, parent_port_uuid: target.parent_port_uuid
      })}><ScanEye size={16}/>预览手动配合</button>
    </div>
  </details>;
}
