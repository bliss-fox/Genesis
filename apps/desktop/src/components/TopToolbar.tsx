import { useMemo, useState } from "react";
import {
  Activity, Box, Boxes, ChevronRight, Download, FileJson, Keyboard, Layers, LoaderCircle,
  PanelLeft, PanelRight, Redo2, RefreshCw, ShieldAlert, ShieldCheck, Undo2, Upload,
} from "lucide-react";
import type { KernelHealth, TauriKernelStatus } from "../ipc/client";
import type { AssemblyDocument, HistoryInfo } from "../types/engine";
import { Menu, Modal, Tool } from "./Controls";
import { assemblyName } from "./parts";
import type { InspectorTab } from "./workspaces";
import { modeFor, tabsFor } from "./workflow";

interface TopToolbarProps {
  health: KernelHealth | null;
  sidecarStatus: TauriKernelStatus | null;
  history: HistoryInfo | null;
  busy: boolean;
  selectedName?: string;
  projectCount: number;
  isolated: boolean;
  onLoadDemo: () => void;
  onLoadM2GantryDemo: () => void;
  onExportSelection: () => void;
  onImportStep: () => void;
  onHotReload: () => void;
  onUndo: () => void;
  onRedo: () => void;
  onExportStep: () => void;
  onExportUsd: () => void;
  onExportGltf: () => void;
  onExportReport: () => void;
  onSimulateCrash: () => void;
  onRestartKernel: () => void;

  doc: AssemblyDocument | null;
  activeTab: InspectorTab;
  onChangeTab: (tab: InspectorTab) => void;
  showLeft: boolean;
  showRight: boolean;
  onToggleLeft: () => void;
  onToggleRight: () => void;
}

const shortcuts = [
  ["旋转视角", "左键拖动"], ["平移视角", "右键拖动"], ["缩放", "滚轮"],
  ["适应窗口", "Home"], ["选中零件取景", "D"], ["隔离或恢复", "I"], ["预览确认", "Enter"], ["翻转配合", "F"], ["旋转配合 90°", "R"],
  ["撤销", "Ctrl Z"], ["重做", "Ctrl Y"], ["取消预览或退出隔离", "Esc"],
];

export function TopToolbar(p: TopToolbarProps) {
  const [dialog, setDialog] = useState<"keys" | "m1" | "m2" | "crash" | null>(null);
  const { doc, history, busy, health, sidecarStatus } = p;
  const locked = busy || !health?.ok || !doc;
  const name = useMemo(() => doc && assemblyName(doc), [doc]);
  const halted = sidecarStatus?.circuit_open;
  const mixed = name === "混合装配";
  const actions = [
    [Box, "STEP AP242", ".step", p.onExportStep],
    [Layers, "OpenUSD 场景", ".usda", p.onExportUsd],
    [Boxes, "二进制 glTF", ".glb", p.onExportGltf],
    [FileJson, "工程验真账单", ".json", p.onExportReport],
  ] as const;

  return <>
    <header className="top-toolbar">
      <div className="brand-mark">
        <svg viewBox="0 0 32 32" width="29" height="29" fill="none" stroke="#ffa75d" strokeWidth="3.4" strokeLinejoin="round" aria-hidden="true">
          <path d="M3 9 16 2l13 7-13 7zM3 16l13 7 13-7M3 23l13 7 13-7"/>
        </svg>装配引擎
      </div>
      <span className="rule" />
      <Menu label="装配与示例" className="document-button" trigger={<>
        <span className="truncate" title={doc?.name}>{name || "装配工作台"}</span>
        {doc && name !== doc.name && <span className="demo-label">{name === "混合装配" ? "含示例" : "示例"}</span>}
      </>}>
        <div className="menu-title">当前装配</div>
        <button disabled={locked} onClick={p.onImportStep}><Upload />添加 STEP 零件</button>
        <button disabled={locked} onClick={p.onHotReload}><RefreshCw />检查外部 STEP 更新</button>
        <hr />
        <div className="menu-title">打开示例</div>
        <button disabled={locked} onClick={() => setDialog("m1")}><Box />执行器驱动总成<small>M1</small></button>
        <button disabled={locked} onClick={() => setDialog("m2")}><Boxes />双导轨龙门机构<small>M2</small></button>
      </Menu>
      <nav aria-label="工作场景" className="modes">
        {([["assembly", "装配", Boxes], ["motion", "运动", Activity], ["review", "复核", ShieldCheck]] as const)
          .map(([mode, label, Icon]) =>
            <button key={mode} aria-pressed={modeFor(p.activeTab) === mode}
              onClick={() => p.onChangeTab(tabsFor[mode][0])}>
              <Icon size={17}/>{label}
            </button>)}
      </nav>
      <div className="history-tools">
        <Tool icon={Undo2} label="撤销 (Ctrl+Z)" disabled={locked || !history?.can_undo} onClick={p.onUndo} />
        <Tool icon={Redo2} label="重做 (Ctrl+Y)" disabled={locked || !history?.can_redo} onClick={p.onRedo} />
      </div>

      <Menu label="内核状态" className="connection" arrow={false} align="right" trigger={<>
        {busy ? <LoaderCircle className="spin" size={15} /> : <i className={health?.ok ? "online" : ""}/>}
        <span>{busy ? "正在处理" : health?.ok ? "内核在线" : halted ? "内核停止" : "正在重连"}</span>
      </>}>
        <div className="menu-title">本地计算内核</div>
        <div className="menu-info">{health
          ? <>{health.backend} · PID {health.pid}<br/>{health.transport}</>
          : sidecarStatus?.last_error || "等待本地服务响应，连接后自动同步装配。"}</div>
        {halted && <button onClick={p.onRestartKernel}><RefreshCw/>重启内核</button>}
        {health?.debug_crash_enabled && <button disabled={locked} onClick={() => setDialog("crash")}>
          <ShieldAlert />测试崩溃恢复
        </button>}
      </Menu>
      <Tool label="操作与快捷键" icon={Keyboard} onClick={() => setDialog("keys")} />
      <span className="rule" />
      <button className="btn import-btn" title="添加到当前装配" aria-label="导入 STEP" disabled={locked} onClick={p.onImportStep}>
        <Upload size={16}/><span>导入 STEP</span>
      </button>
      <Menu label="导出" className="btn btn-primary" align="right" disabled={locked}
        trigger={<><Download size={16} />导出</>}>
        <div className="menu-title">导出当前装配 · {doc && Object.keys(doc.instances).length} 件</div>
        {mixed && doc && <p className="menu-info scope-warning">包含项目 {p.projectCount} 件和示例 {Object.keys(doc.instances).length - p.projectCount} 件。</p>}
        {p.isolated && <p className="menu-info scope-warning">仅在视图中隔离，总装导出范围未改变。</p>}
        {actions.map(([Icon, label, extension, handler]) => <button key={extension} onClick={handler}>
          <Icon/>{label}<small>{extension}</small>
        </button>)}
        {p.selectedName && <>
          <hr/>
          <div className="menu-title truncate" title={p.selectedName}>已选择 · {p.selectedName}</div>
          <button onClick={p.onExportSelection}><Box/>导出选中零件<small>.step</small></button>
        </>}
      </Menu>
    </header>
    <div className="panel-toggles">
      {!p.showLeft && <Tool icon={PanelLeft} label="装配侧栏" onClick={p.onToggleLeft}/>}
      {!p.showRight && <Tool icon={PanelRight} label="工具侧栏" onClick={p.onToggleRight}/>}
    </div>
    {dialog === "keys" ? <Modal title="操作与快捷键" onClose={() => setDialog(null)}>
      {shortcuts.map(([action, key]) => <div key={key} className="shortcut">{action}<kbd>{key}</kbd></div>)}
    </Modal> : dialog && <Modal title={dialog === "crash" ? "测试崩溃恢复" : "切换示例装配"} onClose={() => setDialog(null)}>
      <p>{dialog === "crash" ? "将主动中止本地计算内核。当前计算会被打断，是否继续？"
        : "打开示例会替换当前装配。请确认需要保留的工作已经导出。"}</p>
      <div className="modal-actions">
        <button className="btn" onClick={() => setDialog(null)}>取消</button>
        <button className="btn btn-primary" disabled={locked} onClick={() => {
          setDialog(null);
          if (dialog === "crash") p.onSimulateCrash();
          else if (dialog === "m1") p.onLoadDemo();
          else p.onLoadM2GantryDemo();
        }}>{dialog === "crash" ? "开始测试" : "打开示例"}<ChevronRight size={14}/></button>
      </div>
    </Modal>}
  </>;
}
