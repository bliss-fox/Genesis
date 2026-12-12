import { Activity, History, Layers3, Magnet, Move3D, ScanLine, ShieldCheck, Target, Wrench } from "lucide-react";

export const workspaces = {
  snap: { label: "配合", title: "配合推荐", icon: Magnet },
  edit: { label: "在位编辑", title: "在位编辑", icon: Wrench },
  ports: { label: "接口", title: "装配接口", icon: Target },
  stack: { label: "修饰栈", title: "修饰栈", icon: Layers3 },
  l2: { label: "运动", title: "机构运动", icon: Move3D },
  l3: { label: "干涉检查", title: "干涉与可装性", icon: ShieldCheck },
  l4a: { label: "动力学", title: "整机动力学", icon: Activity },
  l4b: { label: "插装仿真", title: "紧配合插装", icon: ScanLine },
  stm: { label: "历史", title: "操作历史", icon: History },
};
export type InspectorTab = keyof typeof workspaces;
