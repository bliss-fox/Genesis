import React, { useState } from "react";
import { AlertTriangle, ArrowUpFromLine, Pause, Play, ScanLine, SlidersHorizontal } from "lucide-react";
import "../simulation.css";
import { instanceName } from "../parts";
import type {
  AssemblyDocument,
  NarrowphasePairResult,
  CorridorReport,
  MechanismSolveResult,
  PartInstance,
  StaticVerificationReport,
  SweptVerificationReport,
} from "../../types/engine";

interface L2L3VerificationTabsProps {
  tab: "l2" | "l3" | null;
  doc: AssemblyDocument;
  selectedInst: PartInstance | null;
  busy: boolean;
  lastSolve: MechanismSolveResult | null;
  sweepPlaying: boolean;
  sweepFraction: number;
  staticReport: StaticVerificationReport | null;
  sweptReport: SweptVerificationReport | null;
  corridorReport: CorridorReport | null;
  onSolveKinematics: (driveTargets?: Record<string, number>) => void;
  onSweepKinematics: (driveJointId?: string) => void;
  onScrubDrive: (jointId: string, value: number, fraction: number) => void;
  onToggleSweepPlay: () => void;
  onToggleObstacle: () => void;
  onVerifyL3Static: () => void;
  onVerifyL3Swept: () => void;
  onVerifyL3Corridor: (instanceId: string, axis: [number, number, number], distanceMm: number) => void;
  onJumpToCollisionFrame: (stepIndex: number) => void;
}

const axes: Record<string, [number, number, number]> = {
  "+Z": [0, 0, 1],
  "-Z": [0, 0, -1],
  "+X": [1, 0, 0],
  "-X": [-1, 0, 0],
  "+Y": [0, 1, 0],
  "-Y": [0, -1, 0],
};

const pairLabels: Record<NarrowphasePairResult["status"], string> = {
  clear: "无干涉",
  touching: "接触",
  interference: "干涉",
  whitelisted_thread: "螺纹豁免",
  whitelisted_press_fit: "压配豁免",
};

const solveLabels: Record<string, string> = {
  solved: "已收敛",
  limit_clamped: "已限位",
  overconstrained_conflict: "过约束冲突",
  not_converged: "未收敛",
};

export const L2L3VerificationTabs: React.FC<L2L3VerificationTabsProps> = ({
  tab,
  doc,
  selectedInst,
  busy,
  lastSolve,
  sweepPlaying,
  sweepFraction,
  staticReport,
  sweptReport,
  corridorReport,
  onSolveKinematics,
  onSweepKinematics,
  onScrubDrive,
  onToggleSweepPlay,
  onToggleObstacle,
  onVerifyL3Static,
  onVerifyL3Swept,
  onVerifyL3Corridor,
  onJumpToCollisionFrame,
}) => {
  const [corridorAxisKey, setCorridorAxisKey] = useState("+Z");
  const [corridorDistMm, setCorridorDistMm] = useState(80);


  if (!tab) return null;
  const joints = Object.values(doc.kinematic_joints);
  const drive =
    joints.find((j) => j.is_driven && j.enabled) ??
    joints.find((j) => j.enabled && (j.joint_type === "prismatic" || j.joint_type === "revolute"));
  const obstacle = doc.instances["inst-obstacle"];
  const couplings = Object.values(doc.couplings);
  const reduction = lastSolve?.reduction;

  if (tab === "l2") {
    // Match the engine's sweep defaults for joints without explicit limits.
    const rotating = drive?.joint_type === "revolute";
    const lo = drive?.limit_min ?? 0;
    const hi = drive?.limit_max ?? (rotating ? 360 : 100);
    const unit = rotating ? "°" : "mm";
    const driveValue = lo + (hi - lo) * sweepFraction;

    return (
      <>
        <section className="card">
          <div className="card-title">
            <span className="sim-title"><SlidersHorizontal size={15} />约束分析</span>
            <span className="chip">{joints.length} 个运动副</span>
          </div>
          <div className="field-grid">
            <button className="btn btn-primary" disabled={busy} onClick={() => onSolveKinematics()}>
              求解自由度
            </button>
            <button className="btn" disabled={busy || !drive} onClick={() => onSweepKinematics(drive?.joint_id)}>
              全行程扫掠
            </button>
          </div>
          {lastSolve && reduction ? (
            <>
              <div className="sim-row">
                <span className={`chip ${lastSolve.converged && reduction.is_consistent ? "chip-ok" : "chip-err"}`}>
                  {solveLabels[lastSolve.status] ?? lastSolve.status}
                </span>
                <strong>{reduction.actual_dof} 个自由度</strong>
              </div>
              <dl className="sim-metrics">
                <dt>矩阵秩 / 变量 / 方程</dt>
                <dd>{reduction.numerical_rank} / {reduction.total_variables} / {reduction.total_equations}</dd>
                <dt>已消除虚约束</dt><dd>{reduction.virtual_redundant_count}</dd>
                <dt>过约束冲突</dt><dd>{reduction.overconstraint_conflict_count}</dd>
                <dt>最大残差</dt><dd>{lastSolve.max_residual_mm.toFixed(5)} mm</dd>
              </dl>
              {reduction.overconstraint_conflicts.map((conflict) => (
                <p key={conflict.conflict_index} className="sim-warning">
                  <AlertTriangle size={13} /> {conflict.message}
                </p>
              ))}
            </>
          ) : (
            <p className="muted">求解后可查看自由度、冗余约束和冲突。</p>
          )}
        </section>

        {drive ? (
          <section className="card">
            <div className="card-title">
              <span>驱动行程</span>
              <span className="chip chip-accent">{Math.round(sweepFraction * 100)}%</span>
            </div>
            <div className="muted">{drive.label || drive.joint_id}</div>
            <input
              type="range"
              aria-label="驱动行程"
              min={lo}
              max={hi}
              step={(hi - lo) / 100}
              value={driveValue}
              disabled={busy || hi <= lo}
              onChange={(e) => {
                const value = e.target.valueAsNumber;
                onScrubDrive(drive.joint_id, value, (value - lo) / (hi - lo));
              }}
            />
            <div className="sim-row">
              <span><strong>{driveValue.toFixed(1)} {unit}</strong> <span className="muted">({lo} – {hi})</span></span>
              <button className="btn btn-xs" disabled={busy && !sweepPlaying} onClick={onToggleSweepPlay}>
                {sweepPlaying ? <Pause size={13} /> : <Play size={13} />}
                {sweepPlaying ? "暂停" : "播放行程"}
              </button>
            </div>

            {lastSolve && Object.keys(lastSolve.joint_coordinates).length > 0 && (
              <details className="sim-details">
                <summary>上次求解的运动副坐标</summary>
                <dl className="sim-metrics">
                  {Object.entries(lastSolve.joint_coordinates).map(([id, value]) => {
                    const type = doc.kinematic_joints[id]?.joint_type;
                    const angle = ["revolute", "cylindrical", "normal_angle_limit"].includes(type);
                    return (
                      <React.Fragment key={id}>
                        <dt>{id}</dt><dd>{value.toFixed(2)} {angle ? "°" : "mm"}</dd>
                      </React.Fragment>
                    );
                  })}
                </dl>
              </details>
            )}
          </section>
        ) : (
          <section className="card">
            <div className="card-title">驱动行程</div>
            <p className="muted">未找到可用的驱动副。可打开双导轨龙门示例，拖动滑块或播放全行程。</p>
          </section>
        )}

        <section className="card">
          <div className="card-title">相位耦合<span className="chip">{couplings.length}</span></div>
          {couplings.length === 0 ? (
            <p className="muted">当前装配未定义丝杠、同步带或齿轮耦合。</p>
          ) : (
            couplings.map((c) => (
              <div key={c.coupling_id} className="sim-row">
                <span>{c.label || c.coupling_id}</span>
                <span className="chip chip-accent">
                  {c.coupling_type === "screw" ? `导程 ${c.lead_mm} mm` : `传动比 ${c.ratio}`}
                </span>
              </div>
            ))
          )}
          {obstacle && (
            <button className="btn" disabled={busy} onClick={onToggleObstacle}>
              {obstacle.visible ? "隐藏示例障碍支架" : "显示示例障碍支架"}
            </button>
          )}
        </section>
      </>
    );
  }

  const report = sweptReport ?? staticReport;
  const reportAxis = corridorReport && Object.keys(axes).find((name) =>
    axes[name].every((v, i) => v === corridorReport.axis_world[i])
  );
  const partName = (id: string) => doc.instances[id] ? instanceName(doc, doc.instances[id]) : id;

  return (
    <>
      <section className="card">
        <div className="card-title">
          <span className="sim-title"><ScanLine size={15} />干涉检查</span>
          {!report && <span className="chip">未检查</span>}
        </div>
        <div className="field-grid">
          <button className="btn btn-primary" disabled={busy} onClick={onVerifyL3Static}>静态干涉</button>
          <button className="btn" disabled={busy || !drive} onClick={onVerifyL3Swept}>全行程干涉</button>
        </div>
        {!drive && <p className="muted">全行程检查需要可用的驱动副。</p>}

        {report && (
          <>
            <div className="sim-row">
              <strong>{sweptReport ? `全行程 · ${sweptReport.frames_checked} 帧` : "静态检查"}</strong>
              <span className={`chip ${report.passed ? "chip-ok" : "chip-err"}`}>
                {report.passed ? "通过" : `未通过 · ${report.interference_count} 处干涉`}
              </span>
            </div>
            <p className="muted">
              {report.broadphase_candidate_count} 对候选 · {report.whitelisted_count} 对豁免 · {report.elapsed_ms.toFixed(1)} ms
            </p>
            {report.pairs.map((pair, index) => {
              const frame = pair.frame_index;
              const content = (
                <>
                  <span className="sim-row">
                    <span>{partName(pair.instance_a_id)} ↔ {partName(pair.instance_b_id)}</span>
                    <span className={`chip ${pair.is_failure ? "chip-err" : pair.status.startsWith("whitelisted") ? "chip-accent" : ""}`}>
                      {pairLabels[pair.status] ?? pair.status}
                    </span>
                  </span>
                  <span className="muted">
                    {pair.interference_volume_mm3 > 0
                      ? `体积 ${pair.interference_volume_mm3.toFixed(2)} mm³`
                      : `间距 ${pair.min_distance_mm.toFixed(3)} mm`}
                    {pair.fraction !== null && ` · 行程 ${Math.round(pair.fraction * 100)}%`}
                    {frame !== null && <span className="sim-link"> 定位帧 ↗</span>}
                  </span>
                  {pair.whitelist_reason && <span className="muted">{pair.whitelist_reason}</span>}
                </>
              );
              const title = `${pair.instance_a_id} ↔ ${pair.instance_b_id}`;
              return frame === null ? (
                <div key={index} className="sim-pair" title={title}>{content}</div>
              ) : (
                <button key={index} className="sim-pair" title={title} disabled={busy} onClick={() => onJumpToCollisionFrame(frame)}>
                  {content}
                </button>
              );
            })}
          </>
        )}
      </section>

      <section className="card">
        <div className="card-title">
          <span className="sim-title"><ArrowUpFromLine size={15} />轴向插装走廊</span>
          {!corridorReport && <span className="chip">未检查</span>}
        </div>
        <div className="muted">目标零件　<strong>{selectedInst ? partName(selectedInst.instance_id) : "请选择零件"}</strong></div>
        <div className="field-grid">
          <div className="field">
            <label htmlFor="corridor-axis">退出方向</label>
            <select id="corridor-axis" value={corridorAxisKey} onChange={(e) => setCorridorAxisKey(e.target.value)}>
              {Object.keys(axes).map((name) => <option key={name}>{name}</option>)}
            </select>
          </div>
          <div className="field">
            <label htmlFor="corridor-distance">退出距离 (mm)</label>
            <input
              id="corridor-distance"
              type="number"
              min="0"
              value={corridorDistMm}
              onChange={(e) => setCorridorDistMm(Number(e.target.value))}
            />
          </div>
        </div>
        <button
          className="btn"
          disabled={busy || !selectedInst || corridorDistMm <= 0}
          onClick={() => selectedInst && onVerifyL3Corridor(selectedInst.instance_id, axes[corridorAxisKey], corridorDistMm)}
        >
          检查可插装性
        </button>
        {corridorReport && (
          <>
            <div className="sim-row">
              <span>上次检查</span>
              <span className={`chip ${corridorReport.insertable ? "chip-ok" : "chip-err"}`}>
                {corridorReport.insertable ? "可插装" : `受阻 · ${corridorReport.obstructions.length} 处`}
              </span>
            </div>
            <p className="muted">
              {partName(corridorReport.instance_id)} · {reportAxis ?? corridorReport.axis_world.join(", ")} · {corridorReport.retreat_distance_mm} mm
            </p>
            {corridorReport.obstructions.map((o, index) => (
              <div key={index} className="sim-row">
                <span>{partName(o.blocking_instance_id)}</span>
                <span className="chip chip-err">{o.distance_along_axis_mm.toFixed(1)} mm</span>
              </div>
            ))}
          </>
        )}
      </section>
    </>
  );
};
