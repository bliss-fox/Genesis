import { Box3, MathUtils, Matrix4, PerspectiveCamera, Vector3 } from "three";

/** The pose stream is authoritative. Isolation and uncommitted drags are display-only. */
export class ViewportPoses {
  private readonly parts = new Map<string, { box: Box3; matrix: Matrix4; visible: boolean }>();
  private readonly dynamics = new Map<string, Matrix4>();
  private displayingDynamics = false;
  private readonly collapsed = new Matrix4().makeScale(0, 0, 0);
  private focus: Set<string> | null = null;
  private transient: { id: string; matrix: Matrix4 } | null = null;

  add(id: string, box: Box3, matrix: Matrix4, visible: boolean) {
    this.parts.set(id, { box, matrix, visible });
  }

  clear() {
    this.parts.clear();
    this.dynamics.clear();
    this.clearPreview();
  }

  // L4 publishes temporary deflections without updating the document's rigid poses.
  showDynamics(enabled: boolean) {
    this.displayingDynamics = enabled;
  }

  update(id: string, matrix: Matrix4, visible: boolean, dynamics = false) {
    if (dynamics) {
      this.dynamics.set(id, matrix);
      return;
    }
    const part = this.parts.get(id);
    if (part) {
      part.matrix = matrix;
      part.visible = visible;
    }
  }

  setFocus(ids: string[] | null) {
    this.focus = ids === null ? null : new Set(ids);
  }

  isVisible(id: string): boolean {
    return !!this.parts.get(id)?.visible && (!this.focus || this.focus.has(id));
  }

  preview(id: string, matrix: Matrix4) {
    this.transient = { id, matrix };
  }

  clearPreview() {
    this.transient = null;
  }

  matrixForDraw(id: string): Matrix4 {
    if (!this.isVisible(id)) return this.collapsed;
    if (this.transient?.id === id) return this.transient.matrix;
    const rigid = this.parts.get(id)!.matrix;
    return this.displayingDynamics ? this.dynamics.get(id) ?? rigid : rigid;
  }

  boxes(ids?: string[]): Box3[] {
    const result: Box3[] = [];
    for (const id of ids ?? this.parts.keys()) {
      if (!this.isVisible(id)) continue;
      const box = this.parts.get(id)!.box;
      if (!box.isEmpty()) result.push(box.clone().applyMatrix4(this.matrixForDraw(id)));
    }
    return result;
  }

  /** Keep labels readable and avoid projecting entire production assemblies every frame. */
  anchors(selected: string | null, limit = 8): { id: string; point: Vector3 }[] {
    const anchors = [];
    for (const [id, part] of this.parts) {
      if (!this.isVisible(id) || part.box.isEmpty()) continue;
      const point = part.box.getCenter(new Vector3()).applyMatrix4(this.matrixForDraw(id));
      if (id === selected) anchors.unshift({ id, point });
      else anchors.push({ id, point });
      if (anchors.length > limit) {
        if (!selected || !this.isVisible(selected)) return [];
        const pos = this.parts.get(selected)!.box.getCenter(new Vector3());
        return [{ id: selected, point: pos.applyMatrix4(this.matrixForDraw(selected)) }];
      }
    }
    return anchors;
  }
}

/** Keep the callout attached to exactly one visible L3 witness, in normalized device coordinates. */
export function projectWitness(camera: PerspectiveCamera, points: Vector3[]) {
  if (points.length !== 1) return undefined;
  const { x, y, z } = points[0].clone().project(camera);
  return Math.max(Math.abs(x), Math.abs(y), Math.abs(z)) <= 1 ? { x, y } : undefined;
}

/** Fit visible world boxes, including depth in the perspective constraints for each corner. */
export function frameParts(camera: PerspectiveCamera, boxes: Box3[], direction: Vector3): Vector3 {
  const back = direction.clone().normalize();
  const right = new Vector3().crossVectors(camera.up, back).normalize();
  const up = new Vector3().crossVectors(back, right);
  const slope = Math.tan(MathUtils.degToRad(camera.getEffectiveFOV() / 2));
  const sx = slope * camera.aspect * 0.84;
  const sy = slope * 0.72;
  const point = new Vector3();
  let left = Infinity, bottom = Infinity, near = Infinity;
  let top = -Infinity, far = -Infinity, end = -Infinity;

  for (const box of boxes) {
    if (box.isEmpty()) continue;
    for (const x of [box.min.x, box.max.x]) for (const y of [box.min.y, box.max.y]) {
      for (const z of [box.min.z, box.max.z]) {
        point.set(x, y, z);
        const u = point.dot(right), v = point.dot(up), depth = point.dot(back);
        left = Math.min(left, u - depth * sx);
        end = Math.max(end, u + depth * sx);
        bottom = Math.min(bottom, v - depth * sy);
        top = Math.max(top, v + depth * sy);
        near = Math.min(near, depth);
        far = Math.max(far, depth);
      }
    }
  }
  if (!Number.isFinite(near)) return new Vector3();
  const center = right.multiplyScalar((left + end) / 2)
    .addScaledVector(up, (bottom + top) / 2)
    .addScaledVector(back, (near + far) / 2);
  const eye = Math.max((end - left) / (2 * sx), (top - bottom) / (2 * sy), far + 0.01);
  const distance = eye - (near + far) / 2;
  camera.position.copy(center).addScaledVector(back, distance);
  camera.near = Math.min(distance * 0.001, (eye - far) / 2);
  camera.far = distance * 100;
  camera.lookAt(center);
  camera.updateProjectionMatrix();
  camera.updateMatrixWorld();
  return center;
}
