import { Pause, Play, StepBack, StepForward, AlertTriangle } from "lucide-react";
import { Tool } from "./Controls";
import { instanceName } from "./parts";
import { describeDrive } from "./review";
import type { AssemblyDocument, NarrowphasePairResult, SweepResult } from "../types/engine";

interface Props {
  doc: AssemblyDocument;
  sweep: SweepResult;
  fraction: number;
  pairs: NarrowphasePairResult[];
  selected: NarrowphasePairResult | null;
  playing: boolean;
  busy: boolean;
  onPlay: () => void;
  onSeek: (index: number) => void;
  onInspect: (pair: NarrowphasePairResult) => void;
}

const pct = (n: number) => Number((100 * n).toFixed(2)) + "%";

export function SweepTimeline({ doc, sweep, fraction, pairs, selected, playing, onPlay, onSeek, onInspect, busy }: Props) {
  const failures = pairs.filter(p => p.is_failure && p.fraction != null);
  const n = sweep.frames.length;
  const idx = Math.round(fraction * (n - 1));
  const frame = sweep.frames[idx];
  const unit = describeDrive(sweep.drive_joint_type).unit;
  if (!frame) return null;
  const current = frame.fraction === fraction;
  const name = (id: string) => instanceName(doc, doc.instances[id]);
  return <section className="sweep-timeline" aria-label="行程时间轴">
    <div className="transport">
      <Tool icon={playing ? Pause : Play} label={playing ? "暂停行程" : "播放行程"} onClick={onPlay} disabled={busy}/>
      <Tool icon={StepBack} label="上一帧" onClick={() => onSeek(idx - 1)} disabled={busy || idx === 0}/>
      <Tool icon={StepForward} label="下一帧" onClick={() => onSeek(idx + 1)} disabled={busy || idx >= n - 1}/>
      <strong>{pct(fraction)}</strong>
      {current && <span>{Number(frame.command_value.toFixed(3))} {unit}</span>}
      <span>{current ? (idx + 1) + " / " + n + " 帧" : "手动位置"}</span>
      <div className="grow"/>
      {!sweep.all_converged && <span className="chip chip-warn"><AlertTriangle size={14}/>存在未收敛帧</span>}
      {!!failures.length && <span className="marker-legend">报告干涉位置</span>}
    </div>
    <div className="sweep-track">
      <input type="range" min={0} max={n-1} step={1} disabled={busy} value={idx}
        aria-label="行程帧" aria-valuetext={pct(fraction)} onChange={e => onSeek(e.target.valueAsNumber)}/>
      <div className="ticks">
        {sweep.frames.map(f => <i key={f.step_index} className={f.converged ? "" : "unresolved"} style={{left:pct(f.fraction)}}/>)}
        {failures.map((pair, i) => {
          const title = name(pair.instance_a_id) + " · " + name(pair.instance_b_id) + " · " + pct(pair.fraction!);
          return <button key={i} title={title} aria-label={title} aria-pressed={selected === pair}
            style={{left:pct(pair.fraction!)}} disabled={busy} onClick={() => onInspect(pair)}/>;
        })}
      </div>
    </div>
    <div className="ruler"><span>0%</span><span>25%</span><span>50%</span><span>75%</span><span>100%</span></div>
  </section>;
}
