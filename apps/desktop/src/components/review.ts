import type { L4BInsertionResult, NarrowphasePairResult, StaticVerificationReport, SweptVerificationReport } from "../types/engine";

export function reviewVerdict(
  report: StaticVerificationReport | SweptVerificationReport | null,
  sweepConverged: boolean | null
) {
  if (!report) return "pending";
  if (!report.passed || report.interference_count > 0 || report.pairs.some(pair => pair.is_failure)) return "failed";
  // L3 reports whether sampled poses collided. L2 independently reports whether they were solved.
  if ("frames_checked" in report && (sweepConverged !== true || !report.frames_checked)) return "unconfirmed";
  return "clear";
}

export function groupPairs(pairs: NarrowphasePairResult[]) {
  const failures: NarrowphasePairResult[] = [];
  const exempt: NarrowphasePairResult[] = [];
  const other: NarrowphasePairResult[] = [];
  for (const pair of pairs) {
    if (pair.is_failure) failures.push(pair);
    else if (pair.status.startsWith("whitelisted")) exempt.push(pair);
    else other.push(pair);
  }
  return { failures, exempt, other };
}

export function pairMeasure(pair: NarrowphasePairResult) {
  const volume = pair.interference_volume_mm3 > 0 || pair.status === "interference";
  const n = volume ? pair.interference_volume_mm3 : pair.min_distance_mm;
  const precision = volume ? 2 : 3;
  // Preserve positive sub-display-resolution values rather than showing zero.
  return {
    label: volume ? "相交体积" : "最小间距",
    value: n > 0 && n < 10 ** -precision ? n.toPrecision(2) : n.toFixed(precision),
    unit: volume ? "mm³" : "mm",
  };
}

export function describeDrive(type?: string) {
  if (type === "revolute") return { name: "旋转驱动", coordinate: "转角", unit: "°" };
  if (type === "prismatic") return { name: "平移驱动", coordinate: "行程", unit: "mm" };
  return { name: "驱动待确认", coordinate: "驱动量", unit: "待确认" };
}

export function trialIssue(config: Pick<L4BInsertionResult["config"],
  "hole_diameter_mm" | "peg_diameter_mm" | "hole_chamfer_mm" | "peg_chamfer_mm" | "friction_mu"
>) {
  if (config.hole_diameter_mm <= 0 || config.peg_diameter_mm <= 0) return "孔、轴直径必须大于零。";
  if (config.hole_chamfer_mm < 0 || config.peg_chamfer_mm < 0) return "倒角不能为负数。";
  if (config.friction_mu < 0.01) return "摩擦系数不能低于 0.01。";
  return null;
}

export function insertionAxis(
  trace: { z_cmd_mm: number; z_actual_mm: number }[],
  target: number,
  stallDepth: number | null,
  mode: "actual" | "command"
) {
  const depths = trace.map(pt => mode === "actual" ? pt.z_actual_mm : pt.z_cmd_mm);
  // The backend records the actual shaft position at the first detected stall.
  const stall = mode === "actual" ? stallDepth : null;
  return {
    depths,
    min: Math.min(0, ...depths),
    max: Math.max(target, stall ?? 0, ...depths),
    stall,
  };
}
