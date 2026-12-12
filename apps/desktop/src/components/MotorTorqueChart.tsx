import React from "react";
import type { MotorEnvelopeReport } from "../types/engine";

interface MotorTorqueChartProps {
  envelope: MotorEnvelopeReport;
  activeFrameIndex: number;
}

export const MotorTorqueChart: React.FC<MotorTorqueChartProps> = ({
  envelope,
  activeFrameIndex,
}) => {
  const W = 296;
  const H = 194;
  const padL = 40;
  const padR = 22;
  const padT = 37;
  const padB = 38;
  const plotW = W - padL - padR;
  const plotH = H - padT - padB;

  const nodes = envelope.motor.nodes;
  const pts = envelope.operating_points;
  if (!nodes.length) return <p className="muted">暂无电机包络数据。</p>;
  const maxRpm = Math.max(
    envelope.motor.max_speed_rpm * 1.05,
    envelope.peak_speed_rpm * 1.08,
    1000
  );
  const maxTorque = Math.max(
    ...nodes.map((n) => n.peak_torque_nm),
    envelope.peak_torque_nm * 1.15,
    0.5
  );

  const sx = (rpm: number) => padL + (Math.abs(rpm) / maxRpm) * plotW;
  const sy = (tau: number) => padT + plotH - (Math.abs(tau) / maxTorque) * plotH;

  const peakPath = nodes
    .map((n, i) => `${i === 0 ? "M" : "L"} ${sx(n.speed_rpm).toFixed(1)} ${sy(n.peak_torque_nm).toFixed(1)}`)
    .join(" ");

  const contPath = nodes
    .map((n, i) => `${i === 0 ? "M" : "L"} ${sx(n.speed_rpm).toFixed(1)} ${sy(n.continuous_torque_nm).toFixed(1)}`)
    .join(" ");

  const contFill =
    contPath +
    ` L ${sx(nodes[nodes.length - 1].speed_rpm).toFixed(1)} ${sy(0).toFixed(1)} L ${sx(0).toFixed(1)} ${sy(0).toFixed(1)} Z`;

  const trajPath = pts
    .map((p, i) => `${i === 0 ? "M" : "L"} ${sx(p.speed_rpm).toFixed(1)} ${sy(p.torque_nm).toFixed(1)}`)
    .join(" ");

  const clamped = Math.max(0, Math.min(pts.length - 1, activeFrameIndex));
  const activePt = pts[clamped];

  return (
    <svg
      role="img"
      aria-label="扭矩转速包络与当前仿真帧工作点"
      className="sim-chart"
      width="100%"
      viewBox={`0 0 ${W} ${H}`}
    >
      <text x={10} y={19}>|扭矩| (N·m)</text>
      <text x={103} y={19} fill="var(--warn)">┄ 峰值</text>
      <text x={166} y={19} fill="var(--ok)">─ 连续</text>
      <text x={225} y={19} fill="var(--accent)">● 工作点</text>
      {[0, 0.25, 0.5, 0.75, 1].map((g) => {
        const y = sy(maxTorque * g);
        const x = sx(maxRpm * g);
        return (
          <g key={g}>
            <line x1={padL} y1={y} x2={W - padR} y2={y} stroke="var(--border)" />
            <text x={padL - 5} y={y + 4} textAnchor="end">{(maxTorque * g).toFixed(2)}</text>
            <text x={x} y={H - 22} textAnchor="middle">{Math.round(maxRpm * g)}</text>
          </g>
        );
      })}
      <text x={W / 2} y={H - 6} textAnchor="middle">|转速| (rpm)</text>
      <path d={contFill} fill="var(--ok)" opacity=".08" />
      <path d={contPath} fill="none" stroke="var(--ok)" strokeWidth="1.6" />
      <path d={peakPath} fill="none" stroke="var(--warn)" strokeWidth="1.5" strokeDasharray="4 3" />
      <path d={trajPath} fill="none" stroke="var(--accent)" strokeWidth="1.4" opacity=".85" />

      {pts.map((point, index) => {
        const exceeded = point.zone === "peak_exceeded" || point.zone === "speed_exceeded";
        return (
          <circle
            key={index}
            cx={sx(point.speed_rpm)}
            cy={sy(point.torque_nm)}
            r={exceeded ? 2.8 : 1.7}
            fill={exceeded ? "var(--err)" : point.zone === "intermittent_peak" ? "var(--warn)" : "var(--accent)"}
          >
            <title>{`${point.time_s.toFixed(3)} s · ${point.speed_rpm.toFixed(0)} rpm · ${point.torque_nm.toFixed(3)} N·m`}</title>
          </circle>
        );
      })}

      {activePt && (
        <g transform={`translate(${sx(activePt.speed_rpm)} ${sy(activePt.torque_nm)})`} pointerEvents="none">
          <circle r={7} fill="var(--accent)" opacity=".2" />
          <circle r={4.2} fill="var(--accent)" stroke="var(--bg-1)" strokeWidth={1.5} />
        </g>
      )}
    </svg>
  );
};
