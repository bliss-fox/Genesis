import { Box3, MathUtils, PerspectiveCamera, Vector3 } from "three";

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
