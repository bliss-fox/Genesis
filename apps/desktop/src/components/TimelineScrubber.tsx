import React from "react";
import { Pause, Play, SkipBack, SkipForward } from "lucide-react";
import "./simulation.css";
import { describeDrive } from "./review";
import type { L4ADynamicsResult } from "../types/engine";

interface TimelineScrubberProps {
  dynamics: L4ADynamicsResult;
  driveType?: string;
  frameIndex: number;
  playing: boolean;
  onSeek: (idx: number) => void;
  onTogglePlay: () => void;
}

export const TimelineScrubber: React.FC<TimelineScrubberProps> = ({
  dynamics,
  driveType,
  frameIndex,
  playing,
  onSeek,
  onTogglePlay,
}) => {
  const drive = describeDrive(dynamics.drive_joint_type ?? driveType);
  const frames = dynamics.frames;
  const clampedIdx = Math.max(0, Math.min(frames.length - 1, frameIndex));
  const cur = frames[clampedIdx];
  if (!cur) return null;
  const maxTorque = Math.max(
    0.05,
    ...frames.map((f) => Math.abs(f.motor_torque_nm))
  );

  // Build SVG sparkline path of |τ(t)| across timeline
  const sparkPath = frames
    .map((f, i) => {
      const x = (i / Math.max(1, frames.length - 1)) * 100;
      const y = 26 - (Math.abs(f.motor_torque_nm) / maxTorque) * 22;
      return `${i === 0 ? "M" : "L"} ${x.toFixed(2)} ${y.toFixed(2)}`;
    })
    .join(" ");

  const cursorX = (clampedIdx / Math.max(1, frames.length - 1)) * 100;

  const tipSagUm = Math.hypot(...cur.bushing.tip_deflection_mm) * 1000;
  const phase = { outbound: "去程", dwell: "停留", return: "回程" }[cur.phase];
  const playLabel = playing ? "暂停动力学回放" : "播放动力学仿真";

  return (
    <section className="sim-timeline" aria-label="动力学回放">
      <div className="sim-timeline-controls">
        <button
          className="btn"
          onClick={() => onSeek(clampedIdx - 1)}
          disabled={clampedIdx === 0}
          title="上一帧"
          aria-label="上一帧"
        >
          <SkipBack size={15} />
        </button>
        <button
          className="btn btn-primary"
          onClick={onTogglePlay}
          disabled={frames.length < 2}
          title={playLabel}
          aria-label={playLabel}
        >
          {playing ? <Pause size={15} /> : <Play size={15} fill="currentColor" />}
        </button>
        <button
          className="btn"
          onClick={() => onSeek(clampedIdx + 1)}
          disabled={clampedIdx === frames.length - 1}
          title="下一帧"
          aria-label="下一帧"
        >
          <SkipForward size={15} />
        </button>
      </div>
      <div className="sim-time">
        <strong>{phase} · 第 {clampedIdx + 1} / {frames.length} 帧</strong>
        <span className="mono">{cur.time_s.toFixed(3)} / {dynamics.total_duration_s.toFixed(2)} s</span>
      </div>
      <div className="sim-track">
        <svg viewBox="0 0 100 28" preserveAspectRatio="none" role="img" aria-label="各帧电机扭矩绝对值">
          <path d={`${sparkPath} L 100 28 L 0 28 Z`} fill="var(--accent)" opacity=".1" />
          <path d={sparkPath} fill="none" stroke="var(--accent)" strokeWidth="1.5" vectorEffect="non-scaling-stroke" />
          <line x1={cursorX} y1={0} x2={cursorX} y2={28} stroke="var(--text)" strokeWidth="1.5" vectorEffect="non-scaling-stroke" />
        </svg>
        <input
          type="range"
          aria-label="仿真时间轴"
          aria-valuetext={`第 ${clampedIdx + 1} 帧，${cur.time_s.toFixed(3)} 秒`}
          min={0}
          max={frames.length - 1}
          value={clampedIdx}
          onChange={(e) => onSeek(e.target.valueAsNumber)}
        />
      </div>
      <dl>
        <dt>{drive.coordinate}</dt><dd>{cur.stroke_mm.toFixed(2)} {drive.unit}</dd>
        <dt>电机转速</dt><dd>{cur.motor_speed_rpm.toFixed(0)} rpm</dd>
        <dt>电机扭矩</dt><dd>{cur.motor_torque_nm.toFixed(3)} N·m</dd>
        <dt>最大支承载荷</dt><dd>{cur.bushing.max_support_load_n.toFixed(1)} N</dd>
        <dt>末端偏移</dt><dd>{tipSagUm.toFixed(2)} µm</dd>
      </dl>
    </section>
  );
};
