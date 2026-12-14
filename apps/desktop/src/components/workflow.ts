import type { AssemblyDocument, KinematicJoint, SweepFrameSummary, Transform3D, VerificationBill } from "../types/engine";
import type { InspectorTab } from "./workspaces";

export const tabsFor = {
  assembly: ["snap", "edit", "ports", "stack", "stm"],
  motion: ["l2", "l4a"],
  review: ["l3", "l4b"],
} as const satisfies Record<string, readonly InspectorTab[]>;

export type Mode = keyof typeof tabsFor;

export function checkState(summary: VerificationBill["summary"], key: string, staleKey = key) {
  if (summary.stale_checks.includes(staleKey) || summary.stale_checks.includes(key)) return "已过期";
  if (summary.checks[key] === false) return "未通过";
  if (summary.checks[key] === true) return "通过";
  return summary.required_checks.includes(key) ? "必检未完成" : "未执行";
}
export function modeFor(tab: InspectorTab): Mode {
  if (tab === "l2" || tab === "l4a") return "motion";
  if (tab === "l3" || tab === "l4b") return "review";
  return "assembly";
}

// A substep shares its preceding frame_index, but may have a different actual pose.
export function exactFrame(frames: Pick<SweepFrameSummary, "step_index" | "fraction">[], fraction: number | null) {
  return frames.find(f => f.fraction === fraction)?.step_index ?? null;
}

export function activeDrive(joints: KinematicJoint[]) {
  return joints.find(j => j.enabled && j.is_driven) ??
    joints.find(j => j.enabled && (j.joint_type === "prismatic" || j.joint_type === "revolute"));
}

export function driveRange(drive?: KinematicJoint) {
  return { lo: drive?.limit_min ?? 0, hi: drive?.limit_max ?? (drive?.joint_type === "revolute" ? 360 : 100) };
}

export function driveFraction(joints: KinematicJoint[], coordinates: Record<string, number>) {
  const drive = activeDrive(joints);
  if (!drive) return null;
  const { lo, hi } = driveRange(drive);
  const value = coordinates[drive.joint_id];
  if (!Number.isFinite(value) || hi <= lo) return null;
  return Math.max(0, Math.min(1, (value - lo) / (hi - lo)));
}

export function validRange(low: string, high: string) {
  return [low, high].every(s => s.trim() !== "" && Number.isFinite(Number(s))) && Number(low) < Number(high);
}

export interface MateRequest {
  parent_instance_id: string;
  parent_port_uuid: string;
  child_instance_id: string;
  child_port_uuid: string;
  flipped?: boolean;
  step_rotation_deg?: number;
}

export interface Candidate extends MateRequest {
  compatible: boolean;
  aligned_transform: Transform3D | null;
}

export function mateTransform(pair: MateRequest, candidates: Candidate[]) {
  return candidates.find(c => c.compatible &&
    c.parent_instance_id === pair.parent_instance_id && c.parent_port_uuid === pair.parent_port_uuid &&
    c.child_instance_id === pair.child_instance_id && c.child_port_uuid === pair.child_port_uuid
  )?.aligned_transform ?? null;
}

export function splitSources(project: Pick<AssemblyDocument, "instances"> | null, a: string, b: string) {
  return !!project && Object.hasOwn(project.instances, a) !== Object.hasOwn(project.instances, b);
}

export function validTargets(doc: AssemblyDocument, project: AssemblyDocument | null,
  child: string, port: string, candidates: Candidate[]) {
  return candidates.filter(c => c.child_instance_id === child && c.child_port_uuid === port &&
    c.compatible && c.aligned_transform && doc.instances[c.parent_instance_id]?.visible &&
    !splitSources(project, child, c.parent_instance_id));
}
