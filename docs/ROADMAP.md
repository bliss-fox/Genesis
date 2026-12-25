# Genesis 愿景与四阶段完成度路线图

## 愿景

让创作者从一块空白工作台出发，亲手构建、装配、驱动并验证引擎开发者从未预设过的机械与自动化设备——移动一个支点、替换一块零件、改变负载或增加约束，系统都基于真实几何与物理定律给出诚实反馈，而不是依赖预写动画或硬编码设备模板。

---

## 当前起跑线（2026-12-25 精简完成后）

经过 [ADR-023](DECISIONS.md#adr-023) 仓内瘦身与流程解绑，Genesis 已收敛为纯 C++20 单栈工程（`OCCT 7.9.3` + `Project Chrono 10.0` + `Wicked Engine 0.72.156`），核心无窗回归套件可在约 40 秒内跑完，轻量架构门禁不到 3 秒。

当前已具备的底座能力：
- 平面多零件拉伸造形、精确 OCCT 质量/惯量积分、永久身份发号与同版 BOM 分组；
- 固定连接与理想旋转副、雅可比 SVD/QR 秩诊断与 Tarjan 环路检测；
- 有限恒转矩、定时断能、粘性阻尼、隐式 HHT 求解、半步校核与能量收支核算；
- `genesis.work` v1–v4 离线可编辑存档与原子写盘保护。

**本机已就绪但尚未接线的重型能力**（零额外下载即可推进 Stage 1–3）：
- `build/world-deps/Library/` 已包含完整 OCCT 7.9.3 `TKDESTEP`、`TKXCAF`、`TKDEGLTF`、`TKDESTL`、`TKRWMesh` 动态库与头文件；
- `build/world-deps/chrono-src/` 已包含 Chrono Bullet 碰撞与全套运动副源码；
- `build/viewer-deps/wicked/` 已编入 Wicked Engine `wi::gui` 组件。

---

## 四阶段完成度规划

```mermaid
flowchart LR
    S1["Stage 1<br/>CAD 互通与 3D 建形"] --> S2["Stage 2<br/>Chrono 接触摩擦与新关节"]
    S2 --> S3["Stage 3<br/>现代 CAD/CAE UI + 拆旧 HUD"]
    S3 --> S4["Stage 4<br/>传感器 + 虚拟控制 + 多零件 AI"]
```

### Stage 1：真实 CAD 互通与 3D 建形（零新增外部下载）

**目标**：打破“只能画平面 XY 直边拉伸件”的瓶颈，打通外部工业 CAD 资产互通与基本 3D 零件建形。

- **STEP / glTF / STL 读写闭环**
  - 在 `native/world/CMakeLists.txt` 与 `apps/world_viewer/CMakeLists.txt` 链接本机已有的 `TKDESTEP`、`TKXCAF`、`TKDEGLTF`、`TKDESTL`、`TKRWMesh`；
  - 支持导入真实外部 STEP 单件与多件装配（保留零件名、层级与单位归一化，以留存的 `tests/fixtures/festo_eadp_assembly.step` 作为黄金无窗回归夹具）；
  - 支持导出精确 STEP AP242 以及标准 glTF 2.0 / STL 显示网格。
- **3D 建形与特征补全**
  - 将内核已实现的 `BRepAlgoAPI_Cut`（`cuts_mm`）开放至交互界面，支持通孔、盲孔与避空切除；
  - 扩展草图原语：圆、圆弧、腰形槽，及基础特征（圆角 `BRepFilletAPI_MakeFillet` / 倒角 `BRepFilletAPI_MakeChamfer`）；
  - 解除 XY 平面唯一基准限制，升级零件位姿为完整 6-DOF 3D 位姿并支持自定义工作平面。

**验收判据**：无窗测试稳定导入 `festo_eadp_assembly.step` 并校验精确质量/体积与导出回读一致；交互可创建带孔/圆角零件并在 3D 空间摆放与存档重开。

---

### Stage 2：真实多体物理——接触、摩擦与完整机械运动副

**目标**：从“无碰撞平面理想连杆”跃迁为能处理真实撞击、限位、推料、摩擦夹持与常见传动的通用多体物理引擎。

- **Chrono 接触与干摩擦求解路径**
  - 针对当前 `SparseQR + HHT` 无法解单边接触互补问题的局限，引入接触求解路径（优先对比 `ChSystemNSC` + `ChSolverPSOR` / `ChSolverBarzilaiBorwein` + `EULER_IMPLICIT_LINEARIZED` + `ChCollisionSystem::Type::BULLET` 与 `ChSystemSMC`，按需启用 `CH_USE_BULLET_DOUBLE=ON` 保障毫米级接触精度）；
  - 从 OCCT B-Rep 自动派生凸分解/三角网格碰撞体，为零件增加库仑静/动摩擦系数与恢复系数材料属性；
  - 建立无窗物理基准回归：硬挡块撞击、斜面滑动摩擦阈值、滑块推料与夹爪摩擦夹持。
- **核心运动副与传动元件**
  - 接入移动副（`ChLinkLockPrismatic`）、圆柱副、球副、线性/扭转弹簧阻尼（`ChLinkTSDA`/`ChLinkRSDA`）与行程硬限位；
  - 接入齿轮、丝杠、同步带传动耦合以及速度-转矩包络曲线电机；
  - 在 3D 装配模式下解除当前对每件活动体施加的 `ChLinkMateGeneric` XY 平面锁死。

**验收判据**：无窗测试对照解析解与独立积分器验证移动副、弹簧阻尼、斜面临界摩擦角、挡块碰撞恢复及齿轮传动比，并保持能量/约束诊断诚实可靠。

---

### Stage 3：现代 CAD/CAE 工作区 UI（彻底淘汰手写 HUD 与旧单件代码）

**目标**：以直观、可发现的现代工程界面取代手写文本 HUD 与 15+ 快捷键盲记，同时彻底清理遗留单件子系统。

- **1 天架构选型验证**
  - 对比 **零外部依赖直接启用 Wicked `wi::gui`** vs **接入 MIT `Dear ImGui + ImPlot`（DX12 SRV + Win32 `WndProc`）**，重点核验中文 IME、高 DPI 缩放、Docking 停靠布局与实时曲线绘制能力。
- **产品化工程工作区**
  - 顶部工具栏：新建/导入 STEP/建形/切除/连接/驱动/仿真启停与导出；
  - 左侧装配大纲树与同版 BOM 面板（严格延续加工件/标准件分组计数、未知项“待确认”、示例单列规则）；
  - 右侧属性检视器：选中零件、运动副、接触材料或驱动后可视化实时编辑参数；
  - 3D 视口平移/旋转 Gizmo 与实时转速/转矩/功率/能量曲线图。
- **一次性彻底清除旧单件子系统**
  - 下线全部手写 HUD，并同步删除 `native/world/src/comparison.cpp` 与 `apps/world_viewer` 中全部 `comparison` / `assist` 遗留接线（将“单件”统一为 1 件多零件世界）。

**验收判据**：新用户不看快捷键手册即可完成导入/建形 → 装配连接 → 设驱动与负载 → 仿真查看曲线 → 保存重开完整流程；`comparison`/`assist` 代码清零且无窗回归全绿。

---

### Stage 4：传感器、虚拟控制与多零件 AI 辅助设计

**目标**：从单台机械扩展到带感知与时序控制的自动化工位，并接入面向真实多零件装配的现代 AI 辅助。

- **传感器与确定性控制闭环**
  - 在已提交的 Chrono 物理快照上采样位置、限位、接近与力/力矩传感器（严禁视图插值写入控制状态）；
  - 接入固定扫描周期的确定性时序控制器 / 软 PLC 运行时，跑通“检测 → 夹持 → 移栽 → 释放”多工位联动（可参考只读库 `E:\project` 真实工业装配案例做场景检验）。
- **多零件 AI 辅助设计**
  - 选择性复用归档 Tag `archive/ai-01-3b21333` 中的原生 C++ WinHTTP/DPAPI 密钥与模型配置框架；
  - 面向多零件装配提供参数优化建议、隔离副本对照试算与冲突/过载故障诊断，严格保持“模型只排建议与语义，OCCT/Chrono 给出确定性数值，人确认后经原子事务写入”的红线。
