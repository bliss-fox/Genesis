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

### Stage 1：真实 CAD 互通与 3D 建形（已完成 · [ADR-024](DECISIONS.md#adr-024)）

**目标**：打破“只能画平面 XY 直边拉伸件”的瓶颈，打通外部工业 CAD 资产互通与基本 3D 零件建形。

- **STEP / glTF / STL 读写闭环**（已完成）
  - 已在 `native/world/CMakeLists.txt` 与 `apps/world_viewer/CMakeLists.txt` 链接 `TKDESTEP`、`TKXCAF`、`TKDEGLTF`、`TKDESTL`、`TKRWMesh`、`TKFillet` 并固化零 GPLv3 传递运行时 DLL；
  - 已支持导入真实外部 STEP 单件与多件装配（保留零件名、层级、无损 B-Rep 与单位归一化，`tests/test_cad_io.py` 对 `festo_eadp_assembly.step` 12 件装配导入与 STEP AP242 往返体积/质心精度回归全绿）；
  - 已支持导出精确 STEP AP242、米制标准 glTF 2.0（`.glb` / `.gltf`）与二进制/ASCII STL，并接入 `Genesis.exe`（`Ctrl+I` 导入 STEP、`Ctrl+E` 导出 CAD）。
- **3D 建形与特征补全**（已完成）
  - 已实现解析圆（`circle`）、腰形槽（`slot`）、混合直线+三点圆弧草图（`sketch`）、通孔/盲孔（`hole`）、槽切（`slot_cut`）、多边形盲腔（`pocket`）、边圆角（`fillet`）与边倒角（`chamfer`）；
  - 已支持自定义工作平面（`xy`/`xz`/`yz` 与任意正交基）、完整 6-DOF 3D 位姿（$R_z R_y R_x$）、`genesis.work` v5 离线重开存档以及 `Genesis.exe` 零件编辑模式内的 3D 姿态与打孔/圆角/倒角交互入口（`tests/test_3d_features.py` 解析体积/质心/惯量张量回归全绿，且平面动力学对 3D 倾角显式拦截）。

---

### Stage 2：真实多体物理——接触、摩擦与完整机械运动副（已完成 · [ADR-025](DECISIONS.md#adr-025)）

**目标**：从“无碰撞平面理想连杆”跃迁为能处理真实撞击、限位、推料、摩擦夹持与常见传动的通用多体物理引擎。

- **Chrono 双精度接触与干摩擦求解路径**（已完成）
  - 已在 `scripts/build_world.ps1` 中以 `-DCH_USE_BULLET_DOUBLE=ON` 构建 `Chrono_core.dll`，在 `native/world/src/dynamics_3d.cpp` 中落地 `ChSystemNSC`（`chrono_sparse_qr`/`chrono_bb`/`chrono_psor` + `EULER_IMPLICIT_LINEARIZED`）与 `ChSystemSMC`（`chrono_smc`）双接触求解路径；
  - 已实现从 OCCT 几何确定性派生精确 Box/Cylinder/ConvexHull/TriangleMesh 碰撞体、强制 `contact_material.source` 溯源与共副窄相自碰过滤；
  - 无窗解析基准套件 `tests/test_stage2_physics.py` 全绿验证：斜面静摩擦自锁与动摩擦加速解析解、硬挡块碰撞（NSC 与 SMC 均零穿透）、推杆摩擦推料断能减速，以及高/低摩擦双爪夹持工件抗重力举升与滑落对照。
- **核心运动副、弹簧、传动耦合、电机曲线与 3D 自由动力学**（已完成）
  - 已接入移动副（`ChLinkLockPrismatic`）、圆柱副（`ChLinkLockCylindrical`）、球副（`ChLinkLockSpherical`）、`limits_mm`/`limits_deg` 行程硬限位、线性/扭转弹簧阻尼（`ChLinkTSDA` + 无跳变 `TorsionalSpringLoad3D`）、齿轮/同步带/丝杠耦合（`ChShaft` + `ChShaftsGear`）、线性推力/阻尼与直流/分段速度-转矩包络曲线；
  - 已在 3D 模式下解除 XY 平面锁，升级 `genesis.work` v6 存档，并在 `Genesis.exe` 连接面板接入移动/圆柱/球副与 X/Y/Z 轴向切换（全量 186 条回归零失败）。

---

### Stage 3：现代 CAD/CAE 工作区 UI（下一阶段 · 彻底淘汰手写 HUD 与旧单件代码）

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
