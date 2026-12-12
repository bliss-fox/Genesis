import React, { useCallback, useEffect, useRef, useState } from "react";
import { ProjectPreview } from "./components/ProjectPreview";
import { projectSubset } from "./components/parts";
import type { DecodedMeshBundle } from "./ipc/binaryProtocol";
import { AssemblyTree } from "./components/AssemblyTree";
import { Activity, AlertCircle, Boxes, Info, Mouse, X } from "lucide-react";
import type { InspectorTab } from "./components/workspaces";
import { Modal, Tool } from "./components/Controls";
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
  PickedTarget,
  StaticVerificationReport,
  SweepResult,
  SweptVerificationReport,
} from "./types/engine";
import { CadViewport, type Projection, type ViewportStats } from "./viewport/CadViewport";

const client = new EngineClient();

export const App: React.FC = () => {
  const viewportHostRef = useRef<HTMLDivElement | null>(null);
  const viewportRef = useRef<CadViewport | null>(null);
  const guidesRef = useRef<((view: Projection) => void) | null>(null);
  const lastMeshRevRef = useRef<number>(-1);
  const lastPoseRevRef = useRef<number>(-1);
  const lastDocRevRef = useRef<number>(-1);

  const [health, setHealth] = useState<KernelHealth | null>(null);
  const [sidecarStatus, setSidecarStatus] = useState<TauriKernelStatus | null>(null);
  const [snapshot, setSnapshot] = useState<EngineStateSnapshot | null>(null);
  const [preview, setPreview] = useState(false);
  const project = React.useMemo(() => snapshot && projectSubset(snapshot.document), [snapshot]);
  const bundleRef = useRef<DecodedMeshBundle | null>(null);
  const [busy, setBusy] = useState(false);
  const [toast, setToast] = useState<{ text: string; isError?: boolean } | null>(null);

  const [activeTab, setActiveTab] = useState<InspectorTab>("snap");
  const [selectedInstanceId, setSelectedInstanceId] = useState<string | null>(null);
  const [selectedPortUuid, setSelectedPortUuid] = useState<string | null>(null);
  const [hoverTarget, setHoverTarget] = useState<PickedTarget | null>(null);
  const [pickedTarget, setPickedTarget] = useState<PickedTarget | null>(null);

  const [compact, setCompact] = useState(() => window.innerWidth <= 900);
  const [showLeft, setShowLeft] = useState(!compact);
  const [showRight, setShowRight] = useState(!compact);
  useEffect(() => {
    const media = window.matchMedia("(max-width: 900px)");
    const resize = () => {
      setCompact(media.matches);
      setShowLeft(!media.matches);
      setShowRight(!media.matches);
    };
    media.addEventListener("change", resize);
    return () => media.removeEventListener("change", resize);
  }, []);
  const [focus, setFocus] = useState(false);
  const [importPath, setImportPath] = useState<string | null>(null);
  const [grid, setGrid] = useState(true);
  const [showPorts, setShowPorts] = useState(false);
  const openTool = useCallback((tab: InspectorTab) => {
    setActiveTab(tab);
    setShowRight(true);
    if (compact) setShowLeft(false);
    setFocus(false);
  }, [compact]);
  const selectInstance = (id: string) => {
    viewportRef.current?.clearSelection();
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
    viewportRef.current?.setDragMode(dragMode && !busy && !!health?.ok);
  }, [dragMode, busy, health?.ok]);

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

  const applySnapshotAndStreams = useCallback(async (next: EngineStateSnapshot, forceMeshes = false) => {
    setPreview(false);
    const vp = viewportRef.current;

    // Clear stale L2/L3/L4 UI reports & 3D overlays whenever the STM document revision changes!
    const nextDocRev = next.document.revision;
    if (lastDocRevRef.current !== -1 && nextDocRev !== lastDocRevRef.current) {
      setSweepPlaying(false);
      setDynamicsPlaying(false);
      setLastSolve(null);
      setLastSweep(null);
      setStaticReport(null);
      setSweptReport(null);
      setCorridorReport(null);
      setDynamicsResult(null);
      setL4bInsertion(null);
      setL4bMonteCarlo(null);
      vp?.setVerificationOverlays({});
      vp?.setReactionForceVectors(null);
    }
    lastDocRevRef.current = nextDocRev;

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
      if (prev && next.document.instances[prev]) return prev;
      return Object.keys(next.document.instances)[0] ?? null;
    });
  }, []);

  const refreshPosesOnly = useCallback(async (poseTag?: string) => {
    const vp = viewportRef.current;
    if (!vp) return;
    const poses = await client.fetchPoseStream(poseTag);
    vp.applyPoseStream(poses);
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
        setPickedTarget(target);
        if (target.instanceId) {
          setSelectedInstanceId(target.instanceId);
          setSelectedPortUuid(null);
          if (target.kind === "port" && target.portUuid) {
            setSelectedPortUuid(target.portUuid);
            setActiveTab("ports");
          } else if (target.kind === "face" || target.kind === "edge") {
            setActiveTab("edit");
          }
        }
      },
      onDragMove: (instanceId, targetPos) => {
        if (dragInFlightRef.current) return;
        dragInFlightRef.current = true;
        client
          .dragKinematics(instanceId, targetPos)
          .then(async (res) => {
            setLastSolve(res.drag.solve);
            await refreshPosesOnly(res.shm.pose_tag);
          })
          .catch(() => {})
          .finally(() => {
            dragInFlightRef.current = false;
          });
      },
      onFreeSnapDrop: (cand) => {
        client
          .snapMate({
            parent_instance_id: cand.parentInstanceId,
            parent_port_uuid: cand.parentPortUuid,
            child_instance_id: cand.childInstanceId,
            child_port_uuid: cand.childPortUuid,
          })
          .then(async (res) => {
            await applySnapshotAndStreams(res.snapshot, false);
            showNotice(
              `已磁吸配合，捕获距离 ${cand.distanceMm.toFixed(1)} mm`
            );
          })
          .catch((err) => showNotice(err instanceof Error ? err.message : String(err), true));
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
  }, [applySnapshotAndStreams, refreshPosesOnly, showNotice]);

  const seekDynamicsFrame = useCallback(
    async (idx: number, resultOverride?: L4ADynamicsResult | null) => {
      const dyn = resultOverride ?? dynamicsResult;
      if (!dyn || dyn.frames.length === 0) return;
      const clamped = Math.max(0, Math.min(dyn.frames.length - 1, idx));
      setDynamicsFrameIdx(clamped);
      const res = await client.applyDynamicsFrame(clamped);
      await refreshPosesOnly(res.shm.pose_tag);
      viewportRef.current?.setReactionForceVectors(res.frame.bushing.reactions);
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
          await applySnapshotAndStreams(st, true);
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
    async (fn: () => Promise<void>) => {
      setBusy(true);
      try {
        await fn();
      } catch (err) {
        showNotice(err instanceof Error ? err.message : String(err), true);
      } finally {
        setBusy(false);
      }
    },
    [showNotice]
  );

  const importStep = async (path: string) => {
    const res = await client.importStep(path.trim());
    await applySnapshotAndStreams(res.snapshot, true);
    viewportRef.current?.setCameraPreset("fit");
    selectInstance(res.instance_id);
    showNotice("已导入 STEP 文件");
  };

  // Global CAD Keyboard Shortcuts (Ctrl+Z Undo, Ctrl+Y Redo, F Flip latest mate, R Rotate 90°)
  useEffect(() => {
    const onKeyDown = (ev: KeyboardEvent) => {
      const tag = (ev.target as HTMLElement | null)?.tagName;
      if (tag === "INPUT" || tag === "SELECT" || tag === "TEXTAREA") return;

      if (document.querySelector("dialog[open]")) return;
      if (ev.key === "Escape") {
        setFocus(false);
        if (compact) {
          setShowLeft(false);
          setShowRight(false);
        }
      }
      if (ev.key === "Home") viewportRef.current?.setCameraPreset("fit");
      if (busy || !health?.ok || !snapshot || ev.repeat) return;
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
  }, [applySnapshotAndStreams, runAction, selectedInstanceId, showNotice, snapshot, busy, health?.ok, compact]);

  return (
    <div className="workbench-root">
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
        dragMode={dragMode}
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
        onToggleDragMode={() => {
          const next = !dragMode;
          setDragMode(next);
          showNotice(next ? "已开启拖动，可移动未固定零件" : "已切换到选择模式");
        }}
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
            const res = await client.hotReload(undefined, true);
            await applySnapshotAndStreams(res.snapshot, true);
            showNotice(`已重新加载 ${res.reloaded.length} 个外部 STEP 零件`);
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
            showNotice(
              `已导出验真账单（${res.overall_status === "passed" ? "已通过" : res.overall_status === "failed" ? "未通过" : "检查未完成"}）→ ${res.output_path}`
            );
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
          onSelectPort={(instId, portUuid) => {
            selectInstance(instId);
            setSelectedPortUuid(portUuid);
            openTool("ports");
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

        <section className="viewport-stage">
          <div ref={viewportHostRef} className="viewport-canvas-host" />
          <ViewportHud
            ref={guidesRef}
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
          {toast && (
            <div role="status" className={`toast-banner ${toast.isError ? "error" : ""}`}>
              {toast.isError ? <AlertCircle size={17}/> : <Info size={17}/>}
              <span>{toast.text}</span>
              <Tool icon={X} label="关闭通知" onClick={() => setToast(null)}/>
            </div>
          )}
        </section>

        <InspectorPanel
          snapshot={snapshot}
          activeTab={activeTab}
          onClose={() => setShowRight(false)}
          selectedInstanceId={selectedInstanceId}
          selectedPortUuid={selectedPortUuid}
          pickedTarget={pickedTarget}
          busy={busy || !health?.ok}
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
          onSnapMate={(params) =>
            runAction(async () => {
              const res = await client.snapMate(params);
              await applySnapshotAndStreams(res.snapshot);
              showNotice("已完成配合。可在「在位编辑」中投影孔系。");
            })
          }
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
              setLastSolve(res.solve);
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
              showNotice(`已计算 ${res.sweep.steps} 帧，可播放全行程`);
            })
          }
          onScrubDrive={(jointId, value, fraction) => {
            setSweepPlaying(false);
            setDynamicsPlaying(false);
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
              setSweptReport(null);
              const res = await client.verifyL3Static();
              setStaticReport(res.static_report);
              const pts = res.static_report.pairs
                .filter((p) => p.is_failure && p.witness_point_a_mm)
                .map((p) => p.witness_point_a_mm!);
              viewportRef.current?.setVerificationOverlays({ collisionPoints: pts });
              showNotice(
                res.static_report.passed
                  ? `静态检查通过，${res.static_report.whitelisted_count} 对豁免`
                  : `静态检查未通过，发现 ${res.static_report.interference_count} 处干涉`, !res.static_report.passed
              );
            })
          }
          onVerifyL3Swept={() =>
            runAction(async () => {
              setStaticReport(null);
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              const res = await client.verifyL3Swept(undefined, 17);
              setLastSweep(res.sweep);
              setSweptReport(res.swept_report);
              const pts = res.swept_report.pairs
                .filter((p) => p.is_failure && p.witness_point_a_mm)
                .map((p) => p.witness_point_a_mm!);
              viewportRef.current?.setVerificationOverlays({ collisionPoints: pts });
              showNotice(
                res.swept_report.passed
                  ? `全行程检查通过，${res.swept_report.whitelisted_count} 对豁免`
                  : `全行程检查未通过，发现 ${res.swept_report.interference_count} 处干涉`, !res.swept_report.passed
              );
            })
          }
          onVerifyL3Corridor={(instanceId, axis, distMm) =>
            runAction(async () => {
              const res = await client.verifyL3Corridor(instanceId, axis, distMm);
              setCorridorReport(res.corridor_report);
              const inst = snapshot?.document.instances[instanceId];
              const origin: [number, number, number] = inst
                ? [
                    inst.transform.translation_mm[0],
                    inst.transform.translation_mm[1],
                    inst.transform.translation_mm[2] + 35,
                  ]
                : [0, 0, 35];
              const hitPts = res.corridor_report.obstructions
                .filter((o) => o.witness_point_mm)
                .map((o) => o.witness_point_mm!);
              viewportRef.current?.setVerificationOverlays({
                collisionPoints: hitPts,
                corridor: {
                  origin,
                  axis,
                  distance: distMm,
                  insertable: res.corridor_report.insertable,
                },
              });
              showNotice(
                res.corridor_report.insertable
                  ? `插装走廊畅通，检查距离 ${distMm} mm`
                  : `插装走廊受阻，发现 ${res.corridor_report.obstructions.length} 处阻挡`, !res.corridor_report.insertable
              );
            })
          }
          onJumpToCollisionFrame={(stepIndex) =>
            runAction(async () => {
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              const res = await client.applySweepFrame(stepIndex);
              setSweepFraction(res.frame.fraction);
              await refreshPosesOnly(res.shm.pose_tag);
              showNotice(`已定位干涉帧 #${stepIndex}（行程 ${Math.round(res.frame.fraction * 100)}%）`);
            })
          }
          onRunL4ADynamics={(cfg) =>
            runAction(async () => {
              setSweepPlaying(false);
              setDynamicsPlaying(false);
              const res = await client.runL4ASimulation(cfg);
              setDynamicsResult(res.dynamics);
              setDynamicsFrameIdx(0);
              await refreshPosesOnly(res.shm.pose_tag);
              if (res.dynamics.frames[0]) {
                viewportRef.current?.setReactionForceVectors(res.dynamics.frames[0].bushing.reactions);
              }
              const env = res.dynamics.motor_envelope;
              showNotice(
                `电机校核${{pass:"通过",warning:"警告",fail:"未通过"}[env.status]} · 有效扭矩 ${env.rms_torque_nm.toFixed(3)} N·m · 末端偏移 ${res.dynamics.max_tip_deflection_um.toFixed(2)} µm`, env.status !== "pass"
              );
            })
          }
          onRunL4BInsertion={(params) =>
            runAction(async () => {
              const res = await client.runL4BInsertion(params);
              setL4bInsertion(res.insertion);
              showNotice(
                `插装${res.insertion.passed ? "通过" : "未通过"} · 峰值 ${res.insertion.peak_insertion_force_n.toFixed(1)} N · ${res.insertion.elapsed_ms.toFixed(1)} ms`, !res.insertion.passed
              );
            })
          }
          onRunL4BMonteCarlo={(params) =>
            runAction(async () => {
              const res = await client.runL4BMonteCarlo(params);
              setL4bMonteCarlo(res.monte_carlo);
              showNotice(
                `蒙特卡洛分析 · ${res.monte_carlo.num_trials} 次抽样 · 良率 ${res.monte_carlo.yield_pct.toFixed(1)}% (${res.monte_carlo.elapsed_ms.toFixed(1)} ms)`
              );
            })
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

      {dynamicsResult && (
        <TimelineScrubber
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
        <span className="mouse-help"><Mouse size={15}/>{dragMode ? "左键拖动零件" : "左键旋转"}　右键平移　滚轮缩放</span>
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
