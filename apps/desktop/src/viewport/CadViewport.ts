/** WebGL2 assembly viewport. Geometry and poses come from the engine, all study overlays stay local. */

import * as THREE from "three";
import { OrbitControls } from "three/examples/jsm/controls/OrbitControls.js";
import type { DecodedMeshBundle, DecodedPickingMesh, DecodedPoseStream } from "../ipc/binaryProtocol";
import type {
  AssemblyDocument,
  PartInstance,
  PickedTarget,
  PortDatum,
  SupportReaction,
  Transform3D,
} from "../types/engine";
import { mateTransform, type Candidate } from "../components/workflow";
import { frameParts, projectWitness, ViewportPoses } from "./framing";
import { Studio } from "./Studio";
import { IdBufferPicker } from "./IdBufferPicker";

const SELECTED = 0x008c81;
const CONFLICT = 0xff5b1c;

const PORT_COLORS: Record<string, number> = {
  "bolted-plane": 0x38bdf8,
  "clamp-plane": 0x2dd4bf,
  "pilot-register": 0xf59e0b,
  "shaft-axis": 0xa78bfa,
  "bearing-bore": 0x34d399,
  "fastener-axis": 0xfbbf24,
  "rail-carriage": 0xf472b6,
  "ballscrew-nut": 0xfb7185,
  "mounting-frame": 0x60a5fa,
};

/** Capture radius affects pointer interaction only. Compatibility and alignment come from preview_snap. */
const SNAP_RADIUS_MM = 38;

export interface MagneticSnapHoverCandidate {
  parentInstanceId: string;
  parentPortUuid: string;
  childInstanceId: string;
  childPortUuid: string;
  distanceMm: number;
  parentWorldPos: [number, number, number];
  childWorldPos: [number, number, number];
}

type PreviewSnap = (childInstanceId: string, childPortUuid: string) => Promise<{ candidates: Candidate[] }>;

export interface Projection {
  width: number;
  height: number;
  axes: THREE.Vector3[];
  anchors: { id: string; point: THREE.Vector3 }[];
  witness?: { x: number; y: number };
}
export type CameraPreset = "iso" | "top" | "front" | "right" | "left" | "back" | "bottom" | "fit";

export interface ViewportStats {
  rendererLabel: string;
  fps: number;
  drawCalls: number;
  triangles: number;
  instancedGroups: number;
}

export class CadViewport {
  private readonly container: HTMLElement;
  private readonly renderer: THREE.WebGLRenderer;
  private readonly scene: THREE.Scene;
  private camera: THREE.PerspectiveCamera;
  private readonly controls: OrbitControls;
  private readonly picker: IdBufferPicker;

  private readonly partRoot = new THREE.Group();
  private readonly edgeRoot = new THREE.Group();
  private readonly portRoot = new THREE.Group();
  private readonly highlightRoot = new THREE.Group();
  private readonly overlayRoot = new THREE.Group();
  private witnessPoints: THREE.Vector3[] = [];
  private readonly snapPreviewRoot = new THREE.Group();
  private readonly matePreviewRoot = new THREE.Group();
  private readonly poses = new ViewportPoses();
  private readonly forceVectorRoot = new THREE.Group();

  private readonly defGeometries = new Map<string, { meshGeo: THREE.BufferGeometry; edgeGeo: THREE.BufferGeometry; raw: DecodedPickingMesh }>();
  private readonly instanceVisuals = new Map<string, { mesh?: THREE.Mesh; edges?: THREE.LineSegments; pickMesh?: THREE.Mesh; pickEdges?: THREE.LineSegments; portGroup?: THREE.Group; portPickMeshes?: THREE.Mesh[] }>();
  private readonly instancedGroups = new Map<string, {
    instMesh: THREE.InstancedMesh;
    pickInstMesh: THREE.InstancedMesh;
    edges: THREE.LineSegments;
    pickEdges: THREE.LineSegments;
    memberIds: string[];
  }>();
  private selectedInstanceId: string | null = null;
  private framedIds: string[] | undefined;

  private currentDoc: AssemblyDocument | null = null;
  private showPorts = false;
  private readonly studio: Studio;
  private guidesDirty = true;
  private fitted = false;
  private readonly onProjection?: (projection: Projection) => void;
  private showEdges = true;
  private wireframe = false;
  private dragMode = false;
  private activeDrag: {
    pointerId: number;
    moved: boolean;
    previews: Map<string, Promise<Candidate[]>>;
    pending?: Promise<void>;
    releasing?: boolean;
    previewFailed?: boolean;
    instanceId: string;
    mode: "mechanism" | "free_snap";
    plane: THREE.Plane;
    offset: THREE.Vector3;
    quaternion: [number, number, number, number];
    latestTranslation: [number, number, number];
  } | null = null;
  private activeSnapCandidate: MagneticSnapHoverCandidate | null = null;
  private readonly raycaster = new THREE.Raycaster();
  private pendingHoverCoords: { x: number; y: number; width: number; height: number } | null = null;
  private hoverRafId = 0;

  private hoverTarget: PickedTarget | null = null;
  private selectedTarget: PickedTarget | null = null;

  private rafId = 0;
  private frameCounter = 0;
  private lastFpsTick = performance.now();
  private currentFps = 60;
  private rendererLabel = "WebGL2 PBR · 32-bit ID-Buf";

  private readonly portSphereGeo = new THREE.SphereGeometry(2.6, 16, 12);
  private readonly portPickSphereGeo = new THREE.SphereGeometry(4.2, 12, 10);

  private readonly onHoverCb?: (target: PickedTarget) => void;
  private readonly onSelectCb?: (target: PickedTarget) => void;
  private readonly onStatsCb?: (stats: ViewportStats) => void;
  private readonly onDragMoveCb?: (instanceId: string, targetTranslation: [number, number, number]) => void;
  private readonly onFreeSnapDropCb?: (candidate: MagneticSnapHoverCandidate) => void;
  private readonly onPreviewSnap?: PreviewSnap;
  private readonly onFreeMoveDropCb?: (
    instanceId: string,
    translation: [number, number, number],
    quaternion: [number, number, number, number]
  ) => void;

  private pointerDownPos: { x: number; y: number } | null = null;
  private readonly resizeObserver: ResizeObserver;

  constructor(
    container: HTMLElement,
    callbacks: {
      onProjection?: (projection: Projection) => void;
      onHover?: (target: PickedTarget) => void;
      onSelect?: (target: PickedTarget) => void;
      onStats?: (stats: ViewportStats) => void;
      onDragMove?: (instanceId: string, targetTranslation: [number, number, number]) => void;
      onFreeSnapDrop?: (candidate: MagneticSnapHoverCandidate) => void;
      onPreviewSnap?: PreviewSnap;
      onFreeMoveDrop?: (
        instanceId: string,
        translation: [number, number, number],
        quaternion: [number, number, number, number]
      ) => void;
    } = {}
  ) {
    this.container = container;
    this.onProjection = callbacks.onProjection;
    this.onHoverCb = callbacks.onHover;
    this.onSelectCb = callbacks.onSelect;
    this.onStatsCb = callbacks.onStats;
    this.onDragMoveCb = callbacks.onDragMove;
    this.onFreeSnapDropCb = callbacks.onFreeSnapDrop;
    this.onPreviewSnap = callbacks.onPreviewSnap;
    this.onFreeMoveDropCb = callbacks.onFreeMoveDrop;

    this.scene = new THREE.Scene();

    const width = Math.max(1, container.clientWidth);
    const height = Math.max(1, container.clientHeight);

    // Keep the engine's Z-up coordinate frame and a shallow, near-orthographic perspective.
    this.camera = new THREE.PerspectiveCamera(16, width / height, 0.5, 10000);
    this.camera.up.set(0, 0, 1);
    this.camera.position.set(220, -240, 175);

    this.renderer = new THREE.WebGLRenderer({
      antialias: true,
      alpha: true,
      powerPreference: "high-performance",
      preserveDrawingBuffer: false,
    });
    this.renderer.setPixelRatio(THREE.MathUtils.clamp(window.devicePixelRatio || 1, 1.25, 2));
    this.renderer.setSize(width, height);
    this.renderer.domElement.style.background =
      "radial-gradient(ellipse at 48% 38%, #fbfcfc 0%, #eef2f3 57%, #e4eaec 100%)";
    container.appendChild(this.renderer.domElement);

    this.rendererLabel = "WebGL2 PBR · 32-bit ID-Buf";

    this.controls = new OrbitControls(this.camera, this.renderer.domElement);
    this.controls.enableDamping = true;
    this.controls.dampingFactor = 0.08;
    this.controls.target.set(0, 0, 20);
    this.controls.addEventListener("change", () => {
      for (const item of this.highlightRoot.children) {
        if (item.userData.portOrigin) item.lookAt(this.camera.position);
      }
      this.picker.markDirty();
      this.guidesDirty = true;
    });
    this.controls.addEventListener("start", () => { this.fitted = false; });

    this.picker = new IdBufferPicker(width, height);
    this.studio = new Studio(this.scene, this.renderer);

    this.scene.add(this.partRoot);
    this.scene.add(this.edgeRoot);
    this.scene.add(this.portRoot);
    this.scene.add(this.highlightRoot);
    this.scene.add(this.overlayRoot);
    this.scene.add(this.snapPreviewRoot);
    this.scene.add(this.matePreviewRoot);
    this.scene.add(this.forceVectorRoot);

    this.bindPointerEvents();
    this.resizeObserver = new ResizeObserver(() => this.handleResize());
    this.resizeObserver.observe(container);

    this.animate();
  }

  private bindPointerEvents(): void {
    const el = this.renderer.domElement;
    el.addEventListener("pointerleave", this.handleLeave);
    el.addEventListener("pointermove", this.handlePointerMove);
    // Claim drag pointers before OrbitControls starts a simultaneous rotation.
    el.addEventListener("pointerdown", this.handlePointerDown, true);
    el.addEventListener("pointercancel", this.cancelDrag);
    el.addEventListener("lostpointercapture", this.handleCaptureLoss);
    window.addEventListener("keydown", this.handleEscape, true);
    window.addEventListener("blur", this.cancelDrag);
    el.addEventListener("pointerup", this.handlePointerUp);
  }

  private readonly handleLeave = (): void => {
    this.pendingHoverCoords = null;
    this.hoverTarget = null;
    this.rebuildHighlight();
    this.onHoverCb?.({ kind: "none", instanceId: null, definitionId: null, brepId: 0, portUuid: null, pickTimeUs: 0 });
  };

  private readonly handlePointerMove = (ev: PointerEvent): void => {
    const rect = this.renderer.domElement.getBoundingClientRect();
    const x = ev.clientX - rect.left;
    const y = ev.clientY - rect.top;

    // Live 3D viewport drag: either L2 kinematic manifold drag OR free-part proximity magnetic snap!
    if (this.activeDrag) {
      if (this.activeDrag.pointerId !== ev.pointerId || this.activeDrag.releasing) return;
      if (!this.activeDrag.moved && this.pointerDownPos &&
        Math.hypot(ev.clientX - this.pointerDownPos.x, ev.clientY - this.pointerDownPos.y) < 4) return;
      this.activeDrag.moved = true;
      const ndc = new THREE.Vector2((x / Math.max(1, rect.width)) * 2 - 1, -(y / Math.max(1, rect.height)) * 2 + 1);
      this.raycaster.setFromCamera(ndc, this.camera);
      const hitPt = new THREE.Vector3();
      if (this.raycaster.ray.intersectPlane(this.activeDrag.plane, hitPt)) {
        const tgt = hitPt.add(this.activeDrag.offset);
        const posArr: [number, number, number] = [tgt.x, tgt.y, tgt.z];
        this.activeDrag.latestTranslation = posArr;
        this.sceneMoved();
        if (this.activeDrag.mode === "mechanism") {
          this.onDragMoveCb?.(this.activeDrag.instanceId, posArr);
        } else {
          this.activeDrag.pending = this.updateFreeDragVisualAndSnapPreview();
        }
      }
      return;
    }

    if (ev.buttons !== 0) return; // Don't pick while orbiting
    // Throttle hover readRenderTargetPixels to at most once per animation frame to avoid GPU pipeline stalls!
    this.pendingHoverCoords = { x, y, width: rect.width, height: rect.height };
    if (this.hoverRafId === 0) {
      this.hoverRafId = requestAnimationFrame(this.flushHoverPick);
    }
  };

  private readonly flushHoverPick = (): void => {
    this.hoverRafId = 0;
    const coords = this.pendingHoverCoords;
    this.pendingHoverCoords = null;
    if (!coords) return;
    const target = this.picker.pickAtCssCoords(
      this.renderer,
      this.camera,
      coords.x,
      coords.y,
      coords.width,
      coords.height
    );
    const changed =
      !this.hoverTarget ||
      this.hoverTarget.kind !== target.kind ||
      this.hoverTarget.instanceId !== target.instanceId ||
      this.hoverTarget.brepId !== target.brepId;
    this.hoverTarget = target;
    if (changed) {
      this.rebuildHighlight();
      this.onHoverCb?.(target);
    }
  };

  private readonly handlePointerDown = (ev: PointerEvent): void => {
    if (!ev.isPrimary || this.activeDrag) return;
    this.pointerDownPos = { x: ev.clientX, y: ev.clientY };
    if (!this.dragMode || ev.button !== 0 || !this.currentDoc) return;
    const el = this.renderer.domElement;
    const rect = el.getBoundingClientRect();
    const x = ev.clientX - rect.left;
    const y = ev.clientY - rect.top;
    const pick = this.picker.pickAtCssCoords(this.renderer, this.camera, x, y, rect.width, rect.height);
    if (!pick.instanceId || !this.poses.isVisible(pick.instanceId)) return;
    const inst = this.currentDoc.instances[pick.instanceId];
    if (!inst || inst.fixed || inst.owner_modifier_id) return;
    const matrix = this.poses.matrixForDraw(pick.instanceId);
    const bodyPos = new THREE.Vector3().setFromMatrixPosition(matrix);
    const camDir = this.camera.getWorldDirection(new THREE.Vector3());
    const plane = new THREE.Plane().setFromNormalAndCoplanarPoint(camDir.negate(), bodyPos);
    const ndc = new THREE.Vector2(x / Math.max(1, rect.width) * 2 - 1, 1 - y / Math.max(1, rect.height) * 2);
    this.raycaster.setFromCamera(ndc, this.camera);
    const hitPt = this.raycaster.ray.intersectPlane(plane, new THREE.Vector3());
    if (!hitPt) return;
    const mechanism = Object.values(this.currentDoc.kinematic_joints ?? {}).some(j =>
      j.enabled && (j.child_instance_id === pick.instanceId || j.parent_instance_id === pick.instanceId));
    this.activeDrag = {
      instanceId: pick.instanceId,
      pointerId: ev.pointerId,
      moved: false,
      previews: new Map(),
      mode: mechanism ? "mechanism" : "free_snap",
      plane,
      offset: bodyPos.clone().sub(hitPt),
      quaternion: new THREE.Quaternion().setFromRotationMatrix(matrix).toArray(),
      latestTranslation: bodyPos.toArray(),
    };
    this.handleLeave();
    this.controls.enabled = false;
    el.setPointerCapture(ev.pointerId);
    el.style.cursor = "grabbing";
  };

  private readonly handleEscape = (ev: KeyboardEvent): void => {
    if (ev.key !== "Escape" || !this.activeDrag) return;
    ev.preventDefault();
    ev.stopPropagation();
    this.cancelDrag();
  };

  private readonly handleCaptureLoss = (ev: PointerEvent): void => {
    if (ev.pointerId === this.activeDrag?.pointerId && !this.activeDrag.releasing) this.cancelDrag();
  };

  private readonly cancelDrag = (): void => {
    const drag = this.activeDrag;
    this.pointerDownPos = null;
    if (!drag) return;
    this.activeDrag = null;
    this.activeSnapCandidate = null;
    this.controls.enabled = true;
    const el = this.renderer.domElement;
    el.style.cursor = this.dragMode ? "grab" : "default";
    if (el.hasPointerCapture(drag.pointerId)) el.releasePointerCapture(drag.pointerId);
    if (drag.mode === "free_snap" && drag.moved) {
      this.clearGroup(this.snapPreviewRoot);
      this.clearMatePreview();
      this.poses.clearPreview();
      this.applyVisualPoses(drag.instanceId);
    }
  };

  private readonly handlePointerUp = async (ev: PointerEvent): Promise<void> => {
    const down = this.pointerDownPos;
    if (ev.button !== 0 || !ev.isPrimary || !down) return;
    this.pointerDownPos = null;
    const drag = this.activeDrag;
    if (drag) {
      drag.releasing = true;
      await drag.pending;
      if (this.activeDrag !== drag) return;
      const candidate = this.activeSnapCandidate;
      this.cancelDrag();
      if (drag.moved) {
        if (drag.mode === "free_snap" && !drag.previewFailed) {
          if (candidate) this.onFreeSnapDropCb?.(candidate);
          else this.onFreeMoveDropCb?.(drag.instanceId, drag.latestTranslation, drag.quaternion);
        }
        return;
      }
    }
    if (Math.hypot(ev.clientX - down.x, ev.clientY - down.y) > 5) return;
    const rect = this.renderer.domElement.getBoundingClientRect();
    const target = this.picker.pickAtCssCoords(
      this.renderer,
      this.camera,
      ev.clientX - rect.left,
      ev.clientY - rect.top,
      rect.width,
      rect.height
    );
    this.selectedTarget = target;
    this.selectedInstanceId = target.instanceId;
    this.guidesDirty = true;
    this.rebuildHighlight();
    this.onSelectCb?.(target);
  };

  private handleResize(): void {
    const width = Math.max(1, this.container.clientWidth);
    const height = Math.max(1, this.container.clientHeight);
    this.camera.aspect = width / height;
    this.camera.updateProjectionMatrix();
    this.renderer.setSize(width, height);
    this.picker.resize(width, height);
    this.guidesDirty = true;
    if (this.fitted) this.frame(this.poses.boxes(this.framedIds), this.camera.position.clone().sub(this.controls.target));
  }

  private async updateFreeDragVisualAndSnapPreview(): Promise<void> {
    const drag = this.activeDrag;
    const doc = this.currentDoc;
    if (!drag || !doc) return;
    const { instanceId, latestTranslation, quaternion } = drag;
    const matrix = this.matrixFromTransform(latestTranslation, quaternion);
    this.poses.preview(instanceId, matrix);
    this.applyVisualPoses(instanceId);
    this.clearGroup(this.snapPreviewRoot);
    this.activeSnapCandidate = null;
    drag.previewFailed = false;
    const preview = this.onPreviewSnap;
    const draggedDef = doc.definitions[doc.instances[instanceId].definition_id];
    if (!draggedDef || !preview) return;

    // Only query ports close to a visible target. Cache per child port for this
    // gesture, since preview_snap returns the alignment of every compatible parent.
    const parents: { id: string; uuid: string; point: THREE.Vector3 }[] = [];
    for (const other of Object.values(doc.instances)) {
      const id = other.instance_id;
      if (id === instanceId || !this.poses.isVisible(id) || other.owner_modifier_id) continue;
      const otherMatrix = this.poses.matrixForDraw(id);
      for (const port of doc.definitions[other.definition_id].ports) {
        if (port.health === "broken") continue;
        const point = new THREE.Vector3(...port.origin_mm).applyMatrix4(otherMatrix);
        parents.push({ id, uuid: port.port_uuid, point });
      }
    }
    const nearby: MagneticSnapHoverCandidate[] = [];
    const requests = new Map<string, Promise<Candidate[]>>();
    for (const child of draggedDef.ports) {
      if (child.health === "broken") continue;
      const point = new THREE.Vector3(...child.origin_mm).applyMatrix4(matrix);
      for (const parent of parents) {
        const distanceMm = point.distanceTo(parent.point);
        if (distanceMm > SNAP_RADIUS_MM) continue;
        const uuid = child.port_uuid;
        nearby.push({
          parentInstanceId: parent.id,
          parentPortUuid: parent.uuid,
          parentWorldPos: parent.point.toArray(),
          childInstanceId: instanceId,
          childPortUuid: uuid,
          childWorldPos: point.toArray(),
          distanceMm,
        });
        if (!drag.previews.has(uuid)) {
          drag.previews.set(uuid, preview(instanceId, uuid).then(({ candidates }) => candidates));
        }
        requests.set(uuid, drag.previews.get(uuid)!);
      }
    }
    let targets: Candidate[];
    try {
      targets = (await Promise.all(requests.values())).flat();
    } catch {
      // A failed query is never an instruction to commit an unsnapped move.
      if (this.activeDrag === drag && drag.latestTranslation === latestTranslation) {
        drag.previewFailed = true;
        this.clearMatePreview();
      }
      return;
    }
    if (this.activeDrag !== drag || drag.latestTranslation !== latestTranslation) return;
    this.clearMatePreview();
    for (const candidate of nearby.sort((a, b) => a.distanceMm - b.distanceMm)) {
      const transform = mateTransform({
        parent_instance_id: candidate.parentInstanceId,
        parent_port_uuid: candidate.parentPortUuid,
        child_instance_id: candidate.childInstanceId,
        child_port_uuid: candidate.childPortUuid,
      }, targets);
      if (!transform) continue;
      this.activeSnapCandidate = candidate;
      this.previewMate(instanceId, transform);
      const path = new THREE.BufferGeometry().setFromPoints([
        new THREE.Vector3(...candidate.childWorldPos), new THREE.Vector3(...candidate.parentWorldPos),
      ]);
      const beam = new THREE.Line(path, new THREE.LineDashedMaterial({
        color: SELECTED, depthTest: false, depthWrite: false, transparent: true, dashSize: 3, gapSize: 1.3,
      }));
      beam.computeLineDistances();
      beam.renderOrder = 30;
      this.snapPreviewRoot.add(beam);
      break;
    }
  }

  /** A non-pickable ghost using only the engine's exact target transform. */
  public previewMate(instanceId: string, transform: Transform3D): void {
    this.clearMatePreview();
    const inst = this.currentDoc?.instances[instanceId];
    if (!inst || !this.poses.isVisible(instanceId)) return;
    const geo = this.defGeometries.get(inst.definition_id);
    if (!geo) return;
    const mat = this.matrixFromTransform(transform.translation_mm, transform.quaternion_xyzw);
    this.matePreviewRoot.userData.instanceId = instanceId;
    this.matePreviewRoot.visible = true;
    this.drawTint(this.matePreviewRoot, geo, mat, 0.28, true);
  }

  public clearMatePreview(): void {
    this.matePreviewRoot.userData.instanceId = null;
    this.clearGroup(this.matePreviewRoot);
  }

  private drawTint(
    root: THREE.Group,
    geo: { meshGeo: THREE.BufferGeometry; edgeGeo: THREE.BufferGeometry },
    matrix: THREE.Matrix4,
    opacity: number,
    ghost = false,
  ) {
    const body = new THREE.Mesh(geo.meshGeo, new THREE.MeshBasicMaterial({
      color: SELECTED,
      transparent: true,
      opacity,
      depthWrite: false,
      polygonOffset: true,
      polygonOffsetFactor: -1,
      polygonOffsetUnits: -1,
    }));
    const outline = new THREE.LineSegments(geo.edgeGeo, new THREE.LineBasicMaterial({
      color: ghost ? 0x00aca1 : 0x00726c,
      transparent: true,
      opacity: ghost ? 0.7 : 0.95,
      depthWrite: false,
      depthTest: !ghost,
    }));
    for (const obj of [body, outline]) {
      obj.matrixAutoUpdate = false;
      obj.matrix.copy(matrix);
      obj.userData.sharedGeometry = true;
      if (!ghost) obj.userData.instanceId = this.selectedInstanceId;
      obj.renderOrder = obj === body ? 2 : 3;
      root.add(obj);
    }
    outline.visible = ghost || this.showEdges;
    body.material.wireframe = this.wireframe && !ghost;
  }

  setDragMode(enabled: boolean): void {
    this.dragMode = enabled;
    if (!enabled) this.cancelDrag();
    this.renderer.domElement.style.cursor = enabled ? "grab" : "default";
  }

  /** Relative support forces from the current frame, scaled to the largest load. */
  setReactionForceVectors(reactions: SupportReaction[] | null): void {
    this.clearGroup(this.forceVectorRoot);
    if (!reactions || reactions.length === 0) return;
    const maxMag = Math.max(
      10,
      ...reactions.map((r) => Math.hypot(...r.reaction_force_world_n))
    );
    for (const r of reactions) {
      const f = new THREE.Vector3(...r.reaction_force_world_n);
      const mag = f.length();
      if (mag < 0.2) continue;
      const ratio = Math.min(1, mag / maxMag);
      const color = ratio > 0.78 ? 0xf87171 : ratio > 0.45 ? 0xf59e0b : 0x34d399;
      const arrowLen = 18 + ratio * 38;
      const origin = new THREE.Vector3(...r.world_position_mm);
      const arrow = new THREE.ArrowHelper(f.clone().normalize(), origin, arrowLen, color, 8, 4.5);
      this.forceVectorRoot.add(arrow);
    }
  }

  /** Screen-sized witness markers represent points, never invented intersections or dimensions. */
  setVerificationOverlays(opts: {
    collisionPoints?: Array<[number, number, number]>;
    corridor?: {
      origin: [number, number, number];
      axis: [number, number, number];
      distance: number;
      insertable: boolean;
    } | null;
  }): void {
    this.clearGroup(this.overlayRoot);
    this.witnessPoints = (opts.collisionPoints ?? []).map(pt => new THREE.Vector3(...pt));
    this.guidesDirty = true;
    if (this.witnessPoints.length) {
      const geo = new THREE.BufferGeometry().setFromPoints(this.witnessPoints);
      const mat = new THREE.ShaderMaterial({
        transparent: true, depthTest: false, depthWrite: false,
        uniforms: { size: { value: 24 * this.renderer.getPixelRatio() } },
        vertexShader: `
          uniform float size;
          void main() {
            gl_PointSize = size;
            gl_Position = projectionMatrix * modelViewMatrix * vec4(position, 1.);
          }
        `,
        fragmentShader: `
          void main() {
            float r = length(gl_PointCoord - 0.5);
            float core = 1. - smoothstep(.25, .29, r);
            float orange = 1. - smoothstep(.16, .2, r);
            vec3 color = mix(vec3(1.), vec3(1., .31, .08), max(orange, 1. - core));
            float halo = .38 * (1. - smoothstep(.34, .5, r));
            gl_FragColor = vec4(color, max(core, halo));
          }
        `,
      });
      const markers = new THREE.Points(geo, mat);
      markers.renderOrder = 25;
      this.overlayRoot.add(markers);
    }
    if (opts.corridor && opts.corridor.distance > 0) {
      const { distance, insertable } = opts.corridor;
      const dir = new THREE.Vector3(...opts.corridor.axis).normalize();
      const origin = new THREE.Vector3(...opts.corridor.origin);
      const head = Math.min(10, distance / 3);
      this.overlayRoot.add(new THREE.ArrowHelper(dir, origin, distance, insertable ? SELECTED : CONFLICT, head, head * 0.6));
    }
  }

  private syncPickerVisibility(): void {
    for (const { pickEdges, edges } of this.instancedGroups.values()) {
      pickEdges.visible = this.showEdges && edges.visible;
    }
    for (const vis of this.instanceVisuals.values()) {
      const partVisible = vis.mesh ? vis.mesh.visible : true;
      if (vis.pickEdges) {
        vis.pickEdges.visible = partVisible && this.showEdges;
      }
      if (vis.portPickMeshes) {
        for (const pm of vis.portPickMeshes) {
          pm.visible = partVisible && this.showPorts;
        }
      }
    }
    this.picker.markDirty();
  }

  setDisplayOptions(opts: { grid?: boolean; showPorts?: boolean; showEdges?: boolean; wireframe?: boolean }): void {
    if (opts.grid !== undefined) this.studio.grid.visible = opts.grid;
    if (opts.showPorts !== undefined) {
      this.showPorts = opts.showPorts;
      this.portRoot.visible = this.showPorts;
      if (!this.showPorts && this.selectedTarget?.kind === "port") this.selectedTarget = null;
      if (!this.showPorts && this.hoverTarget?.kind === "port") this.handleLeave();
    }
    if (opts.showEdges !== undefined) {
      this.showEdges = opts.showEdges;
      this.edgeRoot.visible = this.showEdges;
      if (!this.showEdges && this.selectedTarget?.kind === "edge") this.selectedTarget = null;
      if (!this.showEdges && this.hoverTarget?.kind === "edge") this.handleLeave();
    }
    if (opts.showPorts !== undefined || opts.showEdges !== undefined) {
      this.syncPickerVisibility();
    }
    if (opts.wireframe !== undefined) {
      this.wireframe = opts.wireframe;
      this.partRoot.traverse((obj) => {
        const mesh = obj as THREE.Mesh;
        if (mesh.material && "wireframe" in mesh.material) {
          (mesh.material as THREE.MeshStandardMaterial).wireframe = this.wireframe;
        }
      });
    }
    this.rebuildHighlight();
  }

  private sceneMoved(): void {
    this.renderer.shadowMap.needsUpdate = true;
    this.guidesDirty = true;
  }

  /**
   * Isolate only in this viewport. Never change the document's visibility,
   * the exported assembly, or the engine's latest pose for a masked instance.
   */
  public setFocus(ids: string[] | null, fit = true): void {
    this.cancelDrag();
    this.poses.setFocus(ids);
    this.handleLeave();
    this.applyVisualPoses();
    this.fitStudio();
    if (fit) this.setCameraPreset("fit");
  }

  /** Zoom to visible parts, keeping the rest of the current view context. */
  public focusInstances(ids: string[]): void {
    const boxes = this.poses.boxes(ids);
    if (!boxes.length) return;
    this.framedIds = [...ids];
    this.frame(boxes, this.camera.position.clone().sub(this.controls.target));
  }

  public focusPoint(point: [number, number, number]): void {
    const target = new THREE.Vector3(...point);
    const direction = this.camera.position.clone().sub(this.controls.target);
    this.camera.position.copy(target).addScaledVector(direction, 0.36);
    this.camera.near = Math.max(direction.length() * 0.0001, 0.001);
    this.camera.updateProjectionMatrix();
    this.controls.target.copy(target);
    this.controls.update();
    this.fitted = false;
    this.guidesDirty = true;
    this.picker.markDirty();
  }

  public setSelection(instanceId: string | null): void {
    this.selectedTarget = null;
    this.selectedInstanceId = instanceId;
    this.guidesDirty = true;
    this.rebuildHighlight();
  }

  private fitStudio(): void {
    this.studio.fit(this.poses.boxes().reduce((all, box) => all.union(box), new THREE.Box3()));
  }

  private frame(boxes: THREE.Box3[], direction: THREE.Vector3): void {
    if (!boxes.length) return;
    this.controls.target.copy(frameParts(this.camera, boxes, direction));
    this.controls.update();
    this.picker.markDirty();
    this.guidesDirty = true;
    this.fitted = true;
  }

  setCameraPreset(preset: CameraPreset): void {
    const dirs = {
      top: new THREE.Vector3(0, -0.00001, 1),
      front: new THREE.Vector3(0, -1, 0),
      bottom: new THREE.Vector3(0, -0.00001, -1),
      back: new THREE.Vector3(0, 1, 0),
      left: new THREE.Vector3(-1, 0, 0),
      right: new THREE.Vector3(1, 0, 0),
      iso: new THREE.Vector3(0.62, -1, 0.72),
      fit: this.camera.position.clone().sub(this.controls.target),
    };
    this.framedIds = undefined;
    this.frame(this.poses.boxes(), dirs[preset]);
  }

  zoom(scale: number): void {
    this.fitted = false;
    this.camera.position.lerp(this.controls.target, 1 - scale);
    this.controls.update();
  }

  needsVisibleGeometry(doc: AssemblyDocument): boolean {
    return Object.values(doc.instances).some(inst =>
      inst.visible && !this.currentDoc?.instances[inst.instance_id]?.visible);
  }

  clearSelection(): void {
    this.setSelection(null);
  }

  private projectGuides(): void {
    if (!this.onProjection) return;
    const { clientWidth: width, clientHeight: height } = this.container;
    const rotation = this.camera.quaternion.clone().invert();
    const axes = [new THREE.Vector3(1, 0, 0), new THREE.Vector3(0, 1, 0), new THREE.Vector3(0, 0, 1)];
    const anchors = this.poses.anchors(this.selectedInstanceId)
      .filter(({ point }) => Math.abs(point.project(this.camera).z) <= 1);
    const witness = projectWitness(this.camera, this.witnessPoints);
    this.onProjection({ width, height, axes: axes.map(a => a.applyQuaternion(rotation)), anchors, witness });
  }

  /** Upload zero-copy decoded ASMK binary mesh bundle and rebuild Three.js scene & GPU ID-Buffer. */
  syncScene(doc: AssemblyDocument, meshBundle: DecodedMeshBundle): void {
    const firstScene = !this.currentDoc || !this.partRoot.children.length;
    this.cancelDrag();
    this.clearMatePreview();
    this.poses.clear();
    if (this.currentDoc?.document_id !== doc.document_id) {
      this.poses.setFocus(null);
      this.selectedInstanceId = null;
      this.framedIds = undefined;
    }
    this.currentDoc = doc;
    this.selectedTarget = null;
    this.hoverTarget = null;

    // 1. Rebuild per-definition BufferGeometries (with aBrepId float attribute for GPU ID-Buffer)
    for (const entry of this.defGeometries.values()) {
      entry.meshGeo.dispose();
      entry.edgeGeo.dispose();
    }
    this.defGeometries.clear();

    for (const [defId, raw] of meshBundle.meshes.entries()) {
      const meshGeo = new THREE.BufferGeometry();
      meshGeo.setAttribute("position", new THREE.BufferAttribute(raw.positions, 3));
      meshGeo.setAttribute("normal", new THREE.BufferAttribute(raw.normals, 3));
      meshGeo.setAttribute("aBrepId", new THREE.BufferAttribute(Float32Array.from(raw.faceIds), 1));
      meshGeo.setIndex(new THREE.BufferAttribute(raw.indices, 1));
      meshGeo.computeBoundingBox();

      const edgeGeo = new THREE.BufferGeometry();
      edgeGeo.setAttribute("position", new THREE.BufferAttribute(raw.edgePositions, 3));
      edgeGeo.setAttribute("aBrepId", new THREE.BufferAttribute(Float32Array.from(raw.edgeIds), 1));

      this.defGeometries.set(defId, { meshGeo, edgeGeo, raw });
    }

    // 2. Clear visual roots & GPU ID-Buffer
    this.clearGroup(this.partRoot);
    this.clearGroup(this.edgeRoot);
    this.clearGroup(this.portRoot);
    this.instanceVisuals.clear();
    this.instancedGroups.clear();

    this.picker.clear();

    // 3. Separate hardware-instanced groups (standard fasteners!) from unique engineering parts
    const groupedByInstancing = new Map<string, PartInstance[]>();
    const standaloneInstances: PartInstance[] = [];
    for (const inst of Object.values(doc.instances)) {
      if (!inst.visible) continue;
      const box = this.defGeometries.get(inst.definition_id)?.meshGeo.boundingBox;
      if (!box) continue;
      this.poses.add(inst.instance_id, box,
        this.matrixFromTransform(inst.transform.translation_mm, inst.transform.quaternion_xyzw), inst.visible);
      if (inst.instancing_group_id) {
        const list = groupedByInstancing.get(inst.instancing_group_id) ?? [];
        list.push(inst);
        groupedByInstancing.set(inst.instancing_group_id, list);
      } else {
        standaloneInstances.push(inst);
      }
    }

    let slotCounter = 1;

    // 4. Mount standalone parts with full B-Rep Face + Edge + Port GPU ID-Buffer registration
    for (const inst of standaloneInstances) {
      const defn = doc.definitions[inst.definition_id];
      const geoEntry = this.defGeometries.get(inst.definition_id);
      if (!defn || !geoEntry) continue;

      const matWorld = this.poses.matrixForDraw(inst.instance_id);
      const slot = slotCounter++;
      this.picker.registerSlot(slot, {
        instanceId: inst.instance_id,
        definitionId: inst.definition_id,
        portUuids: defn.ports.map((p) => p.port_uuid),
      });

      const pbrMat = new THREE.MeshStandardMaterial({
        color: new THREE.Color(defn.color_hex || "#6a7d91"),
        metalness: defn.metallic ?? 0.55,
        roughness: defn.roughness ?? 0.35,
        polygonOffset: true,
        polygonOffsetFactor: 1,
        polygonOffsetUnits: 1,
        wireframe: this.wireframe,
      });

      const mesh = new THREE.Mesh(geoEntry.meshGeo, pbrMat);
      mesh.matrixAutoUpdate = false;
      mesh.matrix.copy(matWorld);
      mesh.matrixWorld.copy(matWorld);
      mesh.castShadow = true;
      mesh.receiveShadow = true;
      this.partRoot.add(mesh);

      const edgeMat = new THREE.LineBasicMaterial({
        color: 0x22353e,
        transparent: true,
        depthWrite: false,
        opacity: 0.4,
      });
      const edges = new THREE.LineSegments(geoEntry.edgeGeo, edgeMat);
      edges.matrixAutoUpdate = false;
      edges.matrix.copy(matWorld);
      edges.matrixWorld.copy(matWorld);
      this.edgeRoot.add(edges);

      const pickMesh = this.picker.addFacePickMesh(geoEntry.meshGeo, slot, matWorld);
      const pickEdges = this.picker.addEdgePickLines(geoEntry.edgeGeo, slot, matWorld);

      // Mount magnetic Port Anchor glyphs + GPU Port picking proxies
      const portGroup = new THREE.Group();
      portGroup.matrixAutoUpdate = false;
      portGroup.matrix.copy(matWorld);
      portGroup.matrixWorld.copy(matWorld);
      const portPickMeshes: THREE.Mesh[] = [];

      defn.ports.forEach((port, idx) => {
        const glyph = this.createPortGlyph(port);
        portGroup.add(glyph);

        const portWorldMat = matWorld.clone().multiply(
          new THREE.Matrix4().makeTranslation(port.origin_mm[0], port.origin_mm[1], port.origin_mm[2])
        );
        portPickMeshes.push(this.picker.addPortPickGlyph(this.portPickSphereGeo, slot, idx + 1, portWorldMat));
      });
      this.portRoot.add(portGroup);

      this.instanceVisuals.set(inst.instance_id, {
        mesh,
        edges,
        pickMesh,
        pickEdges,
        portGroup,
        portPickMeshes,
      });
    }

    // 5. Batch identical fasteners while preserving a separate picking slot for each occurrence.
    for (const [groupId, members] of groupedByInstancing.entries()) {
      const first = members[0];
      const defn = doc.definitions[first.definition_id];
      const geoEntry = this.defGeometries.get(first.definition_id);
      if (!defn || !geoEntry) continue;

      const mat = new THREE.MeshStandardMaterial({
        color: new THREE.Color(defn.color_hex || "#30363d"),
        metalness: defn.metallic ?? 0.85,
        roughness: defn.roughness ?? 0.25,
        polygonOffset: true,
        polygonOffsetFactor: 1,
        polygonOffsetUnits: 1,
        wireframe: this.wireframe,
      });
      const instMesh = new THREE.InstancedMesh(geoEntry.meshGeo, mat, members.length);
      const memberSlots: number[] = [];
      const memberMatrices: THREE.Matrix4[] = [];
      members.forEach((m, idx) => {
        const slot = slotCounter++;
        this.picker.registerSlot(slot, {
          instanceId: m.instance_id,
          definitionId: m.definition_id,
          portUuids: defn.ports.map((p) => p.port_uuid),
        });
        const matW = this.poses.matrixForDraw(m.instance_id);
        instMesh.setMatrixAt(idx, matW);
        memberSlots.push(slot);
        memberMatrices.push(matW);
      });
      instMesh.instanceMatrix.needsUpdate = true;
      instMesh.castShadow = true;
      instMesh.receiveShadow = true;
      this.partRoot.add(instMesh);
      const pickInstMesh = this.picker.addInstancedFacePickMesh(
        geoEntry.meshGeo,
        memberSlots,
        memberMatrices
      );
      // Draw and pick all fastener outlines in one batch, sharing pose and slot
      // attributes. Applying a focus mask therefore also hides their B-Rep edges.
      const edgeBatch = new THREE.InstancedBufferGeometry();
      edgeBatch.instanceCount = members.length;
      edgeBatch.setAttribute("position", geoEntry.edgeGeo.getAttribute("position"));
      edgeBatch.setAttribute("aBrepId", geoEntry.edgeGeo.getAttribute("aBrepId"));
      edgeBatch.setAttribute("aInstanceSlot", pickInstMesh.geometry.getAttribute("aInstanceSlot"));
      edgeBatch.setAttribute("instanceMatrix", instMesh.instanceMatrix);
      const edges = new THREE.LineSegments(edgeBatch, new THREE.ShaderMaterial({
        transparent: true,
        depthWrite: false,
        vertexShader: `
          attribute mat4 instanceMatrix;
          void main() {
            gl_Position = projectionMatrix * modelViewMatrix * instanceMatrix * vec4(position, 1.);
          }
        `,
        fragmentShader: `void main() { gl_FragColor = vec4(.09, .16, .2, .34); }`,
      }));
      edges.frustumCulled = false;
      this.edgeRoot.add(edges);
      this.instancedGroups.set(groupId, {
        instMesh,
        pickInstMesh,
        edges,
        pickEdges: this.picker.addInstancedEdgePickLines(edgeBatch),
        memberIds: members.map((m) => m.instance_id),
      });
    }

    this.edgeRoot.visible = this.showEdges;
    this.portRoot.visible = this.showPorts;
    this.rebuildHighlight();
    this.applyVisualPoses();
    this.fitStudio();
    if (firstScene) this.setCameraPreset("iso");
  }

  /** Never replace the shared geometry when scrubbing the timeline or changing focus. */
  showDynamics(enabled: boolean): void {
    this.poses.showDynamics(enabled);
    this.applyVisualPoses();
  }

  applyPoseStream(poseStream: DecodedPoseStream, dynamics = false): void {
    for (const [id, pose] of poseStream.poses) {
      this.poses.update(id, this.matrixFromTransform(pose.translation, pose.quaternion), pose.visible, dynamics);
    }
    this.applyVisualPoses();
  }

  private applyVisualPoses(draggedId?: string): void {
    const previewId = this.matePreviewRoot.userData.instanceId;
    if (previewId) this.matePreviewRoot.visible = this.poses.isVisible(previewId);
    for (const [id, vis] of this.instanceVisuals) {
      if (draggedId && id !== draggedId) continue;
      const mat = this.poses.matrixForDraw(id);
      const visible = this.poses.isVisible(id);
      for (const obj of [vis.mesh, vis.edges, vis.pickMesh, vis.pickEdges, vis.portGroup]) {
        if (!obj) continue;
        obj.matrix.copy(mat);
        obj.matrixWorldNeedsUpdate = true;
        obj.visible = visible && (obj !== vis.pickEdges || this.showEdges);
      }
      const inst = this.currentDoc?.instances[id];
      const ports = inst && this.currentDoc?.definitions[inst.definition_id]?.ports;
      vis.portPickMeshes?.forEach((pm, idx) => {
        const port = ports?.[idx];
        pm.visible = !!port && visible && this.showPorts;
        if (!port) return;
        pm.matrix.makeTranslation(...port.origin_mm).premultiply(mat);
        pm.matrixWorldNeedsUpdate = true;
      });
    }

    for (const { instMesh, pickInstMesh, edges, pickEdges, memberIds } of this.instancedGroups.values()) {
      if (draggedId && !memberIds.includes(draggedId)) continue;
      let anyVisible = false;
      memberIds.forEach((id, index) => {
        const mat = this.poses.matrixForDraw(id);
        instMesh.setMatrixAt(index, mat);
        pickInstMesh.setMatrixAt(index, mat);
        anyVisible ||= this.poses.isVisible(id);
      });
      edges.visible = anyVisible;
      pickEdges.visible = anyVisible && this.showEdges;
      for (const mesh of [instMesh, pickInstMesh]) {
        mesh.visible = anyVisible;
        mesh.boundingSphere = null;
        mesh.instanceMatrix.needsUpdate = true;
      }
    }

    // Moving a selected face must not walk and re-upload its triangles on each playback frame.
    for (const overlay of this.highlightRoot.children) {
      const id = overlay.userData.instanceId;
      overlay.visible = this.poses.isVisible(id);
      if (!overlay.visible) continue;
      const matrix = this.poses.matrixForDraw(id);
      if (overlay.userData.portOrigin) {
        overlay.position.set(...overlay.userData.portOrigin as [number, number, number]).applyMatrix4(matrix);
        overlay.lookAt(this.camera.position);
      } else {
        overlay.matrix.copy(matrix);
        overlay.matrixWorldNeedsUpdate = true;
      }
    }
    this.sceneMoved();
    this.picker.markDirty();
  }

  private createPortGlyph(port: PortDatum): THREE.Group {
    const g = new THREE.Group();
    g.position.set(port.origin_mm[0], port.origin_mm[1], port.origin_mm[2]);
    const color = port.health === "broken" ? CONFLICT : PORT_COLORS[port.interface_type] ?? SELECTED;

    const dotMat = new THREE.MeshBasicMaterial({ color, depthTest: false });
    const dot = new THREE.Mesh(this.portSphereGeo, dotMat);
    dot.renderOrder = 15;
    g.add(dot);

    // Outward Z normal arrow
    const zDir = new THREE.Vector3(...port.z_axis).normalize();
    const arrowZ = new THREE.ArrowHelper(zDir, new THREE.Vector3(0, 0, 0), 16, color, 5, 3);
    g.add(arrowZ);

    // X reference tick
    const xDir = new THREE.Vector3(...port.x_axis).normalize();
    const arrowX = new THREE.ArrowHelper(xDir, new THREE.Vector3(0, 0, 0), 9, 0xf8fafc, 2.5, 1.8);
    g.add(arrowX);

    return g;
  }

  /** Render crisp GPU topological highlight for hovered & selected B-Rep face / edge / port. */
  private rebuildHighlight(): void {
    this.clearGroup(this.highlightRoot);
    if (!this.currentDoc) return;

    if (this.selectedInstanceId && this.poses.isVisible(this.selectedInstanceId)) {
      const inst = this.currentDoc.instances[this.selectedInstanceId];
      const geo = inst && this.defGeometries.get(inst.definition_id);
      if (geo) this.drawTint(this.highlightRoot, geo, this.poses.matrixForDraw(inst.instance_id), 0.23);
    }

    const targets: Array<{ target: PickedTarget; color: number; opacity: number }> = [];
    if (this.selectedTarget && this.selectedTarget.kind !== "none") {
      targets.push({ target: this.selectedTarget, color: SELECTED, opacity: 0.48 });
    }
    if (
      this.hoverTarget &&
      this.hoverTarget.kind !== "none" &&
      (this.hoverTarget.instanceId !== this.selectedTarget?.instanceId ||
        this.hoverTarget.brepId !== this.selectedTarget?.brepId ||
        this.hoverTarget.kind !== this.selectedTarget?.kind)
    ) {
      targets.push({ target: this.hoverTarget, color: 0x41c5c1, opacity: 0.26 });
    }

    for (const { target, color, opacity } of targets) {
      if (!target.instanceId || !target.definitionId) continue;
      if (!this.poses.isVisible(target.instanceId)) continue;
      const instMatrix = this.poses.matrixForDraw(target.instanceId);
      const geoEntry = this.defGeometries.get(target.definitionId);
      if (!geoEntry) continue;

      if (target.kind === "face") {
        const { positions, indices, faceIds } = geoEntry.raw;
        const triVerts: number[] = [];
        for (let i = 0; i < indices.length; i += 3) {
          const i0 = indices[i];
          if (faceIds[i0] === target.brepId) {
            const i1 = indices[i + 1];
            const i2 = indices[i + 2];
            triVerts.push(
              positions[i0 * 3], positions[i0 * 3 + 1], positions[i0 * 3 + 2],
              positions[i1 * 3], positions[i1 * 3 + 1], positions[i1 * 3 + 2],
              positions[i2 * 3], positions[i2 * 3 + 1], positions[i2 * 3 + 2]
            );
          }
        }
        if (triVerts.length > 0) {
          const hGeo = new THREE.BufferGeometry();
          hGeo.setAttribute("position", new THREE.Float32BufferAttribute(triVerts, 3));
          const hMat = new THREE.MeshBasicMaterial({
            color,
            transparent: true,
            opacity,
            depthTest: true,
            polygonOffset: true,
            polygonOffsetFactor: -2,
            polygonOffsetUnits: -2,
            side: THREE.DoubleSide,
          });
          const hMesh = new THREE.Mesh(hGeo, hMat);
          hMesh.userData.instanceId = target.instanceId;
          hMesh.renderOrder = 4;
          hMesh.matrixAutoUpdate = false;
          hMesh.matrix.copy(instMatrix);
          hMesh.matrixWorld.copy(instMatrix);
          this.highlightRoot.add(hMesh);
        }
      } else if (target.kind === "edge") {
        const { edgePositions, edgeIds } = geoEntry.raw;
        const segVerts: number[] = [];
        for (let i = 0; i < edgeIds.length; i += 2) {
          if (edgeIds[i] === target.brepId) {
            segVerts.push(
              edgePositions[i * 3], edgePositions[i * 3 + 1], edgePositions[i * 3 + 2],
              edgePositions[(i + 1) * 3], edgePositions[(i + 1) * 3 + 1], edgePositions[(i + 1) * 3 + 2]
            );
          }
        }
        if (segVerts.length > 0) {
          const eGeo = new THREE.BufferGeometry();
          eGeo.setAttribute("position", new THREE.Float32BufferAttribute(segVerts, 3));
          const eMat = new THREE.LineBasicMaterial({ color, depthTest: false });
          const eLines = new THREE.LineSegments(eGeo, eMat);
          eLines.userData.instanceId = target.instanceId;
          eLines.renderOrder = 18;
          eLines.matrixAutoUpdate = false;
          eLines.matrix.copy(instMatrix);
          eLines.matrixWorld.copy(instMatrix);
          this.highlightRoot.add(eLines);
        }
      } else if (target.kind === "port" && target.portUuid) {
        const defn = this.currentDoc.definitions[target.definitionId];
        const port = defn?.ports.find((p) => p.port_uuid === target.portUuid);
        if (port) {
          const ringGeo = new THREE.RingGeometry(4.5, 6.2, 24);
          const ringMat = new THREE.MeshBasicMaterial({ color, side: THREE.DoubleSide, depthTest: false });
          const ring = new THREE.Mesh(ringGeo, ringMat);
          ring.userData.instanceId = target.instanceId;
          ring.userData.portOrigin = port.origin_mm;
          ring.renderOrder = 22;
          const pos = new THREE.Vector3(...port.origin_mm).applyMatrix4(instMatrix);
          ring.position.copy(pos);
          ring.lookAt(this.camera.position);
          this.highlightRoot.add(ring);
        }
      }
    }
  }

  private matrixFromTransform(
    t: [number, number, number],
    q: [number, number, number, number]
  ): THREE.Matrix4 {
    const mat = new THREE.Matrix4();
    mat.compose(
      new THREE.Vector3(t[0], t[1], t[2]),
      new THREE.Quaternion(q[0], q[1], q[2], q[3]),
      new THREE.Vector3(1, 1, 1)
    );
    return mat;
  }

  private clearGroup(group: THREE.Group): void {
    const disposeTransientGeos =
      group === this.highlightRoot ||
      group === this.matePreviewRoot ||
      group === this.overlayRoot ||
      group === this.snapPreviewRoot ||
      group === this.forceVectorRoot ||
      group === this.portRoot;
    while (group.children.length > 0) {
      const child = group.children[0];
      group.remove(child);
      child.traverse((obj) => {
        const m = obj as THREE.Mesh | THREE.LineSegments;
        if (m instanceof THREE.InstancedMesh) m.dispose();
        // Dispose transient geometries (including ArrowHelper line/cone geometries in portRoot!),
        // while preserving shared port sphere templates and per-definition B-Rep geometries.
        if (
          disposeTransientGeos &&
          !obj.userData.sharedGeometry &&
          m.geometry &&
          m.geometry !== this.portSphereGeo &&
          m.geometry !== this.portPickSphereGeo
        ) {
          m.geometry.dispose();
        }
        if (m.material) {
          if (Array.isArray(m.material)) m.material.forEach((mat) => mat.dispose());
          else m.material.dispose();
        }
      });
    }
  }

  private readonly animate = (): void => {
    this.rafId = requestAnimationFrame(this.animate);
    this.controls.update();
    this.renderer.render(this.scene, this.camera);
    if (this.guidesDirty) {
      this.guidesDirty = false;
      this.projectGuides();
    }

    this.frameCounter++;
    const now = performance.now();
    if (now - this.lastFpsTick >= 500) {
      this.currentFps = Math.round((this.frameCounter * 1000) / (now - this.lastFpsTick));
      this.frameCounter = 0;
      this.lastFpsTick = now;
      this.onStatsCb?.({
        rendererLabel: this.rendererLabel,
        fps: this.currentFps,
        drawCalls: this.renderer.info.render.calls,
        triangles: this.renderer.info.render.triangles,
        instancedGroups: this.instancedGroups.size,
      });
    }
  };

  dispose(): void {
    cancelAnimationFrame(this.rafId);
    if (this.hoverRafId !== 0) {
      cancelAnimationFrame(this.hoverRafId);
      this.hoverRafId = 0;
    }
    this.resizeObserver.disconnect();
    const el = this.renderer.domElement;
    el.removeEventListener("pointerleave", this.handleLeave);
    el.removeEventListener("pointermove", this.handlePointerMove);
    this.cancelDrag();
    el.removeEventListener("pointerdown", this.handlePointerDown, true);
    el.removeEventListener("pointercancel", this.cancelDrag);
    el.removeEventListener("lostpointercapture", this.handleCaptureLoss);
    window.removeEventListener("keydown", this.handleEscape, true);
    window.removeEventListener("blur", this.cancelDrag);
    el.removeEventListener("pointerup", this.handlePointerUp);
    this.clearGroup(this.partRoot);
    this.clearGroup(this.edgeRoot);
    this.clearGroup(this.portRoot);
    this.clearGroup(this.highlightRoot);
    this.clearGroup(this.overlayRoot);
    this.clearGroup(this.snapPreviewRoot);
    this.clearMatePreview();
    this.clearGroup(this.forceVectorRoot);
    this.controls.dispose();
    this.picker.dispose();
    for (const entry of this.defGeometries.values()) {
      entry.meshGeo.dispose();
      entry.edgeGeo.dispose();
    }
    this.portSphereGeo.dispose();
    this.portPickSphereGeo.dispose();
    this.studio.dispose();
    this.renderer.dispose();
    el.remove();
  }
}
