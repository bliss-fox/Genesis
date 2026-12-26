# Genesis Native Viewer (`apps/world_viewer`)

Windows x64 原生 DX12 CAD/CAE 客户端（`Genesis.exe`），基于 **Wicked Engine 0.72.156 (DX12)** + **Dear ImGui v1.91.9-docking (MIT)** + **ImPlot v0.16 (MIT)** 构建并动态链接 `world.dll`，只读消费后台 Chrono 线程发布的已提交物理快照。

## 构建与启动

```powershell
.\scripts\build_viewer.ps1
& .\build\world_viewer\Genesis.exe
```

- 无参数启动直接进入空白 CAD/CAE 停靠工作区；显式传入作品路径可离线重开 `genesis.work` v1–v8 存档：
  ```powershell
  & .\build\world_viewer\Genesis.exe .\build\world_viewer\works\<作品>.genesis.json
  ```
- 显式传入 `apps\world_viewer\cases\start.json` 可打开单件示例基线。

## 现代 CAD/CAE 工作区布局（Stage 3 · [ADR-026](../../docs/DECISIONS.md#adr-026)）

- **顶部菜单栏与快捷工具栏**：文件（新建/打开/保存/导入 STEP/导出 STEP·glTF·STL）、一键参数件（`+方块` / `+圆柱` / `+腰槽` / `+草图`）、撤销/重做、3D Gizmo 切换（`平移 W` / `旋转 R` / `关 Q`）、仿真运行控制（`运行 F5` / `暂停 F6` / `停止 F7` / `复位 F9`），以及 `3D/平面` 模式与 `碰撞开关` 一键切换。
- **左侧停靠窗（装配大纲与 BOM）**：
  - **装配大纲**：零件列表（支持一键设/取消机架、复制、删除）、连接副列表（失效连接红色高亮）、动力/弹簧/传动入口。
  - **同版 BOM**：严格按 `AGENTS.md` 红线 5 分列 **加工件** / **标准件** 及保留原类别，展示名称、编号、计划用量与实例数及独立种数/件数汇总，缺项显式标为“待确认”，示例单列单计。
- **右侧停靠窗（属性检视器）**：
  - **零件属性**：只读 OCCT 质量/体积/质心/惯量真值、名称/编号/BOM 分类、6-DOF 位姿、厚度/密度与材料预设、Stage 1 3D 特征管线（`+通孔`/`+腰槽切除`/`+圆角`/`+倒角`/撤特征）、Stage 2 碰撞代理形状与接触材料覆写。
  - **连接副**：创建/删除五类 3D 运动副（`fixed`/`revolute`/`prismatic`/`cylindrical`/`spherical`）、X/Y/Z 轴向、`limits_mm`/`limits_deg` 行程限位与自动对齐零件 B。
  - **动力·弹簧·传动·接触**：主驱动（恒转矩 / 推力 / 直流电机特性）、阻尼负载、线性与扭转弹簧、齿轮/皮带/丝杠耦合、Chrono 求解器与重力步长配置（全部经 `world::History` 原子提交并支持 `Ctrl+Z`/`Ctrl+Y`）。
  - **自动化·PLC（Stage 4 · [ADR-027](../../docs/DECISIONS.md#adr-027)）**：编辑四类物理快照传感器（位置/限位/接近/接触力），配置固定周期 ZOH 软 PLC 状态机或选取驱动运动副的限位开关生成往复模板，实时查看 PLC 步序与传感器 LED。
  - **AI 辅助·对照（Stage 4 · [ADR-027](../../docs/DECISIONS.md#adr-027)）**：多零件确定性工程诊断、隔离副本 Chrono 实算对照与人工确认原子应用（`Ctrl+Z` 可撤销），可选配置基于原生 WinHTTP TLS + Windows Credential Manager / DPAPI 加密存储的外部 OpenAI 兼容模型。
- **中心实时 DX12 3D 视口**：右键轨道旋转、中键平移、滚轮缩放、`1`/`Home`/`F` 视图复位适配；选中非机架零件后提供 3D 平移/旋转 Gizmo（按住 `Shift` 以 1 mm / 5° 吸附，释放即原子提交）。
- **底部停靠窗（实时遥测与物理诊断）**：`ImPlot` 实时绘制 **转速/线速度与转矩/推力**、**功率与能量收支审计（动能/势能/弹性能/输入功/耗散/残差）**、**碰撞接触点数与最大穿透深度** 三组曲线，并实时显示 PLC 状态、传感器指示灯与诚实物理诊断栏。

STEP 导入展开子装配并保留实例变换。材料待确认的导入件显示临时钢密度说明。自动化页可批量修改传感器引用和 PLC 步序，提交时由内核统一校验。

## 架构状态

- 旧手写 HUD、`native/world/src/comparison.cpp` 及 `apps/world_viewer` 中全部旧单件 `comparison` / `assist` 代码已在 Stage 3 彻底清除，并由 [test_architecture_gates.py](../../tests/test_architecture_gates.py) 持续守护。
- 无窗核心回归与轻量工程门禁见根目录 [AGENTS.md](../../AGENTS.md)。
