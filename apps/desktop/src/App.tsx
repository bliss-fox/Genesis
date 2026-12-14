import React, { useCallback, useEffect, useRef, useState } from "react";
import { BillDialog } from "./components/BillDialog";
import { ProjectPreview } from "./components/ProjectPreview";
import { ViewportActions } from "./components/ViewportActions";
import { SweepTimeline } from "./components/SweepTimeline";
import { driveFraction, exactFrame, mateTransform, modeFor, splitSources, type Candidate, type MateRequest } from "./components/workflow";
import { reviewVerdict } from "./components/review";
import { instanceName, projectSubset } from "./components/parts";
import type { DecodedMeshBundle } from "./ipc/binaryProtocol";
import { AssemblyTree } from "./components/AssemblyTree";
import { Activity, AlertCircle, Boxes, Info, Mouse, X } from "lucide-react";
import type { InspectorTab } from "./components/workspaces";
import { Modal, ProgressNotice, Tool } from "./components/Controls";
import { InspectorPanel } from "./components/InspectorPanel";
import { TimelineScrubber } from "./components/TimelineScrubber";
import { TopToolbar } from "./components/TopToolbar";
import { ViewportHud } from "./components/ViewportHud";
import { EngineClient, type KernelHealth, type TauriKernelStatus } from "./ipc/client";
import type {
  ComputeCapabilities,
  CorridorReport,
  EngineStateSnapshot,
  L4ADynamicsResult,
  L4BInsertionResult,
  L4BMonteCarloResult,
  MechanismSolveResult,
  NarrowphasePairResult,
  PickedTarget,
  StaticVerificationReport,
  SweepResult,
  SweptVerificationReport,
  VerificationBill,
} from "./types/engine";
import { CadViewport, type Projection, type ViewportStats } from "./viewport/CadViewport";

const client = new EngineClient();
const getTargets = (child_instance_id: string, child_port_uuid: string) =>
  client.rpc<{ candidates: Candidate[] }>("preview_snap", { child_instance_id, child_port_uuid });

export const App: React.FC = () => {
  const viewportHostRef = useRef<HTMLDivElement | null>(null);
  const viewportRef = useRef<CadViewport | null>(null);
  const inspectFromViewport = useRef<(id: string) => boolean>(() => false);
  const guidesRef = useRef<((view: Projection) => void) | null>(null);
  const lastMeshRevRef = useRef<number>(-1);
  const lastPoseRevRef = useRef<number>(-1);
  const documentRef = useRef<EngineStateSnapshot["document"] | null>(null);

  const [health, setHealth] = useState<KernelHealth | null>(null);
  const [sidecarStatus, setSidecarStatus] = useState<TauriKernelStatus | null>(null);
  const [snapshot, setSnapshot] = useState<EngineStateSnapshot | null>(null);
  const [preview, setPreview] = useState(false);
  const project = React.useMemo(() => snapshot && projectSubset(snapshot.document), [snapshot]);
  const bundleRef = useRef<DecodedMeshBundle | null>(null);
  const [pending, setPending] = useState<string | null>(null);
  const busy = !!pending;
  const [toast, setToast] = useState<{ text: string; isError?: boolean } | null>(null);

  const [activeTab, setActiveTab] = useState<InspectorTab>("snap");
  const [selectedInstanceId, setSelectedInstanceId] = useState<string | null>(null);
  const [selectedPortUuid, setSelectedPortUuid] = useState<string | null>(null);
  const [hoverTarget, setHoverTarget] = useState<PickedTarget | null>(null);
  const [pickedTarget, setPickedTarget] = useState<PickedTarget | null>(null);

  const mode = modeFor(activeTab);
  const [isolation, setIsolation] = useState<{ ids: string[]; previous?: string[] } | null>(null);
  const isolated = isolation?.ids;
  const setIsolated = useCallback((ids: string[] | null) => setIsolation(ids ? { ids } : null), []);
  const [actionsOpen, setActionsOpen] = useState(false);
  const [selectedPair, setSelectedPair] = useState<NarrowphasePairResult | null>(null);
  const [mate, setMate] = useState<MateRequest | null>(null);
  const [readyMate, setReadyMate] = useState<MateRequest | null>(null);
  const [exported, setExported] = useState<{bill: VerificationBill; path: string} | null>(null);
  const [partPath, setPartPath] = useState<string | null>(null);
  const doc = snapshot?.document;
  const selection = selectedInstanceId && doc?.instances[selectedInstanceId] || null;
  const [compact, setCompact] = useState(() => window.innerWidth <= 900);
  const [showLeft, setShowLeft] = useState(!compact);
  const [showRight, setShowRight] = useState(!compact);
  useEffect(() => {
    const media = window.matchMedia("(max-width: 900px)");
    const resize = () => {
      setCompact(media.matches);
      setShowLeft(!media.matches && mode === "assembly");
      setShowRight(!media.matches);
    };
    media.addEventListener("change", resize);
    return () => media.removeEventListener("change", resize);
  }, [mode]);
  const [focus, setFocus] = useState(false);
  const [importPath, setImportPath] = useState<string | null>(null);
  const [grid, setGrid] = useState(true);
  const [showPorts, setShowPorts] = useState(false);
  const openTool = useCallback((tab: InspectorTab) => {
    if (modeFor(tab) !== mode) {
      setShowLeft(!compact && modeFor(tab) === "assembly");
      setDragMode(false);
      setActionsOpen(false);
      setIsolated(null);
    }
    setActiveTab(tab);
    setMate(null);
    setSelectedPair(null);
    setSweepPlaying(false);
    setDynamicsPlaying(false);
    setShowRight(true);
    if (compact) setShowLeft(false);
    setFocus(false);
  }, [compact, mode, setIsolated]);
  const selectInstance = (id: string) => {
    if (isolated && !isolated.includes(id)) setIsolated(null);
    setMate(null);
    setSelectedPair(null);
    setActionsOpen(true);
    viewportRef.current?.setSelection(id);
    if (compact) setShowLeft(false);
    setPickedTarget(null);
    setSelectedInstanceId(id);
    setSelectedPortUuid(null);
  };
  const [showEdges, setShowEdges] = useState(true);
  const [wireframe, setWireframe] = useState(false);
  const [dragMode, setDragMode] = useState(false);

  // M2 L2 Kinematics & L3 Verification state
  const [lastSolve, setLastSolve] = useState<MechanismSolveResult | null>(null);
  const [lastSweep, setLastSweep] = useState<SweepResult | null>(null);
  const [sweepFraction, setSweepFraction] = useState(0);
  const [sweepPlaying, setSweepPlaying] = useState(false);
  const [staticReport, setStaticReport] = useState<StaticVerificationReport | null>(null);
  const [sweptReport, setSweptReport] = useState<SweptVerificationReport | null>(null);
  const [corridorReport, setCorridorReport] = useState<CorridorReport | null>(null);

  // M3 L4-A Whole-Machine Multibody Dynamics & Timeline Scrubber state
  const [dynamicsResult, setDynamicsResult] = useState<L4ADynamicsResult | null>(null);
  const [dynamicsFrameIdx, setDynamicsFrameIdx] = useState(0);
  const [dynamicsPlaying, setDynamicsPlaying] = useState(false);

  // M4 L4-B Tight-Fit Contact Insertion & LAN Offload state
  const [computeCaps, setComputeCaps] = useState<ComputeCapabilities | null>(null);
  const [l4bInsertion, setL4bInsertion] = useState<L4BInsertionResult | null>(null);
  const [l4bMonteCarlo, setL4bMonteCarlo] = useState<L4BMonteCarloResult | null>(null);

  const driveType = dynamicsResult
    ? dynamicsResult.drive_joint_type ?? doc?.kinematic_joints[dynamicsResult.drive_joint_id]?.joint_type
    : Object.values(doc?.kinematic_joints ?? {}).find(j => j.enabled && j.is_driven)?.joint_type;
  const pairAligned = !selectedPair || selectedPair.fraction == null || selectedPair.fraction === sweepFraction;
  const targetIds = selectedPair ? [selectedPair.instance_a_id, selectedPair.instance_b_id] :
    selection?.visible ? [selection.instance_id] : [];
  const targetIsolated = !!isolated && isolated.length === targetIds.length && targetIds.every(id => isolated.includes(id));
  const toggleIsolation = () => {
    if (targetIsolated || !targetIds.length) setIsolated(isolation?.previous ?? null);
    else setIsolation({ ids: targetIds, previous: isolated });
  };
  const fitSelection = () => {
    if (selectedPair?.is_failure && pairAligned && selectedPair.witness_point_a_mm) {
      viewportRef.current?.focusPoint(selectedPair.witness_point_a_mm);
    } else if (targetIds.length) viewportRef.current?.focusInstances(targetIds);
  };

  const dragInFlightRef = useRef(false);
  const scrubInFlightRef = useRef(false);
  const pendingScrubRef = useRef<{ jointId: string; value: number } | null>(null);
  const dynamicsFrameIdxRef = useRef(0);
  const sweepFractionRef = useRef(0);

  useEffect(() => {
    dynamicsFrameIdxRef.current = dynamicsFrameIdx;
  }, [dynamicsFrameIdx]);

  useEffect(() => {
    sweepFractionRef.current = sweepFraction;
  }, [sweepFraction]);

  useEffect(() => {
    viewportRef.current?.setDragMode(dragMode && activeTab !== "l4a" && !busy && !mate && !sweepPlaying && !dynamicsPlaying && !!health?.ok);
  }, [dragMode, activeTab, busy, mate, health?.ok, sweepPlaying, dynamicsPlaying]);

  useEffect(() => {
    if (isolated) viewportRef.current?.setFocus(isolated);
    return () => { if (isolated) viewportRef.current?.setFocus(null); };
  }, [isolated]);

  useEffect(() => {
    viewportRef.current?.showDynamics(activeTab === "l4a");
    if (activeTab !== "l3") viewportRef.current?.setVerificationOverlays({});
  }, [activeTab]);

  useEffect(() => {
    const frame = activeTab === "l4a" && dynamicsResult?.frames[dynamicsFrameIdx];
    viewportRef.current?.setReactionForceVectors(frame ? frame.bushing.reactions : null);
  }, [activeTab, dynamicsResult, dynamicsFrameIdx]);

  // Show a witness only on the inspected pose. A swept result may be from a substep.
  useEffect(() => {
    const vp = viewportRef.current;
    if (!selectedPair || activeTab !== "l3") return;
    const point = pairAligned && selectedPair.is_failure && selectedPair.witness_point_a_mm;
    vp?.setVerificationOverlays({ collisionPoints: point ? [point] : [] });
    return () => vp?.setVerificationOverlays({});
  }, [selectedPair, activeTab, pairAligned]);

  const [stats, setStats] = useState<ViewportStats>({
    rendererLabel: "Initializing...",
    fps: 0,
    drawCalls: 0,
    triangles: 0,
    instancedGroups: 0,
  });

  const showNotice = useCallback((text: string, isError = false) => {
    setToast({ text, isError });
  }, []);

  useEffect(() => {
    if (!toast) return;
    const id = window.setTimeout(() => setToast(null), 4200);
    return () => window.clearTimeout(id);
  }, [toast]);

  useEffect(() => {
    setReadyMate(null);
    if (!mate) return;
    const vp = viewportRef.current;
    let cancelled = false;
    const fail = (reason: string) => {
      if (!cancelled) { setMate(null); showNotice(reason, true); }
    };
    if (splitSources(project, mate.parent_instance_id, mate.child_instance_id)) {
      fail("项目零件和示例不能跨组配合，请选择同一来源的零件。");
      return;
    }
    client.rpc<{ candidates: Candidate[] }>("preview_snap", { ...mate }).then(({candidates}) => {
      if (cancelled) return;
      const transform = mateTransform(mate, candidates);
      if (!transform) return fail("这两个接口未通过内核配对，请选择其他接口。");
      vp?.previewMate(mate.child_instance_id, transform);
      setReadyMate(mate);
    }).catch(e => fail(String(e)));
    return () => { cancelled = true; vp?.clearMatePreview(); };
  }, [mate, project, showNotice]);

  const invalidatePoseChecks = useCallback(() => {
    setStaticReport(null);
    setCorridorReport(null);
    setSelectedPair(null);
    viewportRef.current?.setVerificationOverlays({});
  }, []);

  const recordSolve = useCallback((solve: MechanismSolveResult) => {
    invalidatePoseChecks();
    setLastSolve(solve);
    setLastSweep(null);
    setSweptReport(null);
    const fraction = driveFraction(Object.values(documentRef.current?.kinematic_joints ?? {}), solve.joint_coordinates);
    if (fraction !== null) setSweepFraction(fraction);
  }, [invalidatePoseChecks]);

  const applySnapshotAndStreams = useCallback(async (next: EngineStateSnapshot, forceMeshes = false, reconnect = false) => {
    const previous = documentRef.current;
    const openingProject = !previous || reconnect ? projectSubset(next.document) : null;
    setPreview(false);
    setMate(null);
    setSelectedPair(null);
    setIsolated(openingProject ? Object.keys(openingProject.instances) : null);
    setActionsOpen(false);
    setSelectedPortUuid(null);
    const vp = viewportRef.current;

    // Clear stale L2/L3/L4 UI reports & 3D overlays whenever the STM document revision changes!
    if (reconnect || previous?.document_id !== next.document.document_id || previous.revision !== next.document.revision) {
      setSweepPlaying(false);
      setDynamicsPlaying(false);
      setLastSolve(null);
      setLastSweep(null);
      setSweepFraction(0);
      setStaticReport(null);
      setSweptReport(null);
      setCorridorReport(null);
      setDynamicsResult(null);
      setL4bInsertion(null);
      setL4bMonteCarlo(null);
      vp?.setVerificationOverlays({});
      vp?.setReactionForceVectors(null);
    }
    documentRef.current = next.document;

    if (!vp) return;

    const meshRev = next.shm.mesh_revision;
    const poseRev = next.shm.pose_revision;
    if (forceMeshes || meshRev !== lastMeshRevRef.current || vp.needsVisibleGeometry(next.document)) {
      const bundle = await client.fetchMeshBundle(next.shm.mesh_tag);
      bundleRef.current = bundle;
      vp.syncScene(next.document, bundle);
      setPickedTarget(null);
      setHoverTarget(null);
      lastMeshRevRef.current = meshRev;
      lastPoseRevRef.current = poseRev;
    } else if (poseRev !== lastPoseRevRef.current) {
      const poses = await client.fetchPoseStream(next.shm.pose_tag);
      vp.applyPoseStream(poses);
      lastPoseRevRef.current = poseRev;
    }

    setSnapshot(next);
    setSelectedInstanceId((prev) => {
      const instances = openingProject?.instances ?? next.document.instances;
      return prev && instances[prev] ? prev : Object.keys(instances)[0] ?? null;
    });
  }, [setIsolated]);

  const refreshPosesOnly = useCallback(async (poseTag?: string, dynamics = false) => {
    const vp = viewportRef.current;
    if (!vp) return;
    const poses = await client.fetchPoseStream(poseTag);
    vp.applyPoseStream(poses, dynamics);
    lastPoseRevRef.current = poses.revision;
  }, []);

  // Mount Three.js 120FPS Viewport & GPU ID-Buffer (+ Live L2 Interactive Drag!)
  useEffect(() => {
    const host = viewportHostRef.current;
    if (!host) return;
    const vp = new CadViewport(host, {
      onProjection: (view) => guidesRef.current?.(view),
      onHover: (target) => setHoverTarget(target),
      onSelect: (target) => {
        if (target.instanceId && inspectFromViewport.current(target.instanceId)) return;
        setPickedTarget(target);
        setActionsOpen(!!target.instanceId);
        setMate(null);
        setSelectedPair(null);
        setSelectedInstanceId(target.instanceId);
        setSelectedPortUuid(target.portUuid ?? null);
      },
      onPreviewSnap: async (child, port) => {
        try { return await getTargets(child, port); }
        catch (error) { showNotice("无法确认吸附目标，已取消移动", true); throw error; }
      },
      onDragMove: (instanceId, targetPos) => {
        if (dragInFlightRef.current) return;
        dragInFlightRef.current = true;
        client
          .dragKinematics(instanceId, targetPos)
          .then(async (res) => {
            recordSolve(res.drag.solve);
            await refreshPosesOnly(res.shm.pose_tag);
          })
          .catch(() => {})
          .finally(() => {
            dragInFlightRef.current = false;
          });
      },
      onFreeSnapDrop: (cand) => {
        setPickedTarget(null);
        setSelectedInstanceId(cand.childInstanceId);
        setMate({
          parent_instance_id: cand.parentInstanceId,
          parent_port_uuid: cand.parentPortUuid,
          child_instance_id: cand.childInstanceId,
          child_port_uuid: cand.childPortUuid,
        });
      },
      onFreeMoveDrop: (instanceId, translation, quaternion) => {
        client
          .moveInstance(instanceId, {
            translation_mm: translation,
            quaternion_xyzw: quaternion,
          })
          .then(async (st) => {
            await applySnapshotAndStreams(st, false);
          })
          .catch((err) => showNotice(err instanceof Error ? err.message : String(err), true));
      },
      onStats: (s) => setStats(s),
    });
    viewportRef.current = vp;
    return () => {
      vp.dispose();
      viewportRef.current = null;
    };
  }, [applySnapshotAndStreams, refreshPosesOnly, showNotice, recordSolve]);

  const seekDynamicsFrame = useCallback(
    async (idx: number, resultOverride?: L4ADynamicsResult | null) => {
      const dyn = resultOverride ?? dynamicsResult;
      if (!dyn || dyn.frames.length === 0) return;
      const clamped = Math.max(0, Math.min(dyn.frames.length - 1, idx));
      const res = await client.applyDynamicsFrame(clamped);
      await refreshPosesOnly(res.shm.pose_tag, true);
      setDynamicsFrameIdx(res.frame.frame_index);
    },
    [dynamicsResult, refreshPosesOnly]
  );

  // Live L4-A Timeline playback loop (strictly serialized recursive timeout — zero overlapping RPCs!)
  useEffect(() => {
    if (!dynamicsPlaying || !dynamicsResult || dynamicsResult.frames.length < 2) return;
    let cancelled = false;
    let timerId = 0;
    let idx = dynamicsFrameIdxRef.current;

    const tick = async () => {
      if (cancelled) return;
      idx = (idx + 1) % dynamicsResult.frames.length;
      try {
        await seekDynamicsFrame(idx, dynamicsResult);
      } catch {
        if (!cancelled) setDynamicsPlaying(false);
        return;
      }
      if (!cancelled) {
        timerId = window.setTimeout(tick, 65);
      }
    };

    timerId = window.setTimeout(tick, 65);
    return () => {
      cancelled = true;
      window.clearTimeout(timerId);
    };
  }, [dynamicsPlaying, dynamicsResult, seekDynamicsFrame]);

  // Smooth 0% -> 100% Sweep playback loop (strictly serialized recursive timeout!)
  useEffect(() => {
    if (!sweepPlaying || !lastSweep || lastSweep.frames.length < 2) return;
    let cancelled = false;
    let timerId = 0;
    let idx = Math.round(sweepFractionRef.current * (lastSweep.frames.length - 1));
    let dir = 1;

    const tick = async () => {
      if (cancelled) return;
      idx += dir;
      if (idx >= lastSweep.frames.length - 1) {
        idx = lastSweep.frames.length - 1;
        dir = -1;
      } else if (idx <= 0) {
        idx = 0;
        dir = 1;
      }
      try {
        const res = await client.applySweepFrame(idx);
        if (cancelled) return;
        setSweepFraction(res.frame.fraction);
        await refreshPosesOnly(res.shm.pose_tag);
      } catch {
        if (!cancelled) setSweepPlaying(false);
        return;
      }
      if (!cancelled) {
        timerId = window.setTimeout(tick, 90);
      }
    };

    timerId = window.setTimeout(tick, 90);
    return () => {
      cancelled = true;
      window.clearTimeout(timerId);
    };
  }, [sweepPlaying, lastSweep, refreshPosesOnly]);

  // Kernel heartbeat & automatic crash-recovery synchronization
  useEffect(() => {
    let cancelled = false;
    let lastPid: number | null = null;

    const poll = async () => {
      if (client.isTauri) {
        const st = await client.getTauriKernelStatus();
        if (!cancelled && st) {
          setSidecarStatus(st);
          if (st.circuit_open && st.last_error) {
            setHealth(null);
            return;
          }
        }
      }
      try {
        const h = await client.health();
        if (cancelled) return;
        setHealth(h);
        if (lastPid === null || lastPid !== h.pid) {
          const restarted = lastPid !== null;
          const st = await client.getState();
          if (cancelled) return;
          await applySnapshotAndStreams(st, true, restarted);
          lastPid = h.pid;
          client.getComputeCapabilities().then((caps) => !cancelled && setComputeCaps(caps)).catch(() => {});
          if (restarted) {
            showNotice(`本地内核已重连，已同步修订 ${st.document.revision}`);
          }
        }
      } catch {
        if (!cancelled) {
          setHealth(null);
        }
      }
    };

    poll();
    // Subscribe to instant Tauri sidecar push events so crash recovery triggers immediately (no 1200ms wait!)
    const unsubscribeEvents = client.subscribeTauriKernelStatus((st) => {
      if (cancelled) return;
      setSidecarStatus(st);
      if (st.running && !st.circuit_open) {
        // Fast probe burst after sidecar restart for sub-second reconnect
        window.setTimeout(() => {
          if (!cancelled) void poll();
        }, 120);
        window.setTimeout(() => {
          if (!cancelled) void poll();
        }, 350);
      } else if (st.circuit_open) {
        setHealth(null);
      }
    });
    const timer = window.setInterval(poll, 1200);
    return () => {
      cancelled = true;
      unsubscribeEvents();
      window.clearInterval(timer);
    };
  }, [applySnapshotAndStreams, showNotice]);

  // Action wrapper
  const runAction = useCallback(
    async (fn: () => Promise<void>, task = "正在处理") => {
      setPending(task);
      try {
        await fn();
      } catch (err) {
        showNotice(err instanceof Error ? err.message : String(err), true);
      } finally {
        setPending(null);
      }
    },
    [showNotice]
  );

  const importStep = async (path: string) => {
    setPending("正在导入 STEP 装配");
    const res = await client.importStep(path.trim());
    await applySnapshotAndStreams(res.snapshot, true);
    viewportRef.current?.setCameraPreset("fit");
    selectInstance(res.instance_id);
    openTool("snap");
    const subset = projectSubset(res.snapshot.document);
    if (subset) setIsolated(Object.keys(subset.instances));
    showNotice(subset ? "已聚焦项目零件。当前总装仍含示例，复核和总装导出包含示例。" : "已导入 STEP 文件");
  };

  const startMate = (request: MateRequest) => {
    setDragMode(false);
    setPickedTarget(null);
    viewportRef.current?.setSelection(request.child_instance_id);
    setSelectedInstanceId(request.child_instance_id);
    if (isolated && (!isolated.includes(request.child_instance_id) || !isolated.includes(request.parent_instance_id))) {
      setIsolated(null);
    }
    setMate(request);
    if (compact) setShowRight(false);
  };
  const flipPreview = () => setMate(m => m && { ...m, flipped: !m.flipped });
  const rotatePreview = () => setMate(m => m && { ...m, step_rotation_deg: ((m.step_rotation_deg ?? 0) + 90) % 360 });
  const applyMate = (request: MateRequest) => runAction(async () => {
    if (splitSources(project, request.parent_instance_id, request.child_instance_id)) {
      throw new Error("请选择同一来源的零件进行配合");
    }
    const res = await client.snapMate(request);
    await applySnapshotAndStreams(res.snapshot);
    setSelectedInstanceId(request.child_instance_id);
    setDragMode(false);
    showNotice("已完成配合。可在「编辑」中投影孔系。");
  });
  const seekSweep = async (idx: number) => {
    const res = await client.applySweepFrame(idx);
    await refreshPosesOnly(res.shm.pose_tag);
    setSweepFraction(res.frame.fraction);
  };

  const inspectPair = (pair: NarrowphasePairResult) => runAction(async () => {
    setSweepPlaying(false);
    setDynamicsPlaying(false);
    setSelectedPair(null);
    setActionsOpen(false);
    setPickedTarget(null);
    if (compact) setShowRight(false);
    setSelectedInstanceId(pair.instance_a_id);
    viewportRef.current?.setSelection(pair.instance_a_id);
    const ids = [pair.instance_a_id, pair.instance_b_id];
    if (isolated) setIsolated(ids);
    if (pair.fraction != null) {
      const idx = exactFrame(lastSweep?.frames ?? [], pair.fraction);
      if (idx != null) await seekSweep(idx);
      else showNotice("报告位置在两帧之间，内核未返回该子步位姿。当前画面保留原位置。");
    }
    setSelectedPair(pair);
    if (!isolated) viewportRef.current?.focusInstances(ids);
  });

  useEffect(() => {
    inspectFromViewport.current = id => {
      if (activeTab !== "l3" || busy || !health?.ok) return false;
      const matches = (sweptReport ?? staticReport)?.pairs.filter(p => p.is_failure &&
        (p.instance_a_id === id || p.instance_b_id === id));
      if (!matches?.length) return false;
      const current = selectedPair ? matches.indexOf(selectedPair) : -1;
      void inspectPair(matches[(current + 1) % matches.length]);
      return true;
    };
  });

  const exportSelection = (path: string) => runAction(async () => {
    if (!selection) return;
    const res = await client.exportStepAp242(path, selection.instance_id);
    setPartPath(null);
    showNotice("已导出选中零件 → " + res.output_path);
  });

  // Global CAD Keyboard Shortcuts (Ctrl+Z Undo, Ctrl+Y Redo, F Flip latest mate, R Rotate 90°)
  useEffect(() => {
    const onKeyDown = (ev: KeyboardEvent) => {
      const tag = (ev.target as HTMLElement | null)?.tagName;
      if (tag === "INPUT" || tag === "SELECT" || tag === "TEXTAREA") return;

      if (document.querySelector("dialog[open]")) return;
      if (ev.key === "Escape") {
        if (mate) { setMate(null); return; }
        if (isolated) { setIsolated(isolation?.previous ?? null); return; }
        if (selectedPair) { setSelectedPair(null); return; }
        setFocus(false);
        setDragMode(false);
        setActionsOpen(false);
        if (compact) {
          setShowLeft(false);
          setShowRight(false);
        }
      }
      if (ev.key === "Home") viewportRef.current?.setCameraPreset("fit");
      if (busy || !health?.ok || !snapshot || ev.repeat) return;
      if (!ev.ctrlKey && !ev.metaKey && !ev.altKey) {
        const key = ev.key.toLowerCase();
        if (mate) {
          if (key === "f") flipPreview();
          if (key === "r") rotatePreview();
          if (key === "enter" && readyMate === mate) { ev.preventDefault(); applyMate(mate); }
          return;
        }
        if (key === "d") fitSelection();
        if (key === "i") toggleIsolation();
      }
      if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === "z") {
        ev.preventDefault();
        if (!snapshot.history.can_undo) return;
        runAction(async () => {
          const st = await client.undo();
          await applySnapshotAndStreams(st);
          showNotice(`已撤销，当前修订 ${st.document.revision}`);
        });
      } else if ((ev.ctrlKey || ev.metaKey) && ev.key.toLowerCase() === "y") {
        ev.preventDefault();
        if (!snapshot.history.can_redo) return;
        runAction(async () => {
          const st = await client.redo();
          await applySnapshotAndStreams(st);
          showNotice(`已重做，当前修订 ${st.document.revision}`);
        });
      } else if (!ev.ctrlKey && !ev.metaKey && !ev.altKey && (ev.key.toLowerCase() === "f" || ev.key.toLowerCase() === "r") && snapshot) {
        const mates = Object.values(snapshot.document.mates);
        const targetMate =
          (selectedInstanceId
            ? mates.find(
                (m) =>
                  m.child_instance_id === selectedInstanceId ||
                  m.parent_instance_id === selectedInstanceId
              )
            : undefined) ?? mates[mates.length - 1];
        if (targetMate) {
          const isFlip = ev.key.toLowerCase() === "f";
          runAction(async () => {
            const st = await client.adjustMate(
              targetMate.mate_id,
              isFlip ? { flip_toggle: true } : { delta_rotation_deg: 90 }
            );
            await applySnapshotAndStreams(st);
            showNotice(
              isFlip
                ? `已翻转配合 ${targetMate.child_instance_id}`
                : `已旋转配合 ${targetMate.child_instance_id} +90°`
            );
          });
        }
      }
    };
    window.addEventListener("keydown", onKeyDown);
    return () => window.removeEventListener("keydown", onKeyDown);
  });

  return (
    <div className="workbench-root" data-mode={mode}>
      <TopToolbar
        doc={snapshot?.document ?? null}
        activeTab={activeTab}
        onChangeTab={openTool}
        showLeft={showLeft && !focus}
        showRight={showRight && !focus}
        onToggleLeft={() => {
          setShowLeft(focus || !showLeft);
          if (compact) setShowRight(false);
          setFocus(false);
        }}
        onToggleRight={() => {
          setShowRight(focus || !showRight);
          if (compact) setShowLeft(false);
          setFocus(false);
        }}
        health={health}
        sidecarStatus={sidecarStatus}
        history={snapshot?.history ?? null}
        busy={busy}
        selectedName={selection && doc ? instanceName(doc, selection) : undefined}
        projectCount={Object.keys(project?.instances ?? {}).length}
        isolated={!!isolated}
        onExportSelection={async () => {
          if (!client.isTauri) return setPartPath("");
          const path = await client.pickSaveFile("导出选中零件", "part_rev" + doc?.revision + ".step", "step",
            [{ name: "STEP AP242", extensions: ["step", "stp"] }]);
          if (path) await exportSelection(path);
        }}
        onLoadDemo={() =>
          runAction(async () => {
            setSweepPlaying(false);
            setDynamicsPlaying(false);
            setDynamicsResult(null);
            setLastSolve(null);
            setLastSweep(null);
            setStaticReport(null);
            setSweptReport(null);
            setCorridorReport(null);
            viewportRef.current?.setVerificationOverlays({});
            viewportRef.current?.setReactionForceVectors(null);
            const st = await client.loadDemo();
            await applySnapshotAndStreams(st, true);
            viewportRef.current?.setCameraPreset("fit");
            openTool("snap");
            setDragMode(false);
            showNotice("已加载执行器驱动总成示例");
          })
        }
        onLoadM2GantryDemo={() =>
          runAction(async () => {
            setSweepPlaying(false);
            setDynamicsPlaying(false);
            setDynamicsResult(null);
            setStaticReport(null);
            setSweptReport(null);
            setCorridorReport(null);
            viewportRef.current?.setVerificationOverlays({});
            viewportRef.current?.setReactionForceVectors(null);
            const st = await client.loadM2GantryDemo(false);
            await applySnapshotAndStreams(st, true);
            viewportRef.current?.setCameraPreset("fit");
            const solved = await client.solveKinematics({ "jnt-rail-L1": 0 });
            setLastSolve(solved.solve);
            setSweepFraction(0);
            await refreshPosesOnly(solved.shm.pose_tag);
            openTool("l2");
            showNotice(
              `已加载双导轨示例，消除 ${solved.solve.reduction.virtual_redundant_count} 个虚约束，剩余 ${solved.solve.reduction.actual_dof} 个自由度`
            );
          })
        }
        onImportStep={() => {
          if (!client.isTauri) return setImportPath("");
          runAction(async () => {
            const path = await client.pickOpenFile("导入 STEP 装配", [
              { name: "STEP 文件", extensions: ["step", "stp"] },
            ]);
            if (path) await importStep(path);
          });
        }}
        onHotReload={() =>
          runAction(async () => {
            const res = await client.hotReload(undefined, false);
            if (!res.reloaded.length) return showNotice("外部 STEP 文件没有变化");
            await applySnapshotAndStreams(res.snapshot, true);
            const warnings = res.reloaded.filter(item => item.status !== "reloaded").length;
            showNotice(`检查了 ${res.reloaded.length} 个零件定义，${warnings} 项需确认`, warnings > 0);
          })
        }
        onUndo={() =>
          runAction(async () => {
            const st = await client.undo();
            await applySnapshotAndStreams(st);
            showNotice(`已撤销，当前修订 ${st.document.revision}`);
          })
        }
        onRedo={() =>
          runAction(async () => {
            const st = await client.redo();
            await applySnapshotAndStreams(st);
            showNotice(`已重做，当前修订 ${st.document.revision}`);
          })
        }
        onExportStep={() =>
          runAction(async () => {
            let outPath: string | undefined;
            if (client.isTauri) {
              const picked = await client.pickSaveFile(
                "导出 STEP AP242 装配",
                `assembly_rev${snapshot?.document.revision ?? 0}.step`,
                "step",
                [{ name: "STEP AP242", extensions: ["step", "stp"] }]
              );
              if (!picked) return;
              outPath = picked;
            }
            const res = await client.exportStepAp242(outPath);
            showNotice(
              `已导出 STEP AP242（${res.exported_count} 个实体，${(res.file_size_bytes / 1024).toFixed(1)} KB）→ ${res.output_path}`
            );
          })
        }
        onExportUsd={() =>
          runAction(async () => {
            let outPath: string | undefined;
            if (client.isTauri) {
              const picked = await client.pickSaveFile(
                "导出 OpenUSD 场景",
                `assembly_rev${snapshot?.document.revision ?? 0}.usda`,
                "usda",
                [{ name: "OpenUSD", extensions: ["usda", "usdc", "usd"] }]
              );
              if (!picked) return;
              outPath = picked;
            }
            const res = await client.exportOpenUsd(outPath);
            showNotice(
              `已导出 OpenUSD（${res.exported_instances} 个实例，${res.total_triangles} 个三角面） → ${res.output_path}`
            );
          })
        }
        onExportGltf={() =>
          runAction(async () => {
            let outPath: string | undefined;
            if (client.isTauri) {
              const picked = await client.pickSaveFile(
                "导出二进制 glTF 2.0",
                `assembly_rev${snapshot?.document.revision ?? 0}.glb`,
                "glb",
                [{ name: "Binary glTF 2.0", extensions: ["glb"] }]
              );
              if (!picked) return;
              outPath = picked;
            }
            const res = await client.exportGltf(outPath);
            showNotice(
              `已导出 glTF（${res.exported_instances} 个节点，${res.exported_prototypes} 个网格，${(res.file_size_bytes / 1024).toFixed(1)} KB）→ ${res.output_path}`
            );
          })
        }
        onExportReport={() =>
          runAction(async () => {
            let outPath: string | undefined;
            if (client.isTauri) {
              const picked = await client.pickSaveFile(
                "导出工程验真账单",
                `verification_bill_rev${snapshot?.document.revision ?? 0}.json`,
                "json",
                [{ name: "验真账单 JSON", extensions: ["json"] }]
              );
              if (!picked) return;
              outPath = picked;
            }
            const res = await client.exportVerificationReport(outPath);
            if (res.bill) setExported({ bill: res.bill, path: res.output_path });
            else showNotice("已导出验真账单 → " + res.output_path);
          })
        }
        onSimulateCrash={() =>
          runAction(async () => {
            await client.simulateCrash();
            showNotice("已触发崩溃测试，等待内核恢复");
          })
        }
        onRestartKernel={() =>
          runAction(async () => {
            const st = await client.restartTauriKernel();
            if (st) setSidecarStatus(st);
            showNotice("正在重启本地内核");
          })
        }
      />

      {preview && project && bundleRef.current &&
        <ProjectPreview doc={project} bundle={bundleRef.current} onClose={() => setPreview(false)}/>}
      {exported && <BillDialog {...exported} mixed={!!project} onClose={() => setExported(null)} onOpen={openTool}/>}
      {partPath !== null && <Modal title="导出选中零件" onClose={() => setPartPath(null)}>
        <form onSubmit={e => { e.preventDefault(); void exportSelection(partPath.trim()); }}>
          <label className="field">STEP 另存路径<input autoFocus value={partPath} placeholder="输入新的 .step 文件完整路径"
            onChange={e => setPartPath(e.target.value.replace(/^"|"$/g, ""))}/></label>
          <p className="muted">仅导出选中零件的局部几何。请使用新路径，避免覆盖原文件。</p>
          <div className="modal-actions"><button className="btn" type="button" onClick={() => setPartPath(null)}>取消</button>
            <button disabled={busy || !/\.ste?p$/i.test(partPath.trim())} className="btn btn-primary">导出零件</button>
          </div>
        </form>
      </Modal>}
      {importPath !== null && <Modal title="导入 STEP" onClose={() => setImportPath(null)}>
        <form onSubmit={event => {
          event.preventDefault();
          setImportPath(null);
          runAction(() => importStep(importPath));
        }}>
          <label className="field">本地 STEP 文件路径
            <input autoFocus value={importPath} placeholder="粘贴 .step 或 .stp 文件的完整路径"
              onChange={e => setImportPath(e.target.value.replace(/^"|"$/g, ""))}/>
          </label>
          <p className="muted">文件将添加到当前装配中，保留现有零件。</p>
          <div className="modal-actions">
            <button type="button" className="btn" onClick={() => setImportPath(null)}>取消</button>
            <button className="btn btn-primary" disabled={!/\.ste?p$/i.test(importPath.trim()) || !health?.ok || busy}>导入</button>
          </div>
        </form>
      </Modal>}

      <main className="workbench-body" data-left={showLeft && !focus} data-right={showRight && !focus}>
        <AssemblyTree
          doc={snapshot?.document ?? null}
          selectedInstanceId={selectedInstanceId}
          selectedPortUuid={selectedPortUuid}
          busy={busy || !health?.ok}
          onClose={() => setShowLeft(false)}
          onSelectInstance={selectInstance}
          onFocusInstances={ids => {
            setIsolated(null);
            if (compact) setShowLeft(false);
            requestAnimationFrame(() => viewportRef.current?.focusInstances(ids));
          }}
          onSelectPort={(instId, portUuid) => {
            selectInstance(instId);
            setSelectedPortUuid(portUuid);
            openTool(activeTab === "l4b" ? "l4b" : "ports");
          }}
          onVisibility={inst => runAction(async () => {
            const st = await client.toggleInstanceVisibility(inst.instance_id, !inst.visible);
            await applySnapshotAndStreams(st, true);
          })}
          onFlipMate={(mateId) =>
            runAction(async () => {
              const st = await client.adjustMate(mateId, { flip_toggle: true });
              await applySnapshotAndStreams(st);
            })
          }
          onRotateMate={(mateId) =>
            runAction(async () => {
              const st = await client.adjustMate(mateId, { delta_rotation_deg: 90 });
              await applySnapshotAndStreams(st);
            })
          }
        />

        <div className="scene-lane">
        <section className="viewport-stage">
          <div ref={viewportHostRef} className="viewport-canvas-host" />
          <ViewportHud
            ref={guidesRef}
            dragMode={dragMode && activeTab !== "l4a" && !sweepPlaying}
            canDrag={mode !== "review" && activeTab !== "l4a" && !sweepPlaying && !busy && !mate && !!health?.ok}
            onDragMode={setDragMode}
            isolated={!!isolated}
            onRestore={() => setIsolated(null)}
            mode={mode}
            witness={selectedPair?.is_failure && pairAligned ? selectedPair : null}
            activeActions={!!mate || !!selectedPair || (actionsOpen && mode === "assembly" && !!selection?.visible)}
            onPreview={project && !busy ? () => {
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              setPreview(true);
            } : undefined}
            selected={selectedInstanceId}
            onSelect={selectInstance}
            focus={focus}
            onFocus={() => setFocus(!focus)}
            onZoom={scale => viewportRef.current?.zoom(scale)}
            grid={grid}
            onToggleGrid={() => {
              viewportRef.current?.setDisplayOptions({ grid: !grid });
              setGrid(!grid);
            }}
            doc={snapshot?.document ?? null}
            hoverTarget={hoverTarget}
            showPorts={showPorts}
            showEdges={showEdges}
            wireframe={wireframe}
            onTogglePorts={() => {
              const next = !showPorts;
              setShowPorts(next);
              viewportRef.current?.setDisplayOptions({ showPorts: next });
            }}
            onToggleEdges={() => {
              const next = !showEdges;
              setShowEdges(next);
              viewportRef.current?.setDisplayOptions({ showEdges: next });
            }}
            onToggleWireframe={() => {
              const next = !wireframe;
              setWireframe(next);
              viewportRef.current?.setDisplayOptions({ wireframe: next });
            }}
            onCameraPreset={(preset) => viewportRef.current?.setCameraPreset(preset)}
          />
          {doc && (mate || selectedPair || (actionsOpen && mode === "assembly")) && <ViewportActions
            doc={doc} selected={selectedInstanceId} activeTab={activeTab} mate={mate} ready={mate === readyMate}
            pair={selectedPair} aligned={pairAligned} busy={busy || !health?.ok} isolated={targetIsolated}
            onFlip={flipPreview} onRotate={rotatePreview} onChangeTab={openTool}
            onConfirm={() => mate && applyMate(mate)}
            onFit={fitSelection} onIsolate={toggleIsolation} onCancel={() => {
              setMate(null);
              setActionsOpen(false);
              if (selectedPair) setIsolated(null);
              setSelectedPair(null);
            }}/>}
          {pending ? <ProgressNotice key={pending} task={pending}/> : toast && (
            <div role="status" className={`toast-banner ${toast.isError ? "error" : ""}`}>
              {toast.isError ? <AlertCircle size={17}/> : <Info size={17}/>}
              <span>{toast.text}</span>
              <Tool icon={X} label="关闭通知" onClick={() => setToast(null)}/>
            </div>
          )}
        </section>
        {doc && lastSweep && (activeTab === "l2" || (activeTab === "l3" && sweptReport)) &&
          <SweepTimeline doc={doc} sweep={lastSweep} fraction={sweepFraction} playing={sweepPlaying}
            pairs={sweptReport?.pairs ?? []} selected={selectedPair} busy={busy || !health?.ok}
            onInspect={inspectPair}
            onPlay={() => {
              if (!sweepPlaying) {
                setStaticReport(null);
                setCorridorReport(null);
                setDragMode(false);
                if (!selectedPair) viewportRef.current?.setVerificationOverlays({});
              }
              setSweepPlaying(!sweepPlaying);
            }}
            onSeek={idx => runAction(async () => {
              setSweepPlaying(false);
              setStaticReport(null);
              setCorridorReport(null);
              if (!selectedPair) viewportRef.current?.setVerificationOverlays({});
              await seekSweep(idx);
            })}/>}
        </div>

        <InspectorPanel
          snapshot={snapshot}
          onChangeTab={openTool}
          onFocusInstances={ids => {
            setIsolated(null);
            if (compact) setShowRight(false);
            requestAnimationFrame(() => viewportRef.current?.focusInstances(ids));
          }}
          onPreviewMate={startMate}
          onTargets={getTargets}
          onAddJoint={async joint => {
            let added = false;
            await runAction(async () => {
              const result = await client.rpc<{ snapshot: EngineStateSnapshot }>("add_kinematic_joint",
                { joint: { ...joint, joint_id: "jnt-" + crypto.randomUUID() } });
              await applySnapshotAndStreams(result.snapshot);
              added = true;
              showNotice("已建立" + joint.label + "，可求解自由度");
            });
            return added;
          }}
          driveType={driveType}
          selectedPair={selectedPair}
          sweepConverged={activeTab === "l2" || sweptReport ? lastSweep?.all_converged ?? null : null}
          activeTab={activeTab}
          onClose={() => setShowRight(false)}
          selectedInstanceId={selectedInstanceId}
          selectedPortUuid={selectedPortUuid}
          pickedTarget={pickedTarget}
          busy={busy || !health?.ok || !!mate}
          lastSolve={lastSolve}
          sweepPlaying={sweepPlaying}
          sweepFraction={sweepFraction}
          staticReport={staticReport}
          sweptReport={sweptReport}
          corridorReport={corridorReport}
          dynamicsResult={dynamicsResult}
          dynamicsFrameIdx={dynamicsFrameIdx}
          computeCaps={computeCaps}
          l4bInsertion={l4bInsertion}
          l4bMonteCarlo={l4bMonteCarlo}
          onSnapMate={applyMate}
          onProjectHolesAndFasteners={(params) =>
            runAction(async () => {
              const res = await client.projectHolesAndFasteners(params);
              await applySnapshotAndStreams(res.snapshot);
              showNotice(
                `已投影孔组，添加 ${res.fastener_instance_ids.length} 个紧固件`
              );
            })
          }
          onAddModifier={(defId, mod, instId) =>
            runAction(async () => {
              const res = await client.addModifier(defId, mod, instId);
              await applySnapshotAndStreams(res.snapshot);
              showNotice(`已应用修饰操作 ${String(mod.op_type)}`);
            })
          }
          onCreateStockBridge={(params) =>
            runAction(async () => {
              const res = await client.createStockBridge(params);
              await applySnapshotAndStreams(res.snapshot);
              selectInstance(res.instance_id);
              showNotice(`已创建过渡件 ${res.instance_id}`);
            })
          }
          onToggleModifier={(defId, opId, enabled) =>
            runAction(async () => {
              const st = await client.toggleModifier(defId, opId, enabled);
              await applySnapshotAndStreams(st);
            })
          }
          onRemoveModifier={(defId, opId) =>
            runAction(async () => {
              const st = await client.removeModifier(defId, opId);
              await applySnapshotAndStreams(st);
            })
          }
          onCreatePortFromFace={(defId, faceId, itype, edgeId) =>
            runAction(async () => {
              const res = await client.promoteTopologyToPort({
                definition_id: defId,
                face_id: edgeId != null ? null : faceId,
                edge_id: edgeId ?? null,
                interface_type: itype || null,
              });
              await applySnapshotAndStreams(res.snapshot, true);
              setSelectedPortUuid(res.port_uuid);
              showNotice(
                edgeId != null
                  ? `已从边 #${edgeId} 创建装配接口`
                  : `已从面 #${faceId} 创建装配接口`
              );
            })
          }
          onUpdateStiffness={(defId, portUuid, kDiag) =>
            runAction(async () => {
              const st = await client.updatePortStiffness(defId, portUuid, kDiag);
              await applySnapshotAndStreams(st);
              showNotice(`已更新接口刚度矩阵`);
            })
          }
          onSolveKinematics={(driveTargets) =>
            runAction(async () => {
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              const res = await client.solveKinematics(driveTargets);
              recordSolve(res.solve);
              await refreshPosesOnly(res.shm.pose_tag);
              showNotice(
                `运动求解${res.solve.converged ? "已收敛" : "未收敛"}，${res.solve.reduction.actual_dof} 个自由度，消除 ${res.solve.reduction.virtual_redundant_count} 个虚约束`, !res.solve.converged
              );
            })
          }
          onSweepKinematics={(driveJointId) =>
            runAction(async () => {
              setDynamicsPlaying(false);
              setSweepPlaying(false);
              if (sweptReport) {
                setSweptReport(null);
                viewportRef.current?.setVerificationOverlays({});
              }
              const res = await client.sweepKinematics(driveJointId, 25);
              setLastSweep(res.sweep);
              setLastSolve(null);
              invalidatePoseChecks();
              await seekSweep(0);
              showNotice(`已计算 ${res.sweep.steps} 帧，可播放全行程`);
            }, "正在计算全行程运动")
          }
          onScrubDrive={(jointId, value, fraction) => {
            setSweepPlaying(false);
            setDynamicsPlaying(false);
            invalidatePoseChecks();
            setSweptReport(null);
            setSweepFraction(fraction);
            pendingScrubRef.current = { jointId, value };
            if (scrubInFlightRef.current) return;
            const drain = async () => {
              scrubInFlightRef.current = true;
              try {
                while (pendingScrubRef.current) {
                  const next = pendingScrubRef.current;
                  pendingScrubRef.current = null;
                  const res = await client.solveKinematics({ [next.jointId]: next.value });
                  setLastSolve(res.solve);
                  await refreshPosesOnly(res.shm.pose_tag);
                }
              } catch {
                pendingScrubRef.current = null;
                showNotice("驱动位置更新失败，请重新求解。", true);
              } finally {
                scrubInFlightRef.current = false;
              }
            };
            void drain();
          }}
          onToggleSweepPlay={() => {
            setDynamicsPlaying(false);
            if (sweepPlaying) {
              setSweepPlaying(false);
              return;
            }
            invalidatePoseChecks();
            setLastSolve(null);
            if (!lastSweep) {
              runAction(async () => {
                const res = await client.sweepKinematics(undefined, 25);
                setLastSweep(res.sweep);
                setSweepPlaying(true);
              });
            } else {
              setSweepPlaying(true);
            }
          }}
          onToggleObstacle={() =>
            runAction(async () => {
              const cur = snapshot?.document.instances["inst-obstacle"]?.visible ?? false;
              const st = await client.toggleInstanceVisibility("inst-obstacle", !cur);
              await applySnapshotAndStreams(st, true);
              showNotice(!cur ? "已显示示例障碍支架，可检查全行程干涉" : "已隐藏示例障碍支架");
            })
          }
          onVerifyL3Static={() =>
            runAction(async () => {
              setSweepPlaying(false);
              setSelectedPair(null);
              setIsolated(null);
              setSweptReport(null);
              const res = await client.verifyL3Static();
              setStaticReport(res.static_report);
              setSelectedPair(res.static_report.pairs.find(p => p.is_failure) ?? null);
              const pts = res.static_report.pairs
                .filter((p) => p.is_failure && p.witness_point_a_mm)
                .map((p) => p.witness_point_a_mm!);
              viewportRef.current?.setVerificationOverlays({ collisionPoints: pts });
              showNotice(
                res.static_report.passed
                  ? `静态检查通过，${res.static_report.whitelisted_count} 对豁免`
                  : `静态检查未通过，发现 ${res.static_report.interference_count} 处干涉`, !res.static_report.passed
              );
            }, "正在检查静态干涉")
          }
          onVerifyL3Swept={() =>
            runAction(async () => {
              setStaticReport(null);
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              invalidatePoseChecks();
              setSweptReport(null);
              setIsolated(null);
              const { sweep, swept_report: report } = await client.verifyL3Swept(undefined, 17);
              setLastSolve(null);
              setLastSweep(sweep);
              setSweptReport(report);
              const first = report.pairs.find(p => p.is_failure && exactFrame(sweep.frames, p.fraction) !== null);
              const idx = first ? exactFrame(sweep.frames, first.fraction) : null;
              await seekSweep(idx ?? 0);
              if (first) setSelectedPair(first);
              const verdict = reviewVerdict(report, sweep.all_converged);
              showNotice(verdict === "clear" ? `全行程采样未检出干涉，${report.whitelisted_count} 对豁免`
                : verdict === "failed" ? `发现 ${report.interference_count} 对干涉，可选中零件对查看`
                : "部分位置未确认收敛，本次扫掠无法判定通过", verdict !== "clear");
            }, "正在检查全行程干涉")
          }
          onVerifyL3Corridor={(instanceId, axis, distMm) =>
            runAction(async () => {
              setSweepPlaying(false);
              setSelectedPair(null);
              const res = await client.verifyL3Corridor(instanceId, axis, distMm);
              setCorridorReport(res.corridor_report);
              // The shared stream can still contain temporary L4 deflections.
              const state = await client.getState();
              const origin = state.document.instances[instanceId]?.transform.translation_mm;
              const hitPts = res.corridor_report.obstructions
                .filter((o) => o.witness_point_mm)
                .map((o) => o.witness_point_mm!);
              viewportRef.current?.setVerificationOverlays({
                collisionPoints: hitPts,
                corridor: origin ? {
                  origin,
                  axis,
                  distance: distMm,
                  insertable: res.corridor_report.insertable,
                } : null,
              });
              showNotice(
                res.corridor_report.insertable
                  ? `插装走廊畅通，检查距离 ${distMm} mm`
                  : `插装走廊受阻，发现 ${res.corridor_report.obstructions.length} 处阻挡`, !res.corridor_report.insertable
              );
            }, "正在检查插装走廊")
          }
          onInspectPair={inspectPair}
          onRunL4ADynamics={(cfg) =>
            runAction(async () => {
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              invalidatePoseChecks();
              setL4bInsertion(null);
              setL4bMonteCarlo(null);
              const res = await client.runL4ASimulation(cfg);
              setDynamicsResult(res.dynamics);
              setDynamicsFrameIdx(0);
              if (res.dynamics.frames.length) await refreshPosesOnly(res.shm.pose_tag, true);
              const env = res.dynamics.motor_envelope;
              showNotice(
                `电机校核${{pass:"通过",warning:"警告",fail:"未通过"}[env.status]} · 有效扭矩 ${env.rms_torque_nm.toFixed(3)} N·m · 末端偏移 ${res.dynamics.max_tip_deflection_um.toFixed(2)} µm`, env.status !== "pass"
              );
            }, "正在计算整机动力学")
          }
          onRunL4BInsertion={(params) =>
            runAction(async () => {
              const res = await client.runL4BInsertion(params);
              setL4bInsertion(res.insertion);
              showNotice(
                `插装${res.insertion.passed ? "通过" : "未通过"} · 峰值 ${res.insertion.peak_insertion_force_n.toFixed(1)} N · ${res.insertion.elapsed_ms.toFixed(1)} ms`, !res.insertion.passed
              );
            }, "正在计算插装力")
          }
          onRunL4BMonteCarlo={(params) =>
            runAction(async () => {
              const res = await client.runL4BMonteCarlo(params);
              setL4bMonteCarlo(res.monte_carlo);
              showNotice(
                `蒙特卡洛分析 · ${res.monte_carlo.num_trials} 次抽样 · 良率 ${res.monte_carlo.yield_pct.toFixed(1)}% (${res.monte_carlo.elapsed_ms.toFixed(1)} ms)`
              );
            }, "正在进行蒙特卡洛抽样")
          }
          onConfigureRemoteOffload={(url, enabled, authToken) =>
            runAction(async () => {
              const caps = await client.configureRemoteOffload(url, enabled, authToken);
              setComputeCaps(caps);
              showNotice(
                caps.remote_offload_enabled
                  ? `已启用远程计算 → ${caps.remote_compute_url}`
                  : "已切回本地计算"
              );
            })
          }
        />
      </main>

      {dynamicsResult && activeTab === "l4a" && (
        <TimelineScrubber
          driveType={driveType}
          dynamics={dynamicsResult}
          frameIndex={dynamicsFrameIdx}
          playing={dynamicsPlaying}
          onSeek={(idx) => {
            setDynamicsPlaying(false);
            setSweepPlaying(false);
            seekDynamicsFrame(idx).catch(() => {});
          }}
          onTogglePlay={() => {
            setSweepPlaying(false);
            setDynamicsPlaying((p) => !p);
          }}
        />
      )}

      <footer className="status-bar">
        <span><Boxes size={15}/>{project && snapshot
          ? "项目 " + Object.keys(project.instances).length + " 件 · 示例 " + (Object.keys(snapshot.document.instances).length - Object.keys(project.instances).length) + " 件"
          : snapshot ? Object.keys(snapshot.document.instances).length + " 个零件" : "等待连接"}</span>
        {snapshot && <span>修订 {snapshot.document.revision}</span>}
        <span className="mouse-help"><Mouse size={15}/>{dragMode && activeTab !== "l4a" && !sweepPlaying ? "左键拖动零件" : "左键旋转"}　右键平移　滚轮缩放</span>
        <span className="grow" />
        <span>单位 mm</span>
        <span title={stats.rendererLabel + " · " + stats.instancedGroups + " 组实例 · " + stats.triangles + " 三角面 · " + stats.drawCalls + " 次绘制"}>
          WebGL2
        </span>
        <span className="fps" title={snapshot && "网格 " + snapshot.shm.mesh_payload_bytes + " B · 位姿 " + snapshot.shm.pose_payload_bytes + " B" || undefined}>
          <Activity size={14} />{stats.fps} FPS
        </span>
      </footer>
    </div>
  );
};
