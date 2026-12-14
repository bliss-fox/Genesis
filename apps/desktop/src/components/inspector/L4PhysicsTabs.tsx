import React, { useState } from "react";
import "../simulation.css";
import { Cpu, Server, Zap } from "lucide-react";
import type {
  ComputeCapabilities,
  L4ADynamicsResult,
  L4BInsertionResult,
  L4BMonteCarloResult,
  PartDefinition,
  PortDatum,
} from "../../types/engine";
import { InsertionForceChart, MonteCarloScatterChart } from "../InsertionForceChart";
import { describeDrive, trialIssue } from "../review";
import { MotorTorqueChart } from "../MotorTorqueChart";

interface L4PhysicsTabsProps {
  tab: "l4a" | "l4b" | null;
  selectedDef: PartDefinition | null;
  selectedPort: PortDatum | null;
  busy: boolean;
  dynamicsResult: L4ADynamicsResult | null;
  driveType?: string;
  dynamicsFrameIdx: number;
  computeCaps: ComputeCapabilities | null;
  l4bInsertion: L4BInsertionResult | null;
  l4bMonteCarlo: L4BMonteCarloResult | null;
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

const outcomes = {
  inserted_smooth: "顺利插入",
  missed_chamfer: "未进入导向倒角",
  jammed: "卡阻",
  force_exceeded: "插入力超限",
};

interface NumberFieldProps {
  label: string;
  value: number;
  step: number;
  min?: number;
  max?: number;
  onChange: (value: number) => void;
}

function NumberField({ label, value, onChange, ...limits }: NumberFieldProps) {
  const id = React.useId();
  return (
    <div className="field">
      <label htmlFor={id}>{label}</label>
      <input id={id} type="number" {...limits} value={value} onChange={(e) => onChange(Number(e.target.value))} />
    </div>
  );
}

function useRevealResult(result: L4ADynamicsResult | L4BInsertionResult | L4BMonteCarloResult | null) {
  const section = React.useRef<HTMLElement>(null);
  const previous = React.useRef(result);
  React.useEffect(() => {
    if (result && previous.current !== result) section.current?.scrollIntoView({ block: "start" });
    previous.current = result;
  }, [result]);
  return section;
}

export const L4PhysicsTabs: React.FC<L4PhysicsTabsProps> = ({
  tab,
  selectedDef,
  selectedPort,
  busy,
  dynamicsResult,
  driveType,
  dynamicsFrameIdx,
  computeCaps,
  l4bInsertion,
  l4bMonteCarlo,
  onRunL4ADynamics,
  onRunL4BInsertion,
  onRunL4BMonteCarlo,
  onConfigureRemoteOffload,
}) => {
  const [motorPreset, setMotorPreset] = useState("servo_400w_standard");
  const [dynProfile, setDynProfile] = useState("trapezoidal");
  const [dynMoveTime, setDynMoveTime] = useState(0.45);
  const [dynPayloadKg, setDynPayloadKg] = useState(5.0);
  const [dynPayloadY, setDynPayloadY] = useState(85.0);
  const [dynProcessN, setDynProcessN] = useState(30.0);

  const [holeDiamMm, setHoleDiamMm] = useState(14.018);
  const [pegDiamMm, setPegDiamMm] = useState(13.994);
  const [holeChamferMm, setHoleChamferMm] = useState(1.0);
  const [pegChamferMm, setPegChamferMm] = useState(0.8);
  const [initOffX, setInitOffX] = useState(0.35);
  const [initOffY, setInitOffY] = useState(0.25);
  const [initTiltX, setInitTiltX] = useState(1.2);
  const [contactMu, setContactMu] = useState(0.14);
  const [preferGpu, setPreferGpu] = useState(true);
  const [injectL4A, setInjectL4A] = useState(true);
  const [mcTrials, setMcTrials] = useState(512);
  const [lanUrl, setLanUrl] = useState<string | null>(null);
  const [lanToken, setLanToken] = useState("");
  const dynamicsSection = useRevealResult(dynamicsResult);
  const trialSection = useRevealResult(l4bInsertion);
  const samplingSection = useRevealResult(l4bMonteCarlo);

  if (!tab) return null;
  if (tab === "l4a") {
    const type = dynamicsResult?.drive_joint_type ?? driveType;
    const drive = describeDrive(type);
    const env = dynamicsResult?.motor_envelope;
    const frame = dynamicsResult?.frames[dynamicsFrameIdx];
    const invalidLoad = dynMoveTime < 0.05 || dynPayloadKg < 0;

    return (
      <>
        <section className="card">
          <div className="card-title">
            <span className="sim-title"><Zap size={15} />驱动与负载</span>
            <span className="chip">{drive.name}</span>
          </div>
          <div className="field">
            <label htmlFor="servo-preset">伺服电机 · 额定 / 峰值扭矩</label>
            <select id="servo-preset" value={motorPreset} onChange={(e) => setMotorPreset(e.target.value)}>
              <option value="servo_100w_compact">100 W 紧凑型 · 0.32 / 0.96 N·m</option>
              <option value="servo_400w_standard">400 W 标准型 · 1.27 / 3.82 N·m</option>
              <option value="servo_750w_heavy">750 W 重载型 · 2.39 / 7.16 N·m</option>
            </select>
          </div>
          <div className="field-grid">
            <div className="field">
              <label htmlFor="drive-profile">运动曲线</label>
              <select id="drive-profile" value={dynProfile} onChange={(e) => setDynProfile(e.target.value)}>
                <option value="trapezoidal">梯形</option>
                <option value="s_curve">S 曲线</option>
                <option value="triangular">三角形</option>
              </select>
            </div>
            <NumberField label="单程时间 (s)" step={0.01} min={0.05} value={dynMoveTime} onChange={setDynMoveTime} />
            <NumberField label="负载质量 (kg)" step={0.5} min={0} value={dynPayloadKg} onChange={setDynPayloadKg} />
            <NumberField label="工艺阻力 (N)" step={5} value={dynProcessN} onChange={setDynProcessN} />
            <NumberField label="悬臂偏移 Y (mm)" step={10} value={dynPayloadY} onChange={setDynPayloadY} />
            <div className="field">
              <label htmlFor="load-z">悬臂偏移 Z (mm)</label>
              <input id="load-z" type="number" value={90} readOnly />
            </div>
          </div>
          {invalidLoad && <p className="sim-warning">单程时间至少 0.05 s，负载质量不能为负数。</p>}
          <button
            className="btn btn-primary"
            disabled={busy || invalidLoad}
            onClick={() =>
              onRunL4ADynamics({
                motor_preset_id: motorPreset,
                profile: dynProfile,
                move_time_s: dynMoveTime,
                payload_mass_kg: dynPayloadKg,
                payload_offset_local_mm: [0, dynPayloadY, 90],
                process_opposing_force_n: dynProcessN,
                steps: 45,
              })
            }
          >
            运行动力学仿真
          </button>
          {!type && <p className="sim-note">请在运动面板启用平移副或旋转副作为驱动。</p>}
          {env && <p className="muted">以下为上次仿真结果，修改参数后请重新运行。</p>}
        </section>

        {dynamicsResult && env && (
          <section className="card" ref={dynamicsSection}>
            <div className="card-title">
              <span>电机扭矩包络</span>
              <span className={`chip ${env.status === "pass" ? "chip-ok" : env.status === "warning" ? "chip-warn" : "chip-err"}`}>
                {{ pass: "通过", warning: "警告", fail: "未通过" }[env.status]} · RMS {env.rms_utilization_pct.toFixed(0)}%
              </span>
            </div>
            <div className="muted">{env.motor.rated_power_w} W · {drive.name} · {dynamicsResult.total_duration_s.toFixed(2)} s</div>
            <MotorTorqueChart envelope={env} activeFrameIndex={dynamicsFrameIdx} />
            <dl className="sim-metrics">
              <dt>有效 / 峰值扭矩</dt><dd>{env.rms_torque_nm.toFixed(3)} / {env.peak_torque_nm.toFixed(3)} N·m</dd>
              <dt>最高转速</dt><dd>{env.peak_speed_rpm.toFixed(0)} rpm</dd>
              <dt>峰值功率</dt><dd>{env.peak_power_w.toFixed(1)} W</dd>
              <dt>运动总质量</dt><dd>{dynamicsResult.total_translating_mass_kg.toFixed(2)} kg</dd>
              <dt>折算到电机的惯量</dt><dd>{(dynamicsResult.equivalent_motor_inertia_kg_m2 * 1e4).toFixed(2)} kg·cm²</dd>
            </dl>
            {env.diagnostics.length > 0 && (
              <details className="sim-details" open={env.status !== "pass"}>
                <summary>校核详情 · {env.diagnostics.length} 条</summary>
                {env.diagnostics.map((d, i) => <p key={i} className={d.startsWith("FAIL") ? "sim-warning" : "sim-note"}>{d}</p>)}
              </details>
            )}
          </section>
        )}
        {dynamicsResult && frame && (
          <section className="card">
            <div className="card-title">
              <span>支承反力</span>
              <span className="chip chip-accent">{frame.time_s.toFixed(3)} s</span>
            </div>
            <div className="sim-row">
              <span className="muted">{drive.coordinate}</span>
              <strong className="mono">{frame.stroke_mm.toFixed(2)} {drive.unit}</strong>
            </div>
            <div className="muted">Z 向反力 / 法向载荷</div>
            <dl className="sim-metrics">
              {frame.bushing.reactions.map((r) => (
                <React.Fragment key={r.support_id}>
                  <dt title={r.label}>{r.support_id}</dt>
                  <dd>{r.reaction_force_world_n[2].toFixed(1)} / {r.normal_load_n.toFixed(1)} N</dd>
                </React.Fragment>
              ))}
            </dl>
            <div className="sim-row">
              <span>末端最大偏移</span>
              <strong>{dynamicsResult.max_tip_deflection_um.toFixed(2)} µm</strong>
            </div>
            <details className="sim-details">
              <summary>可用于插装试算的末端偏差</summary>
              <div className="muted mono">
                Δx = [{dynamicsResult.l4b_handoff_deflection_mm.map((v) => (v * 1000).toFixed(2)).join(", ")}] µm<br />
                Δθ = [{dynamicsResult.l4b_handoff_tilt_mrad.map((v) => v.toFixed(3)).join(", ")}] mrad
              </div>
            </details>
          </section>
        )}
      </>
    );
  }

  const request = {
    definition_id: selectedDef?.definition_id ?? null,
    port_uuid: selectedPort?.port_uuid ?? null,
    inject_l4a_deflection: injectL4A,
    config: {
      hole_diameter_mm: holeDiamMm,
      peg_diameter_mm: pegDiamMm,
      hole_chamfer_mm: holeChamferMm,
      peg_chamfer_mm: pegChamferMm,
      init_offset_x_mm: initOffX,
      init_offset_y_mm: initOffY,
      init_tilt_x_mrad: initTiltX,
      init_tilt_y_mrad: initTiltX * 0.5,
      friction_mu: contactMu,
      prefer_gpu: preferGpu,
    },
  };
  const fitIssue = trialIssue(request.config);
  const invalidCount = !Number.isInteger(mcTrials) || mcTrials < 16 || mcTrials > 4096;
  const enabled = computeCaps?.remote_offload_enabled;
  const endpoint = lanUrl ?? computeCaps?.remote_compute_url ?? "";
  const remoteStatus = computeCaps?.remote_status;

  return (
    <>
      <section className="card">
        <div className="card-title">
          <span className="sim-title"><Cpu size={15} />轴孔插装试算</span>
          <span className="chip">{enabled ? "远程计算" : computeCaps?.local_device ?? "设备待确认"}</span>
        </div>
        <p className="sim-note">
          {selectedPort ? `所选接口为${selectedPort.name}。` : "未选择接口。"}
          孔径、轴径与倒角使用下方输入值，默认值为示例，请按设计尺寸核对。
        </p>
        <div className="field-grid">
          <NumberField label="孔径 (mm)" step={0.001} min={0.001} value={holeDiamMm} onChange={setHoleDiamMm} />
          <NumberField label="轴径 (mm)" step={0.001} min={0.001} value={pegDiamMm} onChange={setPegDiamMm} />
          <NumberField label="孔口倒角 (mm)" step={0.1} min={0} value={holeChamferMm} onChange={setHoleChamferMm} />
          <NumberField label="轴端倒角 (mm)" step={0.1} min={0} value={pegChamferMm} onChange={setPegChamferMm} />
          <NumberField label="偏移 X (mm)" step={0.05} value={initOffX} onChange={setInitOffX} />
          <NumberField label="偏移 Y (mm)" step={0.05} value={initOffY} onChange={setInitOffY} />
          <NumberField label="倾角 X (mrad)" step={0.5} value={initTiltX} onChange={setInitTiltX} />
          <NumberField label="摩擦系数 μ" step={0.01} min={0.01} value={contactMu} onChange={setContactMu} />
        </div>
        <p className="muted">Y 向倾角按 X 向的 50% 计算。</p>
        {fitIssue && <p className="sim-warning">{fitIssue}</p>}
        <div className="sim-checks">
          <label>
            <input type="checkbox" checked={injectL4A} onChange={(e) => setInjectL4A(e.target.checked)} />
            引入动力学偏差
          </label>
          <label>
            <input type="checkbox" checked={preferGpu} onChange={(e) => setPreferGpu(e.target.checked)} />
            优先使用 GPU
          </label>
        </div>
        {injectL4A && !dynamicsResult && <p className="muted">如需引入偏差，请先运行动力学仿真。</p>}
        {injectL4A && dynamicsResult && !selectedPort && <p className="muted">未指定接口时，偏差按世界坐标 X、Y 方向引入。</p>}
        <button className="btn btn-primary" disabled={busy || !!fitIssue} onClick={() => onRunL4BInsertion(request)}>
          运行插装试算
        </button>
        <div className="field-grid" style={{ alignItems: "end" }}>
          <NumberField label="抽样次数" step={1} min={16} max={4096} value={mcTrials} onChange={setMcTrials} />
          <button
            className="btn"
            disabled={busy || !!fitIssue || invalidCount}
            onClick={() =>
              onRunL4BMonteCarlo({
                ...request,
                num_trials: mcTrials,
                sigma_offset_mm: 0.22,
                sigma_tilt_mrad: 1.4,
              })
            }
          >
            蒙特卡洛分析
          </button>
        </div>
        {invalidCount && <p className="sim-warning">抽样次数应为 16 至 4096 的整数。</p>}
        <p className="muted">抽样标准差为偏移 0.22 mm、倾角 1.4 mrad。</p>
      </section>

      {l4bInsertion && (
        <section className="card" ref={trialSection}>
          <div className="card-title">
            上次插装试算
            <span className={`chip ${l4bInsertion.passed ? "chip-ok" : "chip-err"}`}>
              {outcomes[l4bInsertion.outcome] ?? l4bInsertion.outcome}
            </span>
          </div>
          <span className="muted">
            孔径 {l4bInsertion.config.hole_diameter_mm} mm · 轴径 {l4bInsertion.config.peg_diameter_mm} mm
          </span>
          <InsertionForceChart result={l4bInsertion} />
          <dl className="sim-metrics">
            <dt>峰值插入力</dt><dd>{l4bInsertion.peak_insertion_force_n.toFixed(1)} N</dd>
            <dt>最终深度</dt><dd>{l4bInsertion.final_depth_mm.toFixed(1)} mm</dd>
            <dt>直径间隙</dt><dd>{l4bInsertion.diametral_clearance_um.toFixed(1)} µm</dd>
            {l4bInsertion.l4a_deflection_injected !== undefined && (
              <><dt>动力学偏差</dt><dd>{l4bInsertion.l4a_deflection_injected ? "已引入" : "未引入"}</dd></>
            )}
          </dl>
          <div className="muted">
            {l4bInsertion.executed_on} · {l4bInsertion.elapsed_ms.toFixed(1)} ms
            {l4bInsertion.roi && ` · ROI ${l4bInsertion.roi.grid_shape.join("×")}`}
          </div>
          {l4bInsertion.fallback_note && <p className="sim-warning">{l4bInsertion.fallback_note}</p>}
          <p className={l4bInsertion.passed ? "sim-note" : "sim-warning"}>{l4bInsertion.diagnosis}</p>
        </section>
      )}

      {l4bMonteCarlo && (
        <section className="card" ref={samplingSection}>
          <div className="card-title">
            上次抽样良率 · {l4bMonteCarlo.num_trials} 次
            <span className="chip chip-accent">{l4bMonteCarlo.yield_pct.toFixed(1)}%</span>
          </div>
          <MonteCarloScatterChart mc={l4bMonteCarlo} />
          <dl className="sim-metrics">
            {Object.entries(l4bMonteCarlo.counts).map(([key, value]) => (
              <React.Fragment key={key}>
                <dt>{outcomes[key as keyof typeof outcomes] ?? key}</dt><dd>{value}</dd>
              </React.Fragment>
            ))}
            <dt>峰值插入力 P95</dt><dd>{l4bMonteCarlo.peak_force_p95_n} N</dd>
          </dl>
          <p className="muted">{l4bMonteCarlo.executed_on} · {l4bMonteCarlo.elapsed_ms.toFixed(1)} ms</p>
          {l4bMonteCarlo.fallback_note && <p className="sim-warning">{l4bMonteCarlo.fallback_note}</p>}
        </section>
      )}

      <section className="card">
        <div className="card-title">
          <span className="sim-title"><Server size={15} />计算节点</span>
          <span className="chip">{!computeCaps ? "待确认" : enabled ? "远程已启用" : "本机"}</span>
        </div>
        {computeCaps && <p className="muted">本机 · {computeCaps.local_backend}</p>}
        {remoteStatus && (
          <p className="muted">
            {remoteStatus.reachable ? `远程在线 · ${remoteStatus.device ?? remoteStatus.url}` : "远程节点不可达"}
          </p>
        )}
        <div className="field">
          <label htmlFor="node-url">局域网节点地址</label>
          <input
            id="node-url"
            type="url"
            placeholder="http://192.168.1.50:18430"
            disabled={enabled}
            value={endpoint}
            onChange={(e) => setLanUrl(e.target.value)}
          />
        </div>
        <div className="field">
          <label htmlFor="node-token">访问令牌（可选）</label>
          <input
            id="node-token"
            type="password"
            placeholder="X-Asmk-Offload-Token"
            disabled={enabled}
            value={lanToken}
            onChange={(e) => setLanToken(e.target.value)}
          />
        </div>
        <button
          className="btn"
          disabled={busy || (!enabled && !endpoint.trim())}
          onClick={() => onConfigureRemoteOffload(endpoint.trim(), !enabled, lanToken.trim() || null)}
        >
          {enabled ? "切换至本机计算" : "启用远程计算"}
        </button>
      </section>
    </>
  );
};
