/**
 * 120FPS Industrial PBR Three.js Viewport (WebGPU probe + WebGL2 engine, Hardware Instancing,
 * Zero-Reupload Pose Streaming, Exact GPU Offscreen ID-Buffer Picking & Topological Face/Edge Highlight).
 */

import * as THREE from "three";
import { OrbitControls } from "three/examples/jsm/controls/OrbitControls.js";
import type { DecodedMeshBundle, DecodedPickingMesh, DecodedPoseStream } from "../ipc/binaryProtocol";
import type {
  AssemblyDocument,
  PartInstance,
  PickedTarget,
  PortDatum,
  SupportReaction,
} from "../types/engine";
import { frameParts } from "./framing";
import { Studio } from "./Studio";
import { IdBufferPicker } from "./IdBufferPicker";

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

const COMPATIBLE_PORT_PAIRS = new Set<string>([
  "bolted-plane|bolted-plane",
  "bolted-plane|clamp-plane",
  "clamp-plane|bolted-plane",
  "clamp-plane|clamp-plane",
  "shaft-axis|bearing-bore",
  "bearing-bore|shaft-axis",
  "shaft-axis|shaft-axis",
  "pilot-register|pilot-register",
  "mounting-frame|mounting-frame",
  "fastener-axis|bolted-plane",
  "bolted-plane|fastener-axis",
  "fastener-axis|bearing-bore",
  "bearing-bore|fastener-axis",
]);

export interface MagneticSnapHoverCandidate {
  parentInstanceId: string;
  parentPortUuid: string;
  childInstanceId: string;
  childPortUuid: string;
  distanceMm: number;
  parentWorldPos: [number, number, number];
  childWorldPos: [number, number, number];
}

export interface Projection {
  width: number;
  height: number;
  axes: THREE.Vector3[];
  anchors: { id: string; point: THREE.Vector3 }[];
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
  private readonly snapPreviewRoot = new THREE.Group();
  private readonly forceVectorRoot = new THREE.Group();

  private readonly defGeometries = new Map<string, { meshGeo: THREE.BufferGeometry; edgeGeo: THREE.BufferGeometry; raw: DecodedPickingMesh }>();
  private readonly instanceVisuals = new Map<string, { mesh?: THREE.Mesh; edges?: THREE.LineSegments; pickMesh?: THREE.Mesh; pickEdges?: THREE.LineSegments; portGroup?: THREE.Group; portPickMeshes?: THREE.Mesh[] }>();
  private readonly instancedGroups = new Map<string, { instMesh: THREE.InstancedMesh; pickInstMesh?: THREE.InstancedMesh; memberIds: string[] }>();
  private readonly instancedMemberLookup = new Map<string, { groupId: string; index: number }>();
  private readonly hiddenZeroMatrix = new THREE.Matrix4().makeScale(0, 0, 0);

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
  private readonly onFreeMoveDropCb?: (
    instanceId: string,
    translation: [number, number, number],
    quaternion: [number, number, number, number]
  ) => void;

  private pointerDownPos = { x: 0, y: 0 };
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
    this.onFreeMoveDropCb = callbacks.onFreeMoveDrop;

    this.scene = new THREE.Scene();

    const width = Math.max(1, container.clientWidth);
    const height = Math.max(1, container.clientHeight);

    // Engineering Z-up coordinate system (matches OCCT / STEP / Chrono!)
    this.camera = new THREE.PerspectiveCamera(32, width / height, 0.5, 10000);
    this.camera.up.set(0, 0, 1);
    this.camera.position.set(220, -240, 175);

    this.renderer = new THREE.WebGLRenderer({
      antialias: true,
      alpha: true,
      powerPreference: "high-performance",
      preserveDrawingBuffer: false,
    });
    this.renderer.setPixelRatio(Math.min(window.devicePixelRatio || 1, 2));
    this.renderer.setSize(width, height);
    this.renderer.toneMapping = THREE.ACESFilmicToneMapping;
    this.renderer.toneMappingExposure = 1.02;
    container.appendChild(this.renderer.domElement);

    this.rendererLabel = "WebGL2 PBR · 32-bit ID-Buf";

    this.controls = new OrbitControls(this.camera, this.renderer.domElement);
    this.controls.enableDamping = true;
    this.controls.dampingFactor = 0.08;
    this.controls.target.set(0, 0, 20);
    this.controls.addEventListener("change", () => {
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
    el.addEventListener("pointerdown", this.handlePointerDown);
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
          this.updateFreeDragVisualAndSnapPreview(
            this.activeDrag.instanceId,
            posArr,
            this.activeDrag.quaternion
          );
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
    this.pointerDownPos = { x: ev.clientX, y: ev.clientY };
    if (this.dragMode && ev.button === 0 && this.currentDoc) {
      const rect = this.renderer.domElement.getBoundingClientRect();
      const x = ev.clientX - rect.left;
      const y = ev.clientY - rect.top;
      const pick = this.picker.pickAtCssCoords(this.renderer, this.camera, x, y, rect.width, rect.height);
      if (pick.instanceId) {
        const inst = this.currentDoc.instances[pick.instanceId];
        if (inst && !inst.fixed) {
          const vis = this.instanceVisuals.get(pick.instanceId);
          const bodyPos = new THREE.Vector3();
          if (vis?.mesh) {
            bodyPos.setFromMatrixPosition(vis.mesh.matrix);
          } else {
            bodyPos.set(...inst.transform.translation_mm);
          }
          const camDir = new THREE.Vector3();
          this.camera.getWorldDirection(camDir);
          const plane = new THREE.Plane().setFromNormalAndCoplanarPoint(camDir.negate(), bodyPos);
          const ndc = new THREE.Vector2((x / Math.max(1, rect.width)) * 2 - 1, -(y / Math.max(1, rect.height)) * 2 + 1);
          this.raycaster.setFromCamera(ndc, this.camera);
          const hitPt = new THREE.Vector3();
          if (this.raycaster.ray.intersectPlane(plane, hitPt)) {
            const isMechanismBody = Object.values(this.currentDoc.kinematic_joints ?? {}).some(
              (j) =>
                j.enabled &&
                (j.child_instance_id === pick.instanceId || j.parent_instance_id === pick.instanceId)
            );
            this.activeSnapCandidate = null;
            this.activeDrag = {
              instanceId: pick.instanceId,
              mode: isMechanismBody ? "mechanism" : "free_snap",
              plane,
              offset: bodyPos.clone().sub(hitPt),
              quaternion: [...inst.transform.quaternion_xyzw] as [number, number, number, number],
              latestTranslation: [bodyPos.x, bodyPos.y, bodyPos.z],
            };
            this.controls.enabled = false;
          }
        }
      }
    }
  };

  private readonly handlePointerUp = (ev: PointerEvent): void => {
    if (this.activeDrag) {
      const finished = this.activeDrag;
      const snapCand = this.activeSnapCandidate;
      this.activeDrag = null;
      this.activeSnapCandidate = null;
      this.clearGroup(this.snapPreviewRoot);
      this.controls.enabled = true;
      if (finished.mode === "free_snap") {
        if (snapCand) {
          this.onFreeSnapDropCb?.(snapCand);
        } else {
          this.onFreeMoveDropCb?.(
            finished.instanceId,
            finished.latestTranslation,
            finished.quaternion
          );
        }
      }
      return;
    }
    if (ev.button !== 0) return;
    const dist = Math.hypot(ev.clientX - this.pointerDownPos.x, ev.clientY - this.pointerDownPos.y);
    if (dist > 5) return; // Orbit drag, not a click pick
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
    if (this.fitted) this.setCameraPreset("fit");
  }

  private updateFreeDragVisualAndSnapPreview(
    instanceId: string,
    translation: [number, number, number],
    quaternion: [number, number, number, number]
  ): void {
    if (!this.currentDoc) return;
    const matWorld = this.matrixFromTransform(translation, quaternion);
    const vis = this.instanceVisuals.get(instanceId);
    if (vis) {
      if (vis.mesh) {
        vis.mesh.matrix.copy(matWorld);
        vis.mesh.matrixWorld.copy(matWorld);
      }
      if (vis.edges) {
        vis.edges.matrix.copy(matWorld);
        vis.edges.matrixWorld.copy(matWorld);
      }
      if (vis.pickMesh) {
        vis.pickMesh.matrix.copy(matWorld);
        vis.pickMesh.matrixWorld.copy(matWorld);
      }
      if (vis.pickEdges) {
        vis.pickEdges.matrix.copy(matWorld);
        vis.pickEdges.matrixWorld.copy(matWorld);
      }
      if (vis.portGroup) {
        vis.portGroup.matrix.copy(matWorld);
        vis.portGroup.matrixWorld.copy(matWorld);
      }
    }
    this.picker.markDirty();

    // Evaluate real-time 3D proximity against all compatible Ports on other visible parts!
    const draggedInst = this.currentDoc.instances[instanceId];
    const draggedDef = draggedInst ? this.currentDoc.definitions[draggedInst.definition_id] : null;
    this.clearGroup(this.snapPreviewRoot);
    this.activeSnapCandidate = null;
    if (!draggedDef) return;

    const CAPTURE_RADIUS_MM = 38.0;
    let best: MagneticSnapHoverCandidate | null = null;

    for (const cPort of draggedDef.ports) {
      if (cPort.health === "broken") continue;
      const cWorld = new THREE.Vector3(...cPort.origin_mm).applyMatrix4(matWorld);

      for (const other of Object.values(this.currentDoc.instances)) {
        if (other.instance_id === instanceId || !other.visible || other.owner_modifier_id) continue;
        const otherDef = this.currentDoc.definitions[other.definition_id];
        if (!otherDef) continue;
        const otherMat = this.getInstanceWorldMatrix(other.instance_id);
        if (!otherMat) continue;

        for (const pPort of otherDef.ports) {
          if (pPort.health === "broken") continue;
          if (!COMPATIBLE_PORT_PAIRS.has(`${pPort.interface_type}|${cPort.interface_type}`)) continue;
          const pWorld = new THREE.Vector3(...pPort.origin_mm).applyMatrix4(otherMat);
          const dist = cWorld.distanceTo(pWorld);
          if (dist <= CAPTURE_RADIUS_MM && (!best || dist < best.distanceMm)) {
            best = {
              parentInstanceId: other.instance_id,
              parentPortUuid: pPort.port_uuid,
              childInstanceId: instanceId,
              childPortUuid: cPort.port_uuid,
              distanceMm: dist,
              parentWorldPos: [pWorld.x, pWorld.y, pWorld.z],
              childWorldPos: [cWorld.x, cWorld.y, cWorld.z],
            };
          }
        }
      }
    }

    if (best) {
      this.activeSnapCandidate = best;
      // Draw glowing emerald magnetic capture beam + target port ring
      const lineGeo = new THREE.BufferGeometry().setFromPoints([
        new THREE.Vector3(...best.childWorldPos),
        new THREE.Vector3(...best.parentWorldPos),
      ]);
      const lineMat = new THREE.LineBasicMaterial({ color: 0x34d399, depthTest: false });
      const beam = new THREE.Line(lineGeo, lineMat);
      beam.renderOrder = 30;
      this.snapPreviewRoot.add(beam);

      for (const pt of [best.parentWorldPos, best.childWorldPos]) {
        const ringGeo = new THREE.RingGeometry(4.2, 6.6, 24);
        const ringMat = new THREE.MeshBasicMaterial({
          color: 0x34d399,
          side: THREE.DoubleSide,
          depthTest: false,
        });
        const ring = new THREE.Mesh(ringGeo, ringMat);
        ring.renderOrder = 31;
        ring.position.set(pt[0], pt[1], pt[2]);
        ring.lookAt(this.camera.position);
        this.snapPreviewRoot.add(ring);
      }
    }
  }

  private getInstanceWorldMatrix(instanceId: string): THREE.Matrix4 | null {
    const vis = this.instanceVisuals.get(instanceId);
    if (vis?.mesh) {
      return vis.mesh.matrix;
    }
    const instLookup = this.instancedMemberLookup.get(instanceId);
    if (instLookup) {
      const grp = this.instancedGroups.get(instLookup.groupId);
      if (grp) {
        const mat = new THREE.Matrix4();
        grp.instMesh.getMatrixAt(instLookup.index, mat);
        return mat;
      }
    }
    const inst = this.currentDoc?.instances[instanceId];
    if (inst) {
      return this.matrixFromTransform(inst.transform.translation_mm, inst.transform.quaternion_xyzw);
    }
    return null;
  }

  setDragMode(enabled: boolean): void {
    this.dragMode = enabled;
    if (!enabled && this.activeDrag) {
      this.activeDrag = null;
      this.activeSnapCandidate = null;
      this.clearGroup(this.snapPreviewRoot);
      this.controls.enabled = true;
    }
    this.renderer.domElement.style.cursor = enabled ? "grab" : "default";
  }

  /** Render live 3D ChLinkBushing bearing/rail dynamic reaction force vectors in the viewport! */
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

  /** Render L3 collision witness spheres & axial insertion corridor vectors in 3D space. */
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
    for (const pt of opts.collisionPoints ?? []) {
      const geo = new THREE.SphereGeometry(5.5, 18, 14);
      const mat = new THREE.MeshBasicMaterial({
        color: 0xef4444,
        transparent: true,
        opacity: 0.88,
        depthTest: false,
      });
      const sphere = new THREE.Mesh(geo, mat);
      sphere.renderOrder = 25;
      sphere.position.set(pt[0], pt[1], pt[2]);
      this.overlayRoot.add(sphere);
    }
    if (opts.corridor) {
      const dir = new THREE.Vector3(...opts.corridor.axis).normalize();
      const origin = new THREE.Vector3(...opts.corridor.origin);
      const color = opts.corridor.insertable ? 0x34d399 : 0xef4444;
      const arrow = new THREE.ArrowHelper(dir, origin, Math.max(opts.corridor.distance, 20), color, 10, 6);
      this.overlayRoot.add(arrow);
    }
  }

  private syncPickerVisibility(): void {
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
      if (!this.showPorts && this.selectedTarget?.kind === "port") this.clearSelection();
    }
    if (opts.showEdges !== undefined) {
      this.showEdges = opts.showEdges;
      this.edgeRoot.visible = this.showEdges;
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
  }

  private sceneMoved(): void {
    this.renderer.shadowMap.needsUpdate = true;
    this.guidesDirty = true;
  }

  private visibleBoxes(): THREE.Box3[] {
    return this.partRoot.children.filter(child => child.visible).map(child => {
      if (child instanceof THREE.InstancedMesh) child.computeBoundingBox();
      return new THREE.Box3().setFromObject(child);
    });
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
    this.controls.target.copy(frameParts(this.camera, this.visibleBoxes(), dirs[preset]));
    this.controls.update();
    this.picker.markDirty();
    this.guidesDirty = true;
    this.fitted = true;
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
    this.selectedTarget = null;
    this.rebuildHighlight();
  }

  private projectGuides(): void {
    if (!this.onProjection) return;
    const { clientWidth: width, clientHeight: height } = this.container;
    const rotation = this.camera.quaternion.clone().invert();
    const axes = [new THREE.Vector3(1, 0, 0), new THREE.Vector3(0, 1, 0), new THREE.Vector3(0, 0, 1)];
    const anchors: Projection["anchors"] = [];
    if (this.instanceVisuals.size <= 8 && !this.instancedGroups.size) {
      for (const [id, { mesh }] of this.instanceVisuals) {
        if (!mesh?.visible || !mesh.geometry.boundingBox) continue;
        const point = mesh.geometry.boundingBox.getCenter(new THREE.Vector3())
          .applyMatrix4(mesh.matrix).project(this.camera);
        if (Math.abs(point.z) <= 1) anchors.push({ id, point });
      }
    }
    this.onProjection({ width, height, axes: axes.map(a => a.applyQuaternion(rotation)), anchors });
  }

  /** Upload zero-copy decoded ASMK binary mesh bundle and rebuild Three.js scene & GPU ID-Buffer. */
  syncScene(doc: AssemblyDocument, meshBundle: DecodedMeshBundle): void {
    const firstScene = !this.currentDoc || !this.partRoot.children.length;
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
    this.instancedMemberLookup.clear();
    this.picker.clear();

    // 3. Separate hardware-instanced groups (standard fasteners!) from unique engineering parts
    const groupedByInstancing = new Map<string, PartInstance[]>();
    const standaloneInstances: PartInstance[] = [];
    for (const inst of Object.values(doc.instances)) {
      if (!inst.visible) continue;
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

      const matWorld = this.matrixFromTransform(inst.transform.translation_mm, inst.transform.quaternion_xyzw);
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
        color: 0x172940,
        transparent: true,
        opacity: 0.55,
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

    // 5. Mount Hardware-Instanced groups WITH full 32-bit GPU ID-Buffer picking (1 draw call + exact per-instance click!)
    for (const [groupId, members] of groupedByInstancing.entries()) {
      const first = members[0];
      const defn = doc.definitions[first.definition_id];
      const geoEntry = this.defGeometries.get(first.definition_id);
      if (!defn || !geoEntry) continue;

      const mat = new THREE.MeshStandardMaterial({
        color: new THREE.Color(defn.color_hex || "#30363d"),
        metalness: defn.metallic ?? 0.85,
        roughness: defn.roughness ?? 0.25,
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
        const matW = this.matrixFromTransform(m.transform.translation_mm, m.transform.quaternion_xyzw);
        instMesh.setMatrixAt(idx, matW);
        memberSlots.push(slot);
        memberMatrices.push(matW);
        this.instancedMemberLookup.set(m.instance_id, { groupId, index: idx });
      });
      instMesh.instanceMatrix.needsUpdate = true;
      instMesh.castShadow = true;
      this.partRoot.add(instMesh);
      const pickInstMesh = this.picker.addInstancedFacePickMesh(
        geoEntry.meshGeo,
        memberSlots,
        memberMatrices
      );
      this.instancedGroups.set(groupId, {
        instMesh,
        pickInstMesh,
        memberIds: members.map((m) => m.instance_id),
      });
    }

    this.edgeRoot.visible = this.showEdges;
    this.portRoot.visible = this.showPorts;
    this.syncPickerVisibility();
    this.rebuildHighlight();
    const bounds = this.visibleBoxes().reduce((all, box) => all.union(box), new THREE.Box3());
    this.studio.fit(bounds);
    this.sceneMoved();
    if (firstScene) this.setCameraPreset("iso");
  }

  /** Fast-path pose update from ~5KB ASMK pose stream without re-uploading any mesh geometry! */
  applyPoseStream(poseStream: DecodedPoseStream): void {
    if (!this.currentDoc) return;
    for (const [instId, pose] of poseStream.poses.entries()) {
      const matWorld = this.matrixFromTransform(pose.translation, pose.quaternion);
      const vis = this.instanceVisuals.get(instId);
      if (vis) {
        if (vis.mesh) {
          vis.mesh.matrix.copy(matWorld);
          vis.mesh.matrixWorld.copy(matWorld);
          vis.mesh.visible = pose.visible;
        }
        if (vis.edges) {
          vis.edges.matrix.copy(matWorld);
          vis.edges.matrixWorld.copy(matWorld);
          vis.edges.visible = pose.visible;
        }
        if (vis.pickMesh) {
          vis.pickMesh.matrix.copy(matWorld);
          vis.pickMesh.matrixWorld.copy(matWorld);
          vis.pickMesh.visible = pose.visible;
        }
        if (vis.pickEdges) {
          vis.pickEdges.matrix.copy(matWorld);
          vis.pickEdges.matrixWorld.copy(matWorld);
          vis.pickEdges.visible = pose.visible && this.showEdges;
        }
        if (vis.portGroup) {
          vis.portGroup.matrix.copy(matWorld);
          vis.portGroup.matrixWorld.copy(matWorld);
          vis.portGroup.visible = pose.visible;
        }
        if (vis.portPickMeshes) {
          const inst = this.currentDoc.instances[instId];
          const defn = inst ? this.currentDoc.definitions[inst.definition_id] : null;
          if (defn) {
            defn.ports.forEach((p, idx) => {
              const pm = vis.portPickMeshes?.[idx];
              if (!pm) return;
              const portMat = matWorld
                .clone()
                .multiply(new THREE.Matrix4().makeTranslation(p.origin_mm[0], p.origin_mm[1], p.origin_mm[2]));
              pm.matrix.copy(portMat);
              pm.matrixWorld.copy(portMat);
              pm.visible = pose.visible && this.showPorts;
            });
          }
        }
      }
    }

    // Update hardware-instanced matrices AND their ID-Buffer pick matrices (collapse hidden instances cleanly)
    for (const group of this.instancedGroups.values()) {
      let dirty = false;
      group.memberIds.forEach((id, idx) => {
        const pose = poseStream.poses.get(id);
        if (!pose) return;
        const m = pose.visible
          ? this.matrixFromTransform(pose.translation, pose.quaternion)
          : this.hiddenZeroMatrix;
        group.instMesh.setMatrixAt(idx, m);
        group.pickInstMesh?.setMatrixAt(idx, m);
        dirty = true;
      });
      if (dirty) {
        group.instMesh.instanceMatrix.needsUpdate = true;
        if (group.pickInstMesh) {
          group.pickInstMesh.instanceMatrix.needsUpdate = true;
        }
      }
    }

    this.rebuildHighlight();
    this.sceneMoved();
    this.picker.markDirty();
  }

  private createPortGlyph(port: PortDatum): THREE.Group {
    const g = new THREE.Group();
    g.position.set(port.origin_mm[0], port.origin_mm[1], port.origin_mm[2]);
    const color = port.health === "broken" ? 0xef4444 : PORT_COLORS[port.interface_type] ?? 0x38bdf8;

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

    const targets: Array<{ target: PickedTarget; color: number; opacity: number }> = [];
    if (this.selectedTarget && this.selectedTarget.kind !== "none") {
      targets.push({ target: this.selectedTarget, color: 0xf59e0b, opacity: 0.48 });
    }
    if (
      this.hoverTarget &&
      this.hoverTarget.kind !== "none" &&
      (this.hoverTarget.instanceId !== this.selectedTarget?.instanceId ||
        this.hoverTarget.brepId !== this.selectedTarget?.brepId ||
        this.hoverTarget.kind !== this.selectedTarget?.kind)
    ) {
      targets.push({ target: this.hoverTarget, color: 0x38bdf8, opacity: 0.34 });
    }

    for (const { target, color, opacity } of targets) {
      if (!target.instanceId || !target.definitionId) continue;
      const instMatrix = this.getInstanceWorldMatrix(target.instanceId);
      const geoEntry = this.defGeometries.get(target.definitionId);
      if (!instMatrix || !geoEntry) continue;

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
      group === this.overlayRoot ||
      group === this.snapPreviewRoot ||
      group === this.forceVectorRoot ||
      group === this.portRoot;
    while (group.children.length > 0) {
      const child = group.children[0];
      group.remove(child);
      child.traverse((obj) => {
        const m = obj as THREE.Mesh | THREE.LineSegments;
        // Dispose transient geometries (including ArrowHelper line/cone geometries in portRoot!),
        // while preserving shared port sphere templates and per-definition B-Rep geometries.
        if (
          disposeTransientGeos &&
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
    el.removeEventListener("pointerdown", this.handlePointerDown);
    el.removeEventListener("pointerup", this.handlePointerUp);
    this.clearGroup(this.partRoot);
    this.clearGroup(this.edgeRoot);
    this.clearGroup(this.portRoot);
    this.clearGroup(this.highlightRoot);
    this.clearGroup(this.overlayRoot);
    this.clearGroup(this.snapPreviewRoot);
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
