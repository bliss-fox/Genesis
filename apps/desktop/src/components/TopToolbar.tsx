import { useMemo, useState } from "react";
import {
  Box, Boxes, ChevronRight, Download, FileJson, Hand, Keyboard,
  Layers, LoaderCircle, MousePointer2, PanelLeft, PanelRight, Redo2,
  RefreshCw, ShieldAlert, Undo2, Upload,
} from "lucide-react";
import type { KernelHealth, TauriKernelStatus } from "../ipc/client";
import type { AssemblyDocument, HistoryInfo } from "../types/engine";
import { Menu, Modal, Tool } from "./Controls";
import { assemblyName } from "./parts";
import { workspaces, type InspectorTab } from "./workspaces";

interface TopToolbarProps {
  health: KernelHealth | null;
  sidecarStatus: TauriKernelStatus | null;
  history: HistoryInfo | null;
  busy: boolean;
  dragMode: boolean;
  onLoadDemo: () => void;
  onLoadM2GantryDemo: () => void;
  onToggleDragMode: () => void;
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
  ["适应窗口", "Home"], ["翻转配合", "F"], ["旋转配合 90°", "R"],
  ["撤销", "Ctrl Z"], ["重做", "Ctrl Y"], ["退出专注视图", "Esc"],
];

export function TopToolbar(p: TopToolbarProps) {
  const [dialog, setDialog] = useState<"keys" | "m1" | "m2" | "crash" | null>(null);
  const { doc, history, busy, health, sidecarStatus } = p;
  const locked = busy || !health?.ok || !doc;
  const name = useMemo(() => doc && assemblyName(doc), [doc]);
  const halted = sidecarStatus?.circuit_open;
  const actions = [
    [Box, "STEP AP242", ".step", p.onExportStep],
    [Layers, "OpenUSD 场景", ".usda", p.onExportUsd],
    [Boxes, "二进制 glTF", ".glb", p.onExportGltf],
    [FileJson, "工程验真账单", ".json", p.onExportReport],
  ] as const;

  return <>
    <header className="top-toolbar">
      <div className="brand-mark">
        <svg width="32" height="34" viewBox="0 0 32 34" aria-hidden="true">
          <path fill="#2666ed" d="M16 0 31 8.5 16 17 1 8.5Z"/>
          <path fill="#fff" d="M16 6 20.6 8.5 16 11.1 11.4 8.5Z"/>
          <path fill="#194cce" d="M1 11.4 14.8 19.2V33L1 25.2Z"/>
          <path fill="#4c90ff" d="M31 11.4 17.2 19.2V25L31 17.2ZM31 20 17.2 27.7V33L31 25.2Z"/>
        </svg>装配引擎
      </div>
      <span className="rule" />
      <Menu label="装配与示例" className="document-button" trigger={<>
        <span className="truncate" title={doc?.name}>{name || "装配工作台"}</span>
        {doc && name !== doc.name && <span className="demo-label">{name === "混合装配" ? "含示例" : "示例"}</span>}
      </>}>
        <div className="menu-title">打开示例</div>
        <button disabled={locked} onClick={() => setDialog("m1")}><Box />执行器驱动总成<small>M1</small></button>
        <button disabled={locked} onClick={() => setDialog("m2")}><Boxes />双导轨龙门机构<small>M2</small></button>
        <hr />
        <button disabled={locked} onClick={p.onHotReload}><RefreshCw />重新加载外部 STEP</button>
      </Menu>
      <div className="history-tools">
        <Tool icon={Undo2} label="撤销 (Ctrl+Z)" disabled={locked || !history?.can_undo} onClick={p.onUndo} />
        <Tool icon={Redo2} label="重做 (Ctrl+Y)" disabled={locked || !history?.can_redo} onClick={p.onRedo} />
      </div>
      <div className="grow" />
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
      <button className="btn import-btn" disabled={locked} onClick={p.onImportStep}>
        <Upload size={16}/><span>导入 STEP</span>
      </button>
      <Menu label="导出" className="btn btn-primary" align="right" disabled={locked}
        trigger={<><Download size={16} />导出</>}>
        <div className="menu-title">导出当前装配</div>
        {actions.map(([Icon, label, extension, handler]) => <button key={extension} onClick={handler}>
          <Icon/>{label}<small>{extension}</small>
        </button>)}
      </Menu>
    </header>
    <nav aria-label="工作台工具" className="command-bar">
      <div className="commands">
        <button aria-pressed={!p.dragMode} disabled={p.dragMode && locked} onClick={() => p.dragMode && p.onToggleDragMode()}>
          <MousePointer2 size={17} />选择
        </button>
        <button aria-pressed={p.dragMode} disabled={locked} onClick={() => !p.dragMode && p.onToggleDragMode()}>
          <Hand size={17} />拖动
        </button>
        {(Object.keys(workspaces) as InspectorTab[]).map(key => {
          const { label, icon: Icon, title } = workspaces[key];
          return <div className="command" key={key}>
            {["snap", "l2", "stm"].includes(key) && <span className="rule"/>}
            <button aria-pressed={p.showRight && p.activeTab === key} onClick={() => p.onChangeTab(key)} title={title}>
              <Icon size={17} />{label}
            </button>
          </div>;
        })}
      </div>
      <div className="grow"/>
      <Tool icon={PanelLeft} label="装配侧栏" active={p.showLeft} onClick={p.onToggleLeft} />
      <Tool icon={PanelRight} label="工具侧栏" active={p.showRight} onClick={p.onToggleRight} />
    </nav>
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
