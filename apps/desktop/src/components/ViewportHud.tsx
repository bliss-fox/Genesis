import { useImperativeHandle, useState, type Ref } from "react";
import {
  Box, Boxes, CircleDot, Grid2X2, Maximize, Minimize, Scan, ScanLine, Tags,
  ZoomIn, ZoomOut, MousePointer2, Hand, Undo2,
} from "lucide-react";
import { Menu, Tool } from "./Controls";
import { pairMeasure } from "./review";
import type { AssemblyDocument, NarrowphasePairResult, PickedTarget } from "../types/engine";
import type { CameraPreset, Projection } from "../viewport/CadViewport";
import { instanceName } from "./parts";
import { portLabel } from "./portLabel";

interface ViewportHudProps {
  ref: Ref<(view: Projection) => void>;
  witness: NarrowphasePairResult | null;
  mode: "assembly" | "motion" | "review";
  activeActions: boolean;
  dragMode: boolean;
  canDrag: boolean;
  onDragMode: (drag: boolean) => void;
  isolated: boolean;
  onRestore: () => void;
  doc: AssemblyDocument | null;
  hoverTarget: PickedTarget | null;
  selected: string | null;
  onPreview?: () => void;
  onSelect: (id: string) => void;
  focus: boolean;
  onFocus: () => void;
  onZoom: (scale: number) => void;
  onToggleGrid: () => void;
  grid: boolean;
  showPorts: boolean;
  showEdges: boolean;
  wireframe: boolean;
  onTogglePorts: () => void;
  onToggleEdges: () => void;
  onToggleWireframe: () => void;
  onCameraPreset: (preset: CameraPreset) => void;
}

const views = { iso: "轴测", front: "前", top: "上", right: "右", back: "后", bottom: "下", left: "左" };

function Compass({ axes, onView }: { axes: Projection["axes"]; onView: ViewportHudProps["onCameraPreset"] }) {
  const [x, y, z] = axes;
  const faces = [
    ["front", x, z, -y.z], ["back", x.clone().negate(), z, y.z],
    ["right", y, z, x.z], ["left", y.clone().negate(), z, -x.z],
    ["top", x, y, z.z], ["bottom", x, y.clone().negate(), -z.z],
  ] as const;
  return <>
    <div className="cube">
      {faces.map(([face, u, v, depth]) => {
        if (depth < 0.002) return null;
        const normal = u.clone().cross(v);
        const transform = "matrix(" + [u.x, -u.y, -v.x, v.y, normal.x * 25, -normal.y * 25].join() + ")";
        return <button key={face} title={views[face] + "视图"} style={{ transform }}
          onClick={() => onView(face)}>{views[face]}</button>;
      })}
    </div>
    <svg className="axes" width="94" height="94" viewBox="-47 -47 94 94" aria-hidden="true">
      {axes.map((a, i) => <g key={i} fill={["#dc5057", "#149b71", "#3676eb"][i]}>
        <line x2={a.x*32} y2={-a.y*32} strokeWidth={2} stroke={["#dc5057", "#149b71", "#3676eb"][i]}/>
        <circle cx={a.x*32} cy={-a.y*32} r={3}/>
        {Math.abs(a.z) < 0.98 && <text x={a.x*42} y={-a.y*42+4} textAnchor="middle">{"XYZ"[i]}</text>}
      </g>)}
      <circle r={3.5} fill="#68788f"/>
    </svg>
  </>;
}

function Labels({ view, doc, selected, onSelect }: Pick<ViewportHudProps, "selected" | "onSelect"> & {
  view: Projection; doc: AssemblyDocument;
}) {
  const { width, height, anchors } = view;
  const placed: { x: number; y: number }[] = [];
  return <div className="annotations">
    {anchors.map(({ id, point }) => {
      const inst = doc.instances[id];
      if (!inst || !inst.visible || Math.max(Math.abs(point.x), Math.abs(point.y)) > 0.98) return null;
      const left = point.x < 0;
      const side = left ? -1 : 1;
      const x = (1 + point.x) * width / 2, y = (1 - point.y) * height / 2;
      const tx = Math.max(59, Math.min(width - 59, x + side * width * 0.22));
      const ty = Math.max(width < 670 ? 76 : 109, Math.min(height - 113, y + (point.y > 0 ? -1 : 1) * height * (width < 670 ? 0.18 : 0.12)));
      if (placed.some(p => Math.abs(p.x - tx) < 115 && Math.abs(p.y - ty) < 40)) return null;
      placed.push({ x: tx, y: ty });
      return <div key={id} className={selected === id ? "leader selected" : "leader"}>
        <svg width={width} height={height} aria-hidden="true">
          <polyline points={[x,y, x + (tx-x)*0.56,ty, tx,ty].join(" ")} fill="none" stroke="currentColor" strokeWidth="1.3"/>
          <circle cx={x} cy={y} r="4" fill="currentColor" stroke="white" strokeWidth="1.8"/>
        </svg>
        <button className="truncate" title={inst.name} style={{ left: tx, top: ty }} onClick={() => onSelect(id)}>
          {instanceName(doc, inst)}
        </button>
      </div>;
    })}
  </div>;
}

function hoverText(doc: AssemblyDocument, target: PickedTarget) {
  const inst = target.instanceId && doc.instances[target.instanceId];
  if (!inst || target.kind === "none") return "";
  const def = doc.definitions[inst.definition_id];
  const name = instanceName(doc, inst);
  if (target.kind === "port") {
    const port = def.ports.find(p => p.port_uuid === target.portUuid);
    return name + " · " + (port ? portLabel(def, port) : "接口");
  }
  const face = target.kind === "face" ? def.face_metadata[target.brepId] : null;
  const edge = target.kind === "edge" ? def.edge_metadata[target.brepId] : null;
  const diameter = face?.diameter_mm ?? edge?.diameter_mm;
  const detail = diameter != null ? "Ø" + diameter.toFixed(2) + " mm"
    : face ? face.area_mm2.toFixed(2) + " mm²" : edge ? edge.length_mm.toFixed(2) + " mm" : "";
  return [name, (face ? "面 #" : "边 #") + target.brepId, detail].filter(Boolean).join(" · ");
}

function WitnessLabel({ view, doc, pair }: { view: Projection; doc: AssemblyDocument; pair: NarrowphasePairResult }) {
  if (!view.witness) return null;
  const x = (view.witness.x + 1) * view.width / 2;
  const y = (1 - view.witness.y) * view.height / 2;
  if (x < 8 || x > view.width - 8 || y < 115 || y > view.height - 65) return null;
  const measurement = pairMeasure(pair);
  return <div className="witness-label" data-flip={x > view.width - 240} style={{left:x,top:y}}>
    <div>
      <b className="truncate">{instanceName(doc, doc.instances[pair.instance_a_id])} × {instanceName(doc, doc.instances[pair.instance_b_id])}</b>
      <strong>{measurement.value} {measurement.unit}</strong>
    </div>
  </div>;
}

export function ViewportHud(p: ViewportHudProps) {
  const [view, setView] = useState<Projection>();
  useImperativeHandle(p.ref, () => setView, []);
  const [labels, setLabels] = useState(true);
  const annotated = labels && !p.showPorts && p.mode === "assembly";
  const hover = p.doc && p.hoverTarget ? hoverText(p.doc, p.hoverTarget) : "";
  const hasParts = p.doc && Object.keys(p.doc.instances).length > 0;
  return <>
    {view && p.doc && p.witness && <WitnessLabel view={view} doc={p.doc} pair={p.witness}/>}
    {view && <Compass axes={view.axes} onView={p.onCameraPreset} />}
    {view && p.doc && annotated && <Labels view={view} doc={p.doc} selected={p.selected} onSelect={p.onSelect}/>}
    <div className="view-header">
      {p.mode !== "review" && <div className="pointer-tools">
        <button aria-pressed={!p.dragMode} onClick={() => p.onDragMode(false)}><MousePointer2 size={16}/>选择</button>
        <button disabled={!p.canDrag} aria-pressed={p.dragMode} onClick={() => p.onDragMode(true)}><Hand size={16}/>拖动</button>
      </div>}
      <Menu label="切换视角" className="float-btn" trigger={<><Box size={16}/>视角</>}>
        {(Object.keys(views) as (keyof typeof views)[]).map(key =>
          <button key={key} onClick={() => p.onCameraPreset(key)}>{views[key]}视图</button>)}
      </Menu>
      {p.onPreview && <button className="float-btn" onClick={p.onPreview}>项目预览</button>}
      {p.isolated && <button className="float-btn restore" onClick={p.onRestore}><Undo2 size={15}/>恢复总览</button>}
    </div>
    {hover && <span className="hover-label truncate" title={hover}>{hover}</span>}
    {!hasParts && <div className="stage-empty">
      <Boxes size={46} strokeWidth={1.2}/>
      <strong>{p.doc ? "当前装配为空" : "正在连接本地引擎"}</strong>
      {p.doc ? "导入 STEP 文件，或从顶部菜单打开示例。" : "请确认本地服务已启动，连接后将自动加载装配。"}
    </div>}
    <div className="view-tools" data-context={p.activeActions} aria-label="视口工具">
      <Tool icon={Scan} label="适应窗口 (Home)" onClick={() => p.onCameraPreset("fit")}/>
      <Tool icon={ZoomIn} label="放大" onClick={() => p.onZoom(0.8)}/>
      <Tool icon={ZoomOut} label="缩小" onClick={() => p.onZoom(1.25)}/>
      <span className="rule"/>
      <Tool icon={Grid2X2} label="地面网格" active={p.grid} onClick={p.onToggleGrid}/>
      <Tool icon={ScanLine} label="轮廓边线" active={p.showEdges} onClick={p.onToggleEdges}/>
      <Tool icon={Boxes} label="线框模式" active={p.wireframe} onClick={p.onToggleWireframe}/>
      <Tool icon={CircleDot} label="装配接口" active={p.showPorts} onClick={p.onTogglePorts}/>
      {p.mode === "assembly" && !!view?.anchors.length && <Tool icon={Tags} label="零件标注" active={labels && !p.showPorts} onClick={() => {
        if (p.showPorts) p.onTogglePorts();
        setLabels(p.showPorts || !labels);
      }}/>}
      <span className="rule"/>
      <Tool icon={p.focus ? Minimize : Maximize} label={p.focus ? "退出专注视图" : "专注视图"} onClick={p.onFocus}/>
    </div>
  </>;
}
