import { ChevronRight } from "lucide-react";
import type { VerificationBill } from "../types/engine";
import { Modal } from "./Controls";
import { checkState } from "./workflow";
import type { InspectorTab } from "./workspaces";

const checks: Record<string, [string, string, InspectorTab]> = {
  l1_zero_tnp_ports_healthy: ["装配接口与修饰", "l1", "ports"],
  l2_kinematics_consistent: ["机构运动", "l2_kinematics", "l2"],
  l3_static_interference_clear: ["静态干涉", "l3_static", "l3"],
  l3_swept_envelope_clear: ["行程采样", "l3_swept", "l3"],
  l3_corridor_insertable: ["插装走廊", "l3_corridor", "l3"],
  l4a_motor_envelope_pass: ["电机包络", "l4a_dynamics", "l4a"],
  l4b_tight_fit_no_jamming: ["紧配合插装", "l4b_insertion", "l4b"],
};

export function BillDialog({bill, path, mixed, onClose, onOpen}: {
  bill: VerificationBill; path: string; mixed: boolean;
  onClose: () => void; onOpen: (tab: InspectorTab) => void;
}) {
  const {summary, document: doc} = bill;
  return <Modal title="已导出验真账单" onClose={onClose} className="bill-dialog">
    <div className="bill-status">
      <b>内核报告 · {{passed:"通过",incomplete:"未完成",failed:"未通过"}[summary.overall_status]}</b>
      <span>修订 {doc.revision} · {doc.instance_count} 件{mixed && "（含示例）"}</span>
    </div>
    <p className="muted">显示导出时内核记录的结果。请核对送检位姿和试算对象，点击检查项可回到对应工具。</p>
    {Object.keys(summary.checks).map(key => {
      const [title, staleKey, tab] = checks[key] ?? [key,key,null];
      const state = checkState(summary,key,staleKey);
      return <button className="bill-check" key={key} disabled={!tab}
        onClick={() => {onClose(); if (tab) onOpen(tab);}}>
        {title}<span className="grow"/>
        <span className={"chip " + (state === "通过" ? "chip-ok" : state === "未执行" ? "" : state === "未通过" ? "chip-err" : "chip-warn")}>{state}</span>
        <ChevronRight size={15}/>
      </button>;
    })}
    <div className="bill-path mono">{path}</div>
  </Modal>;
}
