import type { PartDefinition, PortDatum } from "../types/engine";

export function portLabel(def: PartDefinition, port: PortDatum): string {
  const name = port.name.startsWith(def.name + " ") ? port.name.slice(def.name.length + 1) : port.name;
  return name.replace(/^Mount Face /, "安装面 ").replace(/^Pillow-Block Base /, "支座底面 ")
    .replace(/^Motor Mounting Flange /, "电机安装法兰 ").replace(/^Bolted Flange /, "螺栓法兰 ")
    .replace(/^Precision Bearing Bore /, "轴承孔 ").replace(/^Spigot Pilot /, "定位止口 ")
    .replace(/^Ballscrew Bearing Seat /, "丝杠轴承座 ").replace(/^Motor Shaft Bearing /, "电机轴承 ")
    .replace(/^Shaft Axis/, "轴线").replace(/^Rail Guide /, "导轨 ").replace(/^Carriage Pad /, "滑块 ");
}
