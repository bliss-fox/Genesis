import React, { useState } from "react";
import { insertionAxis } from "./review";
import type { L4BInsertionResult, L4BMonteCarloResult } from "../types/engine";

const width = 296;
const height = 174;
const left = 37;
const right = width - 21;
const top = 35;
const bottom = height - 37;

interface ChartAxesProps {
  xMin: number;
  xMax: number;
  yMax: number;
  xLabel: string;
  yLabel: string;
  yDigits: number;
}

function ChartAxes({ xMin, xMax, yMax, xLabel, yLabel, yDigits }: ChartAxesProps) {
  return (
    <>
      <text x={10} y={19}>{yLabel}</text>
      <text x={width / 2} y={height - 6} textAnchor="middle">{xLabel}</text>
      {[0, 0.25, 0.5, 0.75, 1].map((fraction) => {
        const x = left + (right - left) * fraction;
        const y = bottom - (bottom - top) * fraction;
        return (
          <g key={fraction}>
            <line x1={left} y1={y} x2={right} y2={y} stroke="var(--line)" />
            <text x={left - 5} y={y + 4} textAnchor="end">{(yMax * fraction).toFixed(yDigits)}</text>
            <text x={x} y={bottom + 15} textAnchor="middle">{(xMin + (xMax - xMin) * fraction).toFixed(2)}</text>
          </g>
        );
      })}
    </>
  );
}

export const InsertionForceChart: React.FC<{ result: L4BInsertionResult }> = ({ result }) => {
  const [mode, setMode] = useState<"actual" | "command">("actual");
  const { trace, config } = result;
  if (!trace.length) return <p className="muted">暂无插入力曲线。</p>;

  const { depths, min: zMin, max: zMax, stall } = insertionAxis(trace, config.target_depth_mm, result.jam_depth_mm, mode);
  const axisTitle = mode === "actual" ? "实际深度" : "指令深度";
  const fLimit = config.force_limit_n;
  const fMax = Math.max(fLimit * 1.15, result.peak_insertion_force_n * 1.15, 40);

  const sx = (z: number) => left + ((z - zMin) / Math.max(zMax - zMin, 1e-3)) * (right - left);
  const sy = (f: number) => bottom - (Math.min(f, fMax) / fMax) * (bottom - top);
  const forcePath = trace
    .map((pt, i) => `${i === 0 ? "M" : "L"} ${sx(depths[i]).toFixed(1)} ${sy(pt.force_z_n).toFixed(1)}`)
    .join(" ");

  const entryStart = Math.max(left, sx(0));
  const entryEnd = Math.min(right, sx(config.hole_chamfer_mm + config.peg_chamfer_mm));

  return (
    <>
      <div className="segment" role="group" aria-label="深度坐标">
        <button type="button" aria-pressed={mode === "actual"} onClick={() => setMode("actual")}>实际深度</button>
        <button type="button" aria-pressed={mode === "command"} onClick={() => setMode("command")}>指令深度</button>
      </div>
      <svg width="100%" viewBox={`0 0 ${width} ${height}`} className="sim-chart" role="img" aria-label={`插入力随${axisTitle}变化`}>
        <ChartAxes xMin={zMin} xMax={zMax} yMax={fMax} xLabel={`${axisTitle} (mm)`} yLabel="插入力 (N)" yDigits={0} />
        {mode === "actual" && (
          <rect
            x={entryStart}
            y={top}
            width={Math.max(0, entryEnd - entryStart)}
            height={bottom - top}
            fill="var(--accent)"
            opacity=".08"
          >
            <title>倒角导入区</title>
          </rect>
        )}
        <text x={width - 12} y={19} textAnchor="end" fill="var(--danger)">┄ 力上限 {fLimit} N</text>
        <line x1={left} y1={sy(fLimit)} x2={right} y2={sy(fLimit)} stroke="var(--danger)" strokeWidth="1.2" strokeDasharray="4 3" />
        <path d={forcePath} fill="none" stroke="var(--accent)" strokeWidth="1.8" />
        {stall !== null && (
          <line x1={sx(stall)} y1={top} x2={sx(stall)} y2={bottom} stroke="var(--warn)" strokeWidth="1.3" strokeDasharray="3 2">
            <title>{`首次停滞深度 ${stall.toFixed(2)} mm`}</title>
          </line>
        )}
      </svg>
      {stall !== null && <p className="muted">首次停滞时的实际深度为 {stall.toFixed(2)} mm。</p>}
    </>
  );
};

export const MonteCarloScatterChart: React.FC<{ mc: L4BMonteCarloResult }> = ({ mc }) => {
  if (!mc.scatter.length) return <p className="muted">暂无抽样散点。</p>;
  const maxOff = Math.max(0.5, ...mc.scatter.map((s) => s.radial_offset_mm)) * 1.08;
  const maxTilt = Math.max(2.0, ...mc.scatter.map((s) => s.tilt_mrad)) * 1.08;

  return (
    <svg width="100%" viewBox={`0 0 ${width} ${height}`} className="sim-chart" role="img" aria-label="偏移和倾角对插装结果的影响">
      <ChartAxes xMin={0} xMax={maxOff} yMax={maxTilt} xLabel="径向偏移 (mm)" yLabel="倾角 (mrad)" yDigits={1} />
      <text x={95} y={19} fill="var(--ok)">● 成功</text>
      <text x={145} y={19} fill="var(--warn)">● 超限</text>
      <text x={195} y={19} fill="var(--danger)">● 卡阻或未导入</text>
      {mc.scatter.map((pt, i) => (
        <circle
          key={i}
          cx={left + (pt.radial_offset_mm / maxOff) * (right - left)}
          cy={bottom - (pt.tilt_mrad / maxTilt) * (bottom - top)}
          r="2.1"
          opacity=".72"
          fill={
            pt.outcome === "inserted_smooth"
              ? "var(--ok)"
              : pt.outcome === "force_exceeded"
              ? "var(--warn)"
              : "var(--danger)"
          }
        >
          <title>{`${pt.radial_offset_mm} mm · ${pt.tilt_mrad} mrad · ${pt.peak_force_n} N`}</title>
        </circle>
      ))}
    </svg>
  );
};
