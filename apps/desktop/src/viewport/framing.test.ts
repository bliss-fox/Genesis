import assert from "node:assert/strict";
import test from "node:test";
import { Box3, PerspectiveCamera, Vector3 } from "three";
import { frameParts } from "./framing.ts";

test("fit keeps all eight corners of each visible part within the workspace at wide and narrow sizes", () => {
  for (const aspect of [0.6, 1, 2.3]) {
    const camera = new PerspectiveCamera(36, aspect);
    camera.up.set(0, 0, 1);
    const direction = new Vector3(0.62, -1, 0.65).normalize();
    const boxes = [
      new Box3(new Vector3(-100, -70, 0), new Vector3(100, 70, 16)),
      new Box3(new Vector3(-130, -30, 70), new Vector3(-45, 50, 165)),
      new Box3(new Vector3(100, 40, 28), new Vector3(180, 55, 42)),
    ];
    const target = frameParts(camera, boxes, direction);
    assert.ok(camera.getWorldDirection(new Vector3()).dot(direction) < -0.9999);
    assert.ok(camera.position.distanceTo(target) > 0);
    let coverage = 0;
    for (const box of boxes) {
      for (const x of [box.min.x, box.max.x]) for (const y of [box.min.y, box.max.y]) {
        for (const z of [box.min.z, box.max.z]) {
          const p = new Vector3(x, y, z).project(camera);
          assert.ok(Math.abs(p.x) <= 0.88 && Math.abs(p.y) <= 0.78 && Math.abs(p.z) < 1);
          coverage = Math.max(coverage, Math.abs(p.x), Math.abs(p.y));
        }
      }
    }
    assert.ok(coverage >= 0.66, "model must fill the available space");
  }
});
