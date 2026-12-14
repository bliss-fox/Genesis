import { Check, FlipVertical2, Focus, RotateCw, Scan, ScanSearch, X, Target, Wrench, Magnet, Box } from "lucide-react";
import { Tool } from "./Controls";
import { instanceName } from "./parts";
import { pairMeasure } from "./review";
import type { InspectorTab } from "./workspaces";
import type { MateRequest } from "./workflow";
import type { AssemblyDocument, NarrowphasePairResult } from "../types/engine";

type Props = {
  doc: AssemblyDocument;
  selected: string | null;
  activeTab: InspectorTab;
  mate: MateRequest | null;
  ready: boolean;
  pair: NarrowphasePairResult | null;
  aligned: boolean;
  busy: boolean;
  isolated: boolean;
  onFlip: () => void;
  onRotate: () => void;
  onConfirm: () => void;
  onCancel: () => void;
  onFit: () => void;
  onIsolate: () => void;
  onChangeTab: (tab: InspectorTab) => void;
};

export function ViewportActions(p: Props) {
  const { doc, mate, pair, selected } = p;
  const name = (id: string) => instanceName(doc, doc.instances[id]);
  if (mate) return <div className="context-strip mate-preview" aria-label="预览配合">
    <div className="action-caption"><b className="truncate">{name(mate.child_instance_id)} → {name(mate.parent_instance_id)}</b>
      <small>{p.ready ? "预览落位" : "计算中"} · {mate.flipped ? "已翻转" : "原朝向"} · {mate.step_rotation_deg ?? 0}°</small>
    </div>
    <Tool icon={FlipVertical2} label="翻转 (F)" active={!!mate.flipped} disabled={p.busy} onClick={p.onFlip}/>
    <Tool icon={RotateCw} label="旋转 90° (R)" disabled={p.busy} onClick={p.onRotate}/>
    <button className="btn btn-primary" disabled={!p.ready || p.busy} onClick={p.onConfirm}><Check size={16}/>确认配合</button>
    <Tool icon={X} label="取消预览 (Esc)" disabled={p.busy} onClick={p.onCancel}/>
  </div>;
  if (pair) {
    const measure = pairMeasure(pair);
    return <div className="context-strip review-caption">
      <div className="action-caption">
        <b className="truncate">{name(pair.instance_a_id)} × {name(pair.instance_b_id)}</b>
        <small>{pair.fraction != null && "报告 " + Number((pair.fraction*100).toFixed(2)) + "% · "}
          {measure.label} {measure.value} {measure.unit}{!p.aligned && " · 非当前帧"}</small>
      </div>
      <button className="btn btn-xs" onClick={p.onIsolate}><Box size={15}/>{p.isolated ? "显示全部" : "只看这对"}</button>
      <Tool icon={ScanSearch} label={p.aligned && pair.is_failure ? "放大干涉点" : "定位两件"} onClick={p.onFit}/>
      <Tool icon={X} label="关闭定位" onClick={p.onCancel}/>
    </div>;
  }
  if (!selected || !doc.instances[selected]?.visible) return null;
  return <div className="context-strip">
    <b className="truncate">{name(selected)}</b>
    <Tool icon={Focus} label="定位选中件 (D)" onClick={p.onFit}/>
    <Tool icon={Scan} label={p.isolated ? "退出隔离 (I)" : "隔离选中件 (I)"} onClick={p.onIsolate} active={p.isolated}/>
    <span className="rule"/>
    {([["snap", "配合", Magnet], ["edit", "在位编辑", Wrench], ["ports", "装配接口", Target]] as const).map(([key,label,Icon]) =>
      <Tool key={key} icon={Icon} label={label} active={p.activeTab === key} onClick={() => p.onChangeTab(key)}/>)}
    <Tool icon={X} label="收起零件操作" onClick={p.onCancel}/>
  </div>;
}
