import { useEffect, useRef } from "react";
import { Box, Scan } from "lucide-react";
import type { DecodedMeshBundle } from "../ipc/binaryProtocol";
import type { AssemblyDocument } from "../types/engine";
import { CadViewport } from "../viewport/CadViewport";
import { Modal, Tool } from "./Controls";

export function ProjectPreview({ doc, bundle, onClose }: {
  doc: AssemblyDocument; bundle: DecodedMeshBundle; onClose: () => void;
}) {
  const host = useRef<HTMLDivElement>(null);
  const viewport = useRef<CadViewport>(null);
  useEffect(() => {
    const vp = new CadViewport(host.current!);
    viewport.current = vp;
    vp.syncScene(doc, { ...bundle, meshes: new Map([...bundle.meshes].filter(([id]) => doc.definitions[id])) });
    return () => {
      viewport.current = null;
      vp.dispose();
    };
  }, [doc, bundle]);
  return <Modal title="项目零件预览" className="project-preview" onClose={onClose}>
    <div className="preview-summary">
      {Object.keys(doc.definitions).length} 种 · {Object.keys(doc.instances).length} 件　仅预览，示例仍保留在总装中
      <div className="grow"/>
      <Tool icon={Box} label="轴测视图" onClick={() => viewport.current?.setCameraPreset("iso")}/>
      <Tool icon={Scan} label="适应窗口" onClick={() => viewport.current?.setCameraPreset("fit")}/>
    </div>
    <div className="viewport-stage"><div className="viewport-canvas-host" ref={host}/></div>
  </Modal>;
}
