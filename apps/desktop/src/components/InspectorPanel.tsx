import React from "react";
import { History, PanelRightClose } from "lucide-react";
import { ManualMate, type PreviewTargets } from "./ManualMate";
import { JointEditor, type JointInput } from "./JointEditor";
import { modeFor, tabsFor, type MateRequest } from "./workflow";
import { workspaces, type InspectorTab } from "./workspaces";
import { Tool } from "./Controls";
import { instanceName } from "./parts";
import type {
  ComputeCapabilities,
  CorridorReport,
  EngineStateSnapshot,
  L4ADynamicsResult,
  L4BInsertionResult,
  L4BMonteCarloResult,
  MechanismSolveResult,
  NarrowphasePairResult,
  PickedTarget,
  PortDatum,
  StaticVerificationReport,
  SweptVerificationReport,
} from "../types/engine";
import { L1EditAndSnapTabs } from "./inspector/L1EditAndSnapTabs";
import { L2L3VerificationTabs } from "./inspector/L2L3VerificationTabs";
import { L4PhysicsTabs } from "./inspector/L4PhysicsTabs";



interface InspectorPanelProps {
  snapshot: EngineStateSnapshot | null;
  activeTab: InspectorTab;
  onClose: () => void;
  selectedInstanceId: string | null;
  selectedPortUuid: string | null;
  pickedTarget: PickedTarget | null;
  busy: boolean;
  lastSolve: MechanismSolveResult | null;
  sweepPlaying: boolean;
  sweepFraction: number;
  staticReport: StaticVerificationReport | null;
  sweptReport: SweptVerificationReport | null;
  corridorReport: CorridorReport | null;
  dynamicsResult: L4ADynamicsResult | null;
  dynamicsFrameIdx: number;
  computeCaps: ComputeCapabilities | null;
  l4bInsertion: L4BInsertionResult | null;
  l4bMonteCarlo: L4BMonteCarloResult | null;
  onSnapMate: (params: MateRequest) => void;
  onTargets: PreviewTargets;
  onPreviewMate: (params: MateRequest) => void;
  onChangeTab: (tab: InspectorTab) => void;
  onFocusInstances: (ids: string[]) => void;
  onAddJoint: (joint: JointInput) => Promise<boolean>;
  driveType?: string;
  selectedPair: NarrowphasePairResult | null;
  sweepConverged: boolean | null;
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
  onSolveKinematics: (driveTargets?: Record<string, number>) => void;
  onSweepKinematics: (driveJointId?: string) => void;
  onScrubDrive: (jointId: string, value: number, fraction: number) => void;
  onToggleSweepPlay: () => void;
  onToggleObstacle: () => void;
  onVerifyL3Static: () => void;
  onVerifyL3Swept: () => void;
  onVerifyL3Corridor: (instanceId: string, axis: [number, number, number], distanceMm: number) => void;
  onInspectPair: (pair: NarrowphasePairResult) => void;
  onRunL4ADynamics: (config: Record<string, unknown>) => void;
  onRunL4BInsertion: (params: {
    config: Record<string, unknown>;
    definition_id?: string | null;
    port_uuid?: string | null;
    inject_l4a_deflection: boolean;
  }) => void;
  onRunL4BMonteCarlo: (params: {
    config: Record<string, unknown>;
    definition_id?: string | null;
    port_uuid?: string | null;
    num_trials: number;
    sigma_offset_mm: number;
    sigma_tilt_mrad: number;
    inject_l4a_deflection: boolean;
  }) => void;
  onConfigureRemoteOffload: (url: string | null, enabled: boolean, authToken?: string | null) => void;
}

export const InspectorPanel: React.FC<InspectorPanelProps> = (props) => {
  const { snapshot, activeTab, selectedInstanceId, selectedPortUuid } = props;
  const doc = snapshot?.document ?? null;
  const selectedInst = selectedInstanceId && doc ? doc.instances[selectedInstanceId] : null;
  const selectedDef = selectedInst && doc ? doc.definitions[selectedInst.definition_id] : null;
  const selectedPort: PortDatum | null =
    selectedDef?.ports.find((p) => p.port_uuid === selectedPortUuid) ?? selectedDef?.ports[0] ?? null;

  const scroll = React.useRef<HTMLDivElement>(null);
  React.useLayoutEffect(() => { scroll.current?.scrollTo(0, 0); }, [activeTab, activeTab === "snap" ? selectedInstanceId : null]);
  const { title } = workspaces[activeTab];
  return (
    <aside className="side-panel right" aria-label={title}>
      <div className="panel-header">
        <nav className="tool-tabs" aria-label="场景工具">
          {tabsFor[modeFor(activeTab)].map(key => <button key={key} title={workspaces[key].title}
            aria-pressed={activeTab === key} onClick={() => props.onChangeTab(key)}>
            {workspaces[key].label}
          </button>)}
        </nav>
        <Tool label="收起工具侧栏" icon={PanelRightClose} onClick={props.onClose}/>
      </div>
      {(activeTab === "edit" || activeTab === "ports" || activeTab === "stack") && selectedInst && doc &&
        <div className="selection-heading truncate" title={selectedInst.name}>
          当前零件　<b>{instanceName(doc, selectedInst)}</b>
        </div>}
      <div className="panel-scroll" ref={scroll}>
        {!snapshot && <div className="empty-state">连接内核后可使用{title}</div>}
        {activeTab === "snap" && doc && <ManualMate key={JSON.stringify([doc.document_id, doc.revision, selectedInstanceId, selectedPortUuid])}
          doc={doc} selected={selectedInst} port={selectedPortUuid} busy={props.busy}
          onTargets={props.onTargets} onPreview={props.onPreviewMate}/>}
        {snapshot && (
          <L1EditAndSnapTabs
            tab={activeTab === "snap" || activeTab === "edit" || activeTab === "stack" || activeTab === "ports" ? activeTab : null}
            snapshot={snapshot}
            selectedInst={selectedInst}
            selectedDef={selectedDef}
            selectedPort={selectedPort}
            pickedTarget={props.pickedTarget}
            busy={props.busy}
            onSnapMate={props.onSnapMate}
            onPreviewMate={props.onPreviewMate}
            onFocusInstances={props.onFocusInstances}
            onProjectHolesAndFasteners={props.onProjectHolesAndFasteners}
            onAddModifier={props.onAddModifier}
            onCreateStockBridge={props.onCreateStockBridge}
            onToggleModifier={props.onToggleModifier}
            onRemoveModifier={props.onRemoveModifier}
            onCreatePortFromFace={props.onCreatePortFromFace}
            onUpdateStiffness={props.onUpdateStiffness}
          />
        )}

        {doc && (
          activeTab === "l2" && <JointEditor key={doc.document_id} doc={doc} selected={selectedInst} selectedPort={selectedPortUuid}
            busy={props.busy} onAddJoint={props.onAddJoint}/>
        )}
        {doc && (
          <L2L3VerificationTabs
            tab={activeTab === "l2" || activeTab === "l3" ? activeTab : null}
            doc={doc}
            selectedInst={selectedInst}
            busy={props.busy}
            lastSolve={props.lastSolve}
            sweepPlaying={props.sweepPlaying}
            sweepFraction={props.sweepFraction}
            staticReport={props.staticReport}
            sweptReport={props.sweptReport}
            corridorReport={props.corridorReport}
            onSolveKinematics={props.onSolveKinematics}
            onSweepKinematics={props.onSweepKinematics}
            onScrubDrive={props.onScrubDrive}
            onToggleSweepPlay={props.onToggleSweepPlay}
            onToggleObstacle={props.onToggleObstacle}
            onVerifyL3Static={props.onVerifyL3Static}
            onVerifyL3Swept={props.onVerifyL3Swept}
            onVerifyL3Corridor={props.onVerifyL3Corridor}
            selectedPair={props.selectedPair}
            sweepConverged={props.sweepConverged}
            onInspectPair={props.onInspectPair}
          />
        )}

        {doc && (
          <L4PhysicsTabs
            driveType={props.driveType}
            tab={activeTab === "l4a" || activeTab === "l4b" ? activeTab : null}
            selectedDef={selectedDef}
            selectedPort={selectedPortUuid === selectedPort?.port_uuid ? selectedPort : null}
            busy={props.busy}
            dynamicsResult={props.dynamicsResult}
            dynamicsFrameIdx={props.dynamicsFrameIdx}
            computeCaps={props.computeCaps}
            l4bInsertion={props.l4bInsertion}
            l4bMonteCarlo={props.l4bMonteCarlo}
            onRunL4ADynamics={props.onRunL4ADynamics}
            onRunL4BInsertion={props.onRunL4BInsertion}
            onRunL4BMonteCarlo={props.onRunL4BMonteCarlo}
            onConfigureRemoteOffload={props.onConfigureRemoteOffload}
          />
        )}

        {activeTab === "stm" && snapshot && (
          <div className="card">
            <div className="card-title">
              <span>事务记录</span>
              <span className="chip chip-ok">rev {snapshot.history.current_revision}</span>
            </div>
            <div className="muted">
              {snapshot.history.undo_depth} 步可撤销 · {snapshot.history.redo_depth} 步可重做
            </div>
            {[...snapshot.history.entries].reverse().map((e) => (
              <div key={e.tx_id} className="port-row" style={{ cursor: "default" }}>
                <span style={{ display: "flex", alignItems: "center", gap: 5 }}>
                  <History size={14} />
                  <span>{e.label}</span>
                </span>
                <span className="chip">r{e.revision}</span>
              </div>
            ))}
          </div>
        )}
      </div>
    </aside>
  );
};
