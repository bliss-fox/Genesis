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
  - 已支持导入真实外部 STEP 单件与多件装配（保留零件名、实例变换和无损 B-Rep，并归一化单位。Genesis 装配采用扁平零件列表，`tests/test_cad_io.py` 对 `festo_eadp_assembly.step` 12 件装配导入与 STEP AP242 往返体积/质心精度回归全绿）；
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
  - 无窗解析基准套件 `tests/test_stage2_physics.py` 全绿验证：斜面静摩擦自锁与动摩擦加速解析解、硬挡块碰撞（测量接触穿透、终点、反弹和能量变化）、推杆摩擦推料断能减速，以及高/低摩擦双爪夹持工件抗重力举升与滑落对照。
- **核心运动副、弹簧、传动耦合、电机曲线与 3D 自由动力学**（已完成）
  - 已接入移动副（`ChLinkLockPrismatic`）、圆柱副（`ChLinkLockCylindrical`）、球副（`ChLinkLockSpherical`）、`limits_mm`/`limits_deg` 行程硬限位、线性/扭转弹簧阻尼（`ChLinkTSDA` + 无跳变 `TorsionalSpringLoad3D`）、齿轮/同步带/丝杠耦合（`ChShaft` + `ChShaftsGear`）、线性推力/阻尼与直流/分段速度-转矩包络曲线；
  - 已在 3D 模式下解除 XY 平面锁，升级 `genesis.work` v6 存档，并在 `Genesis.exe` 连接面板接入移动/圆柱/球副与 X/Y/Z 轴向切换（全量 186 条回归零失败）。

---

### Stage 3：现代 CAD/CAE 工作区 UI（已完成 · [ADR-026](DECISIONS.md#adr-026)）

**目标**：以直观、可发现的现代工程界面取代手写文本 HUD 与 15+ 快捷键盲记，同时彻底清理遗留单件子系统。

- **架构选型与零侵入 DX12 集成**（已完成）
  - 对比 Wicked `wi::gui` 与 **MIT `Dear ImGui v1.91.9-docking` + MIT `ImPlot v0.16`** 后选定后者；
  - 通过 `apps/world_viewer/imgui_backend.{hpp,cpp}` 直接消费 Wicked 公开 `GraphicsDevice` API 与 2 个 DXC 编译的 HLSL6 着色器（`imgui_{vs,ps}.cso`），实现零 Wicked 源码改动、高 DPI 锐利全中文 TrueType 字体、原生 Win32 中文 IME、全局透明中心 DockSpace 与硬件加速实时曲线图。
- **产品化工程工作区**（已完成）
  - 顶部菜单与工具栏：新建/打开/保存/导入 STEP/导出 CAD、一键生成方块/圆柱/腰槽参数件、2D 草图、撤销/重做、3D Gizmo（平移/旋转/关）、仿真启停复位与 3D/平面、碰撞一键切换；
  - 左侧停靠窗：装配大纲树 + 同版 BOM 表格（严格守住加工件/标准件分组、名称/编号/计划用量/实例数、种数/件数汇总、未知项“待确认”与示例单列单计）；
  - 右侧属性检视器：三选项卡可视化实时编辑零件属性/OCCT 物性/3D 特征/碰撞材质、五类 3D 连接副与行程限位、Stage 2 驱动/负载/弹簧/齿轮·皮带·丝杠耦合与 Chrono 求解器配置（全部经 `world::History` 原子提交）；
  - 3D 视口交互式平移/旋转 Gizmo（`Shift` 1 mm / 5° 吸附）+ 底部 `ImPlot` 实时转速/转矩·推力/功率与能量收支/接触穿透曲线及诚实诊断栏。
- **彻底清除旧手写 HUD 与遗留单件子系统**（已完成）
  - 永久删除 `native/world/include/comparison.hpp`、`native/world/src/comparison.cpp` 与 `apps/world_viewer/` 下全部 17 个旧手写 HUD、`comparison`、`assist` 与 `pivot_layout` 文件，更新 `tests/test_architecture_gates.py` 永久锁死旧残留回流。

---

### Stage 4：传感器、虚拟控制与多零件 AI 辅助设计（已完成 · [ADR-027](DECISIONS.md#adr-027)）

**目标**：从单台机械扩展到带感知与时序控制的自动化工位，并接入面向真实多零件装配的现代 AI 辅助。

- **快照传感器与确定性软 PLC 控制闭环**（已完成）
  - 已在 `native/world/src/automation.cpp`、`dynamics_3d.cpp` 与 `trajectory.cpp` 落地四类物理快照传感器（`joint_position`、`limit_switch` 含滞回、`proximity` 3D 距离感应、`force_torque` 关节力/力矩与 Bullet 实测接触法向力），严格在每步 Chrono 求解后采样；
  - 已实现固定扫描周期（`scan_period_us` 须为 `step_us` 正整数倍）零阶保持（ZOH）确定性软 PLC，严格仅控制有限物理力/转矩驱动（拒绝强制速度/位置字段），并在 `tests/test_stage4_automation_ai.py` 实测跑通 3D Bullet 摩擦“检测 → 夹持 → 移栽 → 制动 → 释放 → 完成”多工位联动及低摩擦阴性对照；
  - 已升级 `genesis.work` v7 存档向后兼容支持传感器与控制器保存/重开。
- **多零件 AI 辅助设计、隔离对照与安全加密接入**（已完成）
  - 已在 `native/world/include/ai_advisor.hpp`、`src/ai_advisor.cpp` 实现多零件工程诊断（`analyze_assembly_diagnostics`）与严格隔离的 `world::History` 沙盒 Chrono 对照试算（`evaluate_assembly_candidates_isolated`，CLI `--analyze-assembly` / `--compare-candidates`），严守“AI/规则只给语义与补丁、OCCT/Chrono 实算全部指标、人确认后原子提交”红线；
  - 已选择性复用 `archive/ai-01-3b21333` 原生 C++ WinHTTP TLS + Windows Credential Manager / DPAPI 加密存储（零明文密钥、端点绑定、日志脱敏），在 `Genesis.exe` 右侧停靠窗提供 `自动化·PLC` 与 `AI 辅助·对照` 现代 ImGui 选项卡，并通过 `world_ai_security_contract.exe` 自动化回归验证。


### 工程可信度与验收（[ADR-028](DECISIONS.md#adr-028)）

- 用搬运工位与双传感器滑台核对编辑、撤销、重做及存档后的控制逻辑。删除时报告仍在使用的传感器、运动副和 PLC 步序。
- NSC 和 SMC 分别验证静止保持、起滑和独立动摩擦系数。SMC 硬挡块基准核对不同步长下的终点、反弹和能量变化，记录实际内部步长。
- 按输入公差和既有目标独立判定三维试算。候选对照与直接试算使用相同目标和公差，结果绑定实验版本。
- 搬运验收按工件实际结尾位置区分到位与未到位，两个对照都可以进入 `DONE`。桌面端和无窗路径分别验证。
