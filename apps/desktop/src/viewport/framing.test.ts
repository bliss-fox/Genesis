import assert from "node:assert/strict";
import test from "node:test";
import { Box3, Matrix4, PerspectiveCamera, Vector3 } from "three";
import { frameParts, projectWitness, ViewportPoses } from "./framing.ts";

test("isolation only masks drawing and picking, keeping streamed poses and hidden flags", () => {
  const poses = new ViewportPoses();
  const shape = new Box3(new Vector3(-1, -1, -1), new Vector3(1, 1, 1));
  const at = (x: number) => new Matrix4().makeTranslation(x, 0, 0);
  poses.add("bolt1", shape, at(300), true);
  poses.add("bolt2", shape, at(500), true);
  poses.add("hidden", shape, at(900), false);
  poses.setFocus(["bolt1", "hidden"]);
  assert.equal(poses.isVisible("hidden"), false);
  assert.equal(poses.isVisible("bolt2"), false);
  assert.equal(poses.matrixForDraw("bolt2").determinant(), 0);
  assert.equal(poses.boxes().length, 1);
  assert.deepEqual(poses.anchors("bolt2").map(a => a.id), ["bolt1"]);
  assert.equal(poses.boxes()[0].min.x, 299, "masked bolts must not extend the fit bounds to the origin");
  poses.update("bolt2", at(550), true);
  assert.equal(poses.matrixForDraw("bolt2").determinant(), 0);
  poses.setFocus(null);
  assert.equal(poses.matrixForDraw("bolt2").elements[12], 550);
  assert.equal(poses.boxes().length, 2);
  assert.deepEqual(poses.anchors("bolt2", 1).map(a => [a.id, a.point.x]), [["bolt2", 550]]);
  assert.equal(poses.boxes(["bolt2"])[0].max.x, 551);
  assert.equal(poses.boxes(["missing"]).length, 0);
  assert.equal(shape.max.x, 1, "drawing must not mutate the common definition bounds");
});

test("leaving dynamics restores the actual rigid pose, even when a late frame arrives", () => {
  const poses = new ViewportPoses();
  const at = (x: number) => new Matrix4().makeTranslation(x, 0, 0);
  poses.add("bridge", new Box3(), at(10), true);
  poses.update("bridge", at(44), true);
  poses.showDynamics(true);
  poses.update("bridge", at(91), true, true);
  assert.equal(poses.matrixForDraw("bridge").elements[12], 91);
  poses.showDynamics(false);
  poses.update("bridge", at(92), true, true);
  assert.equal(poses.matrixForDraw("bridge").elements[12], 44);
  poses.showDynamics(true);
  assert.equal(poses.matrixForDraw("bridge").elements[12], 92);
  poses.clear();
  poses.add("bridge", new Box3(), at(1), true);
  assert.equal(poses.matrixForDraw("bridge").elements[12], 1);
});

test("free drag preview never replaces the source pose and can be cancelled", () => {
  const poses = new ViewportPoses();
  const source = new Matrix4().makeTranslation(15, 20, 25);
  poses.add("part", new Box3(), source, true);
  poses.preview("part", new Matrix4().makeTranslation(30, 50, 70));
  assert.equal(poses.matrixForDraw("part").elements[12], 30);
  assert.equal(source.elements[12], 15);
  poses.clearPreview();
  assert.equal(poses.matrixForDraw("part").elements[12], 15);
});

test("view labels prioritize a selected part when two projected anchors overlap", () => {
  const poses = new ViewportPoses();
  const shape = new Box3(new Vector3(-1, -1, -1), new Vector3(1, 1, 1));
  poses.add("base", shape, new Matrix4(), true);
  poses.add("bolt", shape, new Matrix4(), true);
  assert.deepEqual(poses.anchors("bolt").map(a => a.id), ["bolt", "base"]);
});

test("witness labels project a single on-screen point, never a hidden or ambiguous hit", () => {
  const camera = new PerspectiveCamera(60, 2, 0.1, 200);
  camera.position.set(0, 0, 10);
  camera.updateMatrixWorld();
  const point = new Vector3(1, 2, 0);
  const witness = projectWitness(camera, [point]);
  assert.ok(witness && witness.x > 0 && witness.y > witness.x);
  assert.deepEqual(point.toArray(), [1, 2, 0]);
  assert.equal(projectWitness(camera, []), undefined);
  assert.equal(projectWitness(camera, [point, point]), undefined);
  assert.equal(projectWitness(camera, [new Vector3(40, 0, 0)]), undefined);
  assert.equal(projectWitness(camera, [new Vector3(0, 0, 12)]), undefined);
  camera.lookAt(point);
  camera.updateMatrixWorld();
  const moved = projectWitness(camera, [point]);
  assert.ok(moved && Math.hypot(moved.x, moved.y) < 1e-8);
});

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
