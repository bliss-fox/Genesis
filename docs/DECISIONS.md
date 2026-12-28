# 架构决策录（Architecture Decision Records, ADR）

> 本文件记录 Genesis 仍在生效的核心架构决策与取舍。历史决策全文（含原 Python/Tauri 工作台 ADR-001–005 及 M2.1–M2.2 历次审核细节 ADR-007–017、ADR-022）完整保存在不可变 Git Tag `archive/legacy-workbench-20261225` 中。

---

## 核心生效决策索引

| ADR | 主题 | 当前状态 |
| :--- | :--- | :--- |
| [ADR-006](#adr-006) | 纯 C++20 世界内核 + OCCT + Project Chrono + Wicked Engine 技术栈 | 生效 |
| [ADR-008](#adr-008) | 不可变设计句柄、唯一事务历史写入口与渲染/求解隔离 | 生效 |
| [ADR-011](#adr-011) | 字节级严格 JSON 预检与几何/GPU/历史四阶段原子提交 | 生效 |
| [ADR-018](#adr-018) | 局部坐标系位姿、`genesis.work` 离线可编辑存档与原子写盘 | 生效 |
| [ADR-019](#adr-019) | 统一多零件世界模型、永久身份发号与同版 BOM 加工件/标准件分组 | 生效 |
| [ADR-020](#adr-020) | 通用连接拓扑、雅可比 SVD/QR 秩与 Tarjan 环路诊断及固定步长 HHT | 生效 |
| [ADR-021](#adr-021) | 有限转矩动力、刚性粘性阻尼加载器、能量收支核算与七态结论分列 | 生效 |
| [ADR-023](#adr-023) | 单栈化深度精简、废除重审计阶段锁与四阶段完成度转型 | 生效 |
| [ADR-028](#adr-028) | 编辑保真、双系数摩擦及试算验收 | 生效 |
| [ADR-029](#adr-029) | DX12 客户端随包中文字体回退 | 生效 |
| [ADR-030](#adr-030) | DX12 装配名称与视口标注的显示和拾取 | 生效 |

---

## ADR-006

### 纯 C++20 世界内核、OCCT、Project Chrono 与 Wicked Engine 选型

- **状态**：2026-12-14 采纳，持续生效。
- **决策**：
  1. 自研 C++20 世界内核（`world.dll`）保有作品身份、设计修订、关系拓扑、仿真时钟与试验记录，支持无窗口 CLI 与桌面端共用。
  2. **OCCT 7.9.3**（LGPL-2.1 动态链接）负责确定性 B-Rep 建形、质量/质心/惯量积分、显示网格派生及后续 CAD I/O。
  3. **Project Chrono 10.0.0**（BSD-3）负责 C++ 正向多体动力学求解；物理步进按整数微秒/纳秒时钟推进，评价目标绝不驱动物体运动。
  4. **Wicked Engine 0.72.156**（MIT，Windows DX12）只读消费已提交快照，禁用其内建物理。
  5. 严禁引入 GPL-3.0 依赖；Python 仅用于轻量自动化测试与独立数学对照。

---

## ADR-008

### 不可变 `PreparedView` 句柄、唯一事务历史写入口与异步试算隔离

- **状态**：2026-12-14 采纳（整合 ADR-007/008/010 核心契约），持续生效。
- **决策**：
  1. `world::History` 是正式设计的唯一写入口；每次编辑、撤销、重做均发布全新不可变 `PreparedView` 与递增修订号，旧试算句柄与代次在正式状态变化后自动失效。
  2. 编辑草稿由客户端独占，确认前零写入正式历史；取消、失焦或校验失败保持原作品与重做栈完好。
  3. 后台 Chrono 线程与渲染线程经无锁发布区解耦，退出前按“取消后台任务 → 等待工作线程 → 等待 GPU”顺序安全回收资源。

---

## ADR-011

### 共享字节级严格 JSON 预检与四阶段原子提交

- **状态**：2026-12-15 采纳（整合 ADR-011/012/013 核心契约），持续生效。
- **决策**：
  1. 世界库导出共享 `world::parse_strict_json`，在 JSON 解析前执行字节级词法扫描：拒绝非法 UTF-8、控制字符、重复键（含 Unicode 转义）、过深嵌套及 IEEE-754 上溢/非零下溢归零，并经 `strict_int64` 拦截 64 位无符号整数回绕；CLI 与原生窗口强制共用同一入口。
  2. 几何变更与跨几何撤销/重做遵循四阶段原子提交（准备历史候选 → 离屏准备 GPU 资源 → 终检 → 渲染线程单点切换并安全回收旧资源），前置失败零破坏现场。

---

## ADR-018

### 零件局部坐标系位姿与 `genesis.work` 离线可编辑存档

- **状态**：2026-12-18 采纳，持续生效。
- **决策**：
  1. 零件几何定义严格位于零件局部坐标系，通过显式位姿变换进入世界空间；OCCT 在同一次实体修订中计算 B-Rep、网格与完整质量/惯量属性。
  2. 可编辑存档 `genesis.work` 仅保存继续编辑所需的设计真值、显式单位、发号历史与 SHA-256 完整性指纹，绝不写入缓存网格、快照或过期授权；保存采用同目录临时文件 + 落盘刷写 + Win32 原子替换，离线重开强制由 OCCT 从零重建实体并刷新 `session_id`。

---

## ADR-019

### 统一多零件世界模型、永久发号与同版 BOM 分组展示

- **状态**：2026-12-18 采纳，持续生效。
- **决策**：
  1. 世界视图统一以不可变 `CompiledPart` 列表表达空台、单件与多零件装配；未改动零件跨修订安全复用已编译实体与 `geometry_key`。
  2. `issued_part_ids` 与 `issued_connection_ids` 单调持久化并受 SHA-256 指纹校验，删除、撤销或跨进程重开后绝不复用历史 ID。
  3. 同版装配 BOM 严格分列 **加工件** 与 **标准件** 两组，保留采购总成/内部件等原类别，缺项显式标“待确认”（未知数量不按 0 累加），示例数据单列单计。

---

## ADR-020

### 通用平面连接拓扑、无量纲雅可比秩诊断与固定步长隐式 HHT

- **状态**：2026-12-18 采纳，持续生效（Stage 2 扩展 3D 关节与接触时按新 ADR 演进）。
- **决策**：
  1. 连接采用零件局部锚点与永久编号；提交前经 Eigen `JacobiSVD` / `ColPivHouseholderQR` 检测秩、冗余约束与冲突连接，并经迭代 Tarjan 算法诊断连通性与闭环，拒绝过约束或奇异退化构型。
  2. 零件改形破坏既有连接几何时，显式将受影响连接标为 `invalid` 并阻断试算，严禁静默错绑或自动吸附篡改。
  3. 平面多体采用无冗余平面约束分解 + 固定步长隐式 HHT（`alpha = -0.05`）+ 精确 `t=0` DAE 初始化 + `CheckedQRMulti` 线性残差复核，保持二阶收敛与确定性。

---

## ADR-021

### 有限转矩动力、刚性粘性阻尼加载器、能量收支核算与七态结论

- **状态**：2026-12-19 采纳，持续生效。
- **决策**：
  1. 规避 Chrono 10.0 `ChLinkRSDA` 大转角回绕与缺少阻尼雅可比的问题，通过 `ChLoadCustom` / `ChLoadCustomMultiple` 实现严格满足牛顿第三定律的旋转副转矩与粘性阻尼加载器，提供解析刚性阻尼雅可比；定时断能仅将外力矩归零并在断能点分段计功，绝不冻结运动或强行驱动输出角度。
  2. 每次求解直接从原始快照独立复算 $W_{\text{in}}$、$W_{\text{load}}$、$\Delta T$、$\Delta U$ 与能量残差 $R_E$，并经半步对照校验；评价结论严格分列 `passed`、`insufficient_power`、`target_not_met`、`tolerance_exceeded`、`computation_failed`、`not_checked` 与 `cancelled`。
  3. `genesis.work` 升级至 v4（显式声明力矩/阻尼/时间单位），完整向后兼容读取 v1–v3。

---

## ADR-023

### 单栈化深度精简、废除重审计阶段锁与转向四阶段整体完成度

- **状态**：2026-12-25 经项目负责人确认并落地（Part I 执行完成）。
- **背景**：
  - 仓库实测占用 **67.56 GiB**，其中 95% 为历史 M2.2 归档回执、34+ 个废弃构建/复核目录（含 772 个 pytest NTFS 符号链接）、已停用旧 Python/Tauri 工作台及依赖死缓存；
  - 跟踪源码中停用的旧工作台与离线复验/实窗回放脚本合计占近 70%，且 `AGENTS.md`、`tests/test_architecture_gates.py` 与 CI 硬编码了 8 阶段串行签署锁、0 余量行数棘轮和繁重的离线隔离复测流程，严重挤占产品核心能力研发精力。
- **决策**：
  1. **不可变归档兜底后彻底移除旧工作台**：在移除前于当前 `main`（含 2026-12-25 M3 交互修复）与 `ai-01`（`3b21333`）分别建立本地不可变 Tag `archive/legacy-workbench-20261225` 与 `archive/ai-01-3b21333`，移除 `build/ai-01/wt` 工作树与 `ai-01` 分支；随后从 `main` 原子删除 `packages/engine/`、`apps/desktop/`、`native/asm_kernel/`、旧打包脚本与 18 个旧测试（明确保留 `tests/fixtures/festo_eadp_assembly.step` 作为 Stage 1 原生 OCCT STEP 导入黄金测试件），同步精简 `pyproject.toml`、`.venv`、`.github/workflows/ci-gates.yml` 与 `scripts/check_env.py`。
  2. **彻底清理本机废弃磁盘产物**：永久删除 `build/verification/`、所有历史 `build/m*` / `build/verify-*` / `build/ai-01*` / `build/asm_kernel` 目录（安全剥离全部 NTFS ReparsePoint，绝不沿链接穿透）及 `check-extraction` / `download-check` 死缓存；严格保护现役 `build/world/`、`build/world_viewer/`（含用户作品 `works/` 与 `sessions/`）、`build/world-deps/`（保留 `occt.conda` 与 `nlohmann.conda`）与 `build/viewer-deps/`。
  3. **废除阶段签署锁与离线反复测，收敛测试与文档**：
     - 删除全部离线复验/训练脚本（7 份）、实窗回放与 M2.1/M2.2 隔离测试（29 份）、实窗自动化 `tests/harness/`、未使用旧用例及 `world_comparison_contract`，将 `test_m26_headless.py` 依赖的纯物理数学参照抽离至 `tests/physics_reference.py`；
     - `tests/test_architecture_gates.py` 精简为 5 项高价值快门禁（零 GPLv3、HUD 中文字形预热、Win32 `VK_PACKET`/关窗/禁用 `MessageBoxA`、CMake `/W4 /permissive-`、`check_env.py` 纯 JSON 自检），废除阶段签署锁与源码行数棘轮；
     - 文档从 26 份收敛为 `AGENTS.md` + 3 份活文档（`docs/ARCHITECTURE.md`、`docs/ROADMAP.md`、`docs/DECISIONS.md`）。
  4. **`comparison` / `assist` 两步拆除策略**：鉴于 `apps/world_viewer` 当前仍链接 `world.dll` 中的 `ComparisonSession`，本轮立即清除所有比较测试、脚本与 `world_comparison_contract`，同时冻结 `native/world/src/comparison.cpp` 与 `apps/world_viewer` 旧接线不动；待 Stage 3 现代 UI 替换手写 HUD 时一次性彻底移除，避免抛弃型修改与断链。
  5. **研发重心全面转向产品整体完成度**：按 [`docs/ROADMAP.md`](ROADMAP.md) 依次推进 **Stage 1（CAD I/O 与 3D 建形）→ Stage 2（Chrono 接触摩擦与新关节）→ Stage 3（现代 UI 与拆旧 HUD）→ Stage 4（传感器/控制/多零件 AI）**。
- **代价与回溯**：本机 `build/verification/` 历史回执不可恢复；全部已移除的旧工作台源码、历史文档、测试脚本与 `ai-01` 分支代码均可通过 `archive/legacy-workbench-20261225` 与 `archive/ai-01-3b21333` 100% 完整检出。

---

## ADR-024

### Stage 1 真实 CAD 互通（STEP / glTF / STL）、3D 解析建形特征、6-DOF 位姿与 `genesis.work` v5

- **状态**：2026-12-25 落地并经全量无窗回归与原生客户端构建验证。
- **背景**：
  - 精简后的 Genesis 仅支持平面 XY 直边多边形拉伸与固定/旋转副，尚无法导入外部工业 CAD 装配、导出标准交换格式，也未开放通孔/盲孔、圆弧/槽、圆角/倒角、自定义工作平面与 6-DOF 3D 位姿。
  - 核查本机 OCCT 7.9.3 SDK 后发现 `TKDESTEP`、`TKXCAF`、`TKDEGLTF`、`TKDESTL`、`TKRWMesh` 与 `TKFillet` 均已就位，其中 `TKXCAF`/`TKDESTEP` 传递依赖 `TKService.dll` → `FreeImage.dll` + `freetype.dll`。
- **决策**：
  1. **零 GPLv3 传递运行时依赖固化**：在 `scripts/build_world.ps1` 中以 SHA-256 固化拉取 17 个极小（合计 ~7.7 MB）的 conda-forge Windows 运行时 DLL 包（`FreeImage` 选用 FIPL-1.0、`FreeType` 选用 FTL、`LibRaw` 保持 LGPL-2.1 动态链接、其余为 MIT/BSD/Apache-2.0/Zlib/0BSD），并在 `native/world/CMakeLists.txt` 与 `apps/world_viewer/CMakeLists.txt` 完整部署全部 50 个 OCCT 及运行时 DLL（动态链接边界经 `dumpbin /dependents` 核验）。
  2. **确定性 OCCT CAD I/O（`world::cad_io`）**：
     - `import_step_file` 经 `STEPCAFControl_Reader` + `XCAFDoc_DocumentTool` 归一化单位至 `mm`，剥离局部位置后单次烘焙变换（避免 `BRepBuilderAPI_Transform` 双重变换陷阱），保留零件真实 UTF-8 名称、校验 `BRepCheck_Analyzer` 并以无损 RFC 4648 Base64 OCCT ASCII B-Rep（`brep_data`）存储；未指派材料/分类的导入零件在 BOM 中显式标为“待确认”；
     - `export_step_file` 经 `STEPCAFControl_Writer` 写出保留层级与零件名的 STEP AP242；`export_gltf_file` 经 `RWGltf_CafWriter` 以米制单位写出 glTF 2.0（`.glb`/`.gltf`）；`export_stl_file` 经 `StlAPI_Writer` 写出二进制/ASCII STL，全部采用原子写盘并静默 OCCT stdout 杂讯以保障 CLI 纯 JSON 输出。
  3. **真实解析 OCCT 3D 建形、特征与 6-DOF 位姿**：
     - 扩展 `Part` 支持解析曲线外轮廓（`profile`: `circle` / `slot` / 混合直线+三点圆弧 `sketch`）、顺序 `features` 管线（通孔/盲孔 `hole`、槽切 `slot_cut`、多边形盲腔 `pocket`、`TKFillet` 边圆角 `fillet` 与边倒角 `chamfer`）、自定义工作平面（`workplane`: `xy`/`xz`/`yz` 或任意正交基）及完整 6-DOF 3D 位姿（`rotation_xyz_deg` 外旋 $R_z R_y R_x$）；
     - 严格守住红线 2：在 Stage 2 解除平面 Chrono 约束前，对任意存在非平面 3D 倾角或倾斜工作平面的零件，平面动力学求解入口显式报错拒绝，严禁静默压扁为 2D 平面误算。
  4. **`genesis.work` v5 向后兼容升级**：仅当作品包含 Stage 1 字段（`brep_data`/`profile`/`features`/`workplane`/3D `rotation_xyz_deg`）时写为 v5，旧设计继续写出 v1–v4；读取器完整兼容 v1–v5 并保留全量 SHA-256 指纹与从零 OCCT 重建。
  5. **客户端直达交互**：在 `Genesis.exe` 中新增 `Ctrl+I` 导入 STEP（单次原子撤销事务 `History::add_parts`）、`Ctrl+E` 导出 STEP/glTF/STL、曲面平滑法向着色，以及零件编辑模式（`G`）内的 Z 高度 / RX-RY 倾角与 `+打孔` / `+圆角` / `+倒角` / `撤特征` 编辑入口。

### ADR-025
- **标题**：Part II Stage 2 —— 真实三维多体物理：Bullet 双精度接触/库仑摩擦、五类运动副、弹簧/传动耦合、速度-转矩包络与 `genesis.work` v6
- **状态**：已实施（2026-12-25）
- **背景**：Stage 1 完成 CAD 互通与 3D 建形后，动力学层仍受限于 `SparseQR + HHT` 平面 XY 刚体（每件锁出面 3 DOF），无法模拟撞击碰撞、干摩擦夹持/推料、直线滑台、行程硬限位、弹性储能、齿轮/同步带/丝杠传动或真实 3D 自由运动。
- **决策**：
  1. **保留既有平面路径，独立引入三维多体引擎（`native/world/src/dynamics_3d.cpp`）**：
     - 既有纯平面 `fixed`/`revolute` 装配仍走 `release_assembly`（`SparseQR + HHT` + 平面锁），零回归风险；
     - 凡启用 `design.mode == "3d"`、碰撞接触（`contacts`）、新运动副（`prismatic`/`cylindrical`/`spherical`）、行程限位（`limits_mm`/`limits_deg`）、弹簧（`springs`）、传动耦合（`couplings`）、多路驱动/负载、线性推力/阻尼、电机速度-转矩曲线或非默认求解器的装配，自动派发至完整 6-DOF 无平面锁的 `release_assembly_3d`。
  2. **双精度 Bullet 碰撞与双接触框架（NSC + SMC）**：
     - 在 `scripts/build_world.ps1` 中以 `-DCH_USE_BULLET_DOUBLE=ON`（`BT_USE_DOUBLE_PRECISION`）编译 `Chrono_core.dll`，保障毫米级接触精度；
     - 按需切换 `ChSystemNSC`（光滑无接触/限位用 `CheckedQR3D + HHT`；接触或硬限位自动切 `ChSolverBB` 或显式选 `ChSolverPSOR` + `EULER_IMPLICIT_LINEARIZED`）与 `ChSystemSMC`（`chrono_smc` Hooke 罚函数接触，`YoungModulus = 2e9 Pa`），并在报告中诚实记录实际 `solver_used`；
     - 遵守 Chrono Schur 补 VI 求解器约束：仅在 `HHT + SparseQR` 路径下向载荷单元注入刚性雅可比（`IsStiff() == true`），在 `ChSolverBB`/`ChSolverPSOR`/`SMC` 路径下保持显式载荷（`IsStiff() == false`），使双边运动副、单边接触、干摩擦与阻尼无缝共存；
     - 从 OCCT 确定性几何派生碰撞体（纯矩形自动用精确 OBB `ChCollisionShapeBox`，纯圆自动用精确 `ChCollisionShapeCylinder`，凸轮廓用 `ChCollisionShapeConvexHull`，凹/带孔/导入件用 `ChCollisionShapeTriangleMesh`，并支持显式指定 `box`/`cylinder`/`convex_hull`/`mesh`/`none`），强制要求 `contact_material.source` 来源溯源，并经 `ChCollisionSystem::NarrowphaseCallback` 自动屏蔽直接共副零件对间的虚假自锁。
  3. **五类空间运动副、行程限位、弹性元件、机械传动与正向电机包络**：
     - 统一支持 `fixed`、`revolute`、`prismatic`、`cylindrical`、`spherical` 五类运动副（3D 单位轴向 + `LimitZ`/`LimitRz` 行程硬限位）及对应 6-DOF 空间拓扑雅可比秩诊断；
     - 支持线性弹簧阻尼（`ChLinkTSDA`）与无 $\pm\pi$ 跳变展开角扭转弹簧阻尼（自定义牛顿第三定律 `TorsionalSpringLoad3D`），实时计入弹性势能与能量收支审计；
     - 通过 `ChShaft`（微惯量 `1e-12`）+ `ChShaftBodyRotation`/`ChShaftBodyTranslation`（浮动副经 `ChShaftsPlanetary` 差分）+ `ChShaftsGear` 实现 `gear`、`belt`（开口/交叉）与 `screw`（丝杠导程 `lead_mm_per_rev`）精确功率守恒传动耦合；
     - 扩展正向动力学驱动与负载支持线性推力 `force_n`、线性粘性阻尼 `damping_n_s_per_m`、直流线性包络（`stall_torque_nm` + `no_load_rpm`）与分段 `torque_curve`，严守红线 2 拒绝一切强制转速/角度/位置运动副字段。
  4. **诚实轨迹审计与 `genesis.work` v6 存档**：
     - 新增 `check_assembly_trajectory_stage2`：光滑 3D 运行执行完整 3D 半步收敛校核（3D 质心差与四元数测地角差）及能量守恒校验；含单边接触/硬限位的非光滑 VI/SMC 运行显式标明 `energy_mode = "dissipative_contact_or_limit"`，独立核验固定机架漂移、五类空间运动副残差、行程限位越界与最大接触穿透深度，绝不伪造保守能量或未检通过；
     - 仅当作品使用 Stage 2 物理特性时写出 `genesis.work` v6（单位表补充 `force: "N"` 与 `linear_damping: "N*s/m"`），读档严格校验 v6 版本纪律并拒绝未知 v7；
     - `Genesis.exe` 连接面板接入 `移动副`、`圆柱副`、`球铰` 创建/编辑与 X/Y/Z 轴向切换，并更新 `hud.cpp` 字形预热覆盖全部新增中文字符。

### ADR-026
- **标题**：Part II Stage 3 —— 现代 CAD/CAE 工作区 UI（MIT Dear ImGui Docking + ImPlot on Wicked DX12）、3D Gizmo、实时遥测曲线与彻底拆除旧 HUD / `comparison` / `assist`
- **状态**：已实施（2026-12-25）
- **背景**：Stage 1–2 已补齐 OCCT CAD 互通、3D 特征与 Chrono 双精度三维多体物理，但 `Genesis.exe` 仍依赖 4,300+ 行手写 Wicked 文本 HUD 与 15+ 快捷键盲记，缺少可视化属性检视器、3D 平移/旋转 Gizmo 与实时物理曲线，且按 ADR-023 冻结的 `native/world/src/comparison.cpp` 与 `apps/world_viewer` 旧单件 `comparison`/`assist` 代码仍未清除。
- **架构选型核验（Wicked `wi::gui` vs MIT `Dear ImGui + ImPlot`）**：
  - 核验 `build/viewer-deps/wicked/`（Wicked 0.72.156）：`wi::gui` 仅提供基础平面按钮/滑块/文本输入，无 Docking 停靠布局、无数据表格、无 3D Gizmo 绘制原语、无实时曲线组件；且 `GraphicsDevice_DX12` 为 `final` 类、内部 `device`/`GetCommandList` 为 `protected`，`scripts/build_viewer.ps1` 强制 `git diff --quiet HEAD` 禁止魔改 Wicked 源码；
  - 选定 **MIT `Dear ImGui v1.91.9-docking` + MIT `ImPlot v0.16`**，在 `apps/world_viewer/imgui_backend.{hpp,cpp}` 中**完全基于 Wicked Engine 公开的 `wi::graphics::GraphicsDevice` API**（`CreateShader`/`CreatePipelineState`/`CreateTexture`/`CreateSampler`/`AllocateGPU`/`BindDynamicConstantBuffer`/`DrawIndexed`）和 2 个 HLSL6 着色器（`imgui_vs.hlsl`/`imgui_ps.hlsl`，使用 `-rootsig-define WICKED_ENGINE_DEFAULT_ROOTSIGNATURE` 由 Windows SDK `dxc.exe` 编译）完成渲染集成，实现**零 Wicked 源码改动、零 GPLv3 依赖、原生 Win32 中文 IME、高 DPI 锐利 TrueType 中文字体（`GetGlyphRangesChineseFull()`）、全局 Docking 停靠与实时硬件加速曲线图**。
- **决策**：
  1. **产品化 CAD/CAE 工程工作区（`apps/world_viewer/ui_workspace.cpp`、`ui_gizmo.cpp`、`ui_plots.cpp`）**：
     - 全局透明中心 `ImGuiDockSpace`（`PassthruCentralNode`）叠加于实时 DX12 3D 视口之上，并自动构建默认停靠布局（顶部菜单与快捷工具栏、左侧装配大纲与同版 BOM、右侧三合一属性检视器、底部实时遥测与物理诊断）；
     - 顶部菜单与工具栏直达：新建/打开/保存/导入 STEP/导出 CAD、一键生成方块/圆柱/腰槽参数件、2D 草图、撤销/重做、3D Gizmo 模式（平移 `W` / 旋转 `R` / 关 `Q`）、仿真运行控制（`F5`/`F6`/`F7`/`F9`）与 `3D/平面`、`碰撞开关` 一键切换；
     - 左侧停靠窗提供 **装配大纲树**（零件/机架/五类连接副/动力弹簧传动）与 **同版 BOM 表格**（严守 `AGENTS.md` 硬红线 5：加工件与标准件分组、名称/编号/计划用量/实例数、分列种数与件数、缺项标“待确认”绝不按 0 求和、示例单列单计）；
     - 右侧 **属性检视器** 完整打通：零件属性（名称/编号/BOM 分类、只读 OCCT 质量/质心/惯量、6-DOF 位姿、厚度/密度与材料预设、Stage 1 `+打孔/+槽切/+圆角/+倒角/撤特征`、Stage 2 碰撞代理形状与接触材料）、五类 3D 连接副与行程限位创建/删除、Stage 2 主驱动（恒转矩/推力/直流电机特性）/阻尼负载/线性与扭转弹簧/齿轮·皮带·丝杠耦合/Chrono 求解器与重力步长设置——**全部经 `world::History`（含新增 `History::prepare_set_assembly_physics` / `set_assembly_physics`）原子提交，100% 支持 `Ctrl+Z`/`Ctrl+Y` 撤销重做**；
     - 3D 视口提供交互式 **3D 平移/旋转 Gizmo**（支持 `Shift` 1 mm / 5° 吸附、机架锁定保护，释放后经 `History` 原子提交）；
     - 底部停靠窗通过 `ImPlot` 实时绘制 **速度/转矩或推力**、**功率与能量收支审计（动能/势能/弹性能/输入功/负载耗散/残差）**、**碰撞接触点数与最大穿透深度** 三组曲线及诚实诊断栏（无锁读取 `AssemblyTrial` 已提交快照，不干扰 Chrono 步进）；
     - 移除旧 `ImmAssociateContext(h, nullptr)` 禁用逻辑，使 ImGui 输入框恢复完整原生 Windows 中文 IME 输入，并在物理客户区像素下使用 `ScaleAllSizes(dpi_scale)` 保持高 DPI 1:1 鼠标命中与锐利文字。
  2. **彻底删除旧 HUD 与冻结的 `comparison` / `assist` 子系统**：
     - 永久删除 `native/world/include/comparison.hpp`、`native/world/src/comparison.cpp` 及 `History` 中的旧单件比较接口（保留核心隔离试算机制，面向多零件的对照/AI 辅助归属 Stage 4）；
     - 永久删除 `apps/world_viewer/` 下全部 17 个旧手写 HUD、`comparison`、`assist` 与 `pivot_layout` 文件（保留 `bom_layout.hpp` 与 `sketch_assist.hpp` 纯数学/BOM 工具）；
     - 同步升级 `tests/test_architecture_gates.py` 门禁 2/3，持续校验旧文件清零、全中文 TrueType 字库加载、BOM 红线 5 标识、原生 Win32 IME 未被禁用及 ImGui 生命周期安全关闭。

### ADR-027
- **标题**：Part II Stage 4 —— 快照驱动传感器、确定性固定周期软 PLC、`genesis.work` v7 与多零件 AI 辅助设计（含 WinHTTP + DPAPI 加密与隔离对照）
- **状态**：已实施（2026-12-26）
- **背景**：Stage 1–3 已建成完整的 OCCT CAD 互通、Chrono 双精度 3D 多体接触/摩擦/五类运动副引擎及 Dear ImGui + ImPlot 现代工作区。为覆盖工业自动化工位级验证，需要补齐基于已提交物理快照的传感采样、确定性软 PLC 时序控制，以及遵循“模型只排建议与语义、OCCT/Chrono 实算验证、人确认后原子提交”红线的多零件 AI 辅助设计。
- **决策**：
  1. **快照驱动传感器与固定周期零阶保持（ZOH）软 PLC（`native/world/src/automation.cpp`、`dynamics_3d.cpp`、`trajectory.cpp`）**：
     - 接入四类物理传感器（`joint_position`、`limit_switch` 含滞回 `hysteresis`、`proximity` 3D 距离感应、`force_torque` 关节力/力矩与 Bullet 实测接触法向力），严格仅在每步 `DoStepDynamics(dt)` 完成后从已提交 Chrono 状态采样，绝不读取视口插值；
     - 软 PLC 严格按整数微秒扫描周期 `scan_period_us`（须为 `simulation.step_us` 的正整数倍，否则显式报错拒绝）运行，扫描周期间执行器命令严格保持零阶保持（ZOH）；
     - 严守红线 2：PLC 输出字段仅允许控制已配置有限力/转矩驱动的 `enabled`、`direction`（±1）与 `scale`（`[0, 1]`），解析器显式拒绝一切强制位置/速度/角度字段；
     - 实测跑通真实 3D Bullet 摩擦“检测（`DETECT`）→ 夹持（`CLAMP`）→ 移栽（`TRANSFER`）→ 制动（`BRAKE`）→ 释放（`RELEASE`）→ 完成（`DONE`）”多工位基准，并同步通过低摩擦阴性对照证明工件完全依靠物理摩擦力搬运而非伪造运动副。
  2. **`genesis.work` v7 向后兼容存档**：
     - 仅当装配包含 `sensors` 或 `controller` 时写出 `format_version = 7`，旧作品继续写出 v1–v6；读取器完整兼容 v1–v7、严守指纹完整性校验并拒绝未知 v8+。
  3. **多零件 AI 辅助诊断、隔离副本 Chrono 对照与原生 WinHTTP/DPAPI 加密**：
     - 在 `native/world/include/ai_advisor.hpp`、`src/ai_advisor.cpp` 新增 `analyze_assembly_diagnostics` 与 `evaluate_assembly_candidates_isolated`（并开放 CLI `--analyze-assembly` / `--compare-candidates`）：所有候选补丁均在全新隔离的 `world::History` 沙盒中经 OCCT/Chrono 实算验证，绝不污染活动设计；仅当 Chrono 实算通过（`verified_by_chrono == true && outcome == "passed"`）时才可列入推荐，非法补丁诚实标为 `patch_rejected`；
     - 从不可变归档 `archive/ai-01-3b21333` 选择性复用原生 C++ `ai_config`/`ai_secret`/`ai_provider`/`ai_http`（Windows Credential Manager + DPAPI 加密存储、Canonical 端点绑定、敏感信息脱敏、WinHTTP TLS 传输，零明文密钥落盘、零 GPLv3 依赖）；
     - 在 `apps/world_viewer/ui_stage4.{hpp,cpp}` 接入右侧 `自动化·PLC` 与 `AI 辅助·对照` 两个现代 ImGui 选项卡，底部状态栏实时展示 PLC 步序与传感器 LED，任何候选方案均需人工点击确认后经 `History::set_assembly_physics` 原子提交并支持 `Ctrl+Z` 撤销。


## ADR-028

### 编辑保真、双系数摩擦及试算验收

- 装配事务复制完整状态后提交所需变更，集中同步装配结构字段。被控制逻辑引用的对象在解除或重新绑定前不得删除。失败的事务不修改设计、发号历史或撤销栈。
- Bullet 接触从材料分别合成静、动摩擦系数，取两表面各系数的较小值。接触点切向相对速度超过转换阈值时采用动摩擦。NSC 与 SMC 阈值分别为 5 和 1 mm/s。SMC 使用 Chrono 的 Hooke 罚函数和低速切向阻尼，静止保持容许验收范围内的微量蠕动。
- SMC 以接触刚度与最小接触质量估计内部步长上限，保留用户指定的输出时间与 PLC 扫描时钟。报告内部子步和最大穿透。当超过子步预算或出现无法解释的机械能增长时，试算不得通过。试算未做接触耗散的精确能量闭合。
- 只有未指定的公差可以使用求解路径默认值。光滑三维和接触路径都从快照读取主驱动、负载和总做功。候选对照复用目标和公差，维持总时长及重力，结果须和当前实验、修订一致方可应用。
- `genesis.work` v8 保存已有装配目标及可选限值，并校验条件指纹。无目标且可由旧版表示的作品仍按旧版写出，读取接受 v1–v8。搬运工件到位是回归条件，产品目标字段继续采用既有类型。

## ADR-029

### DX12 客户端随包中文字体回退

- 桌面端优先加载 Windows 中文字体，缺失或无法构建所需字形时加载随包的 Noto Sans CJK SC Regular 2.004。两种来源复用 ImGui 完整中文范围和 PLC 转移箭头 U+2192。字体图集构建后核验中文与箭头字形，失败时给出启动错误。
- 桌面构建从固定上游提交取得原版 OTF 和 SIL OFL 1.1 许可证，分别校验 SHA-256。CMake 将原版字体和许可证纳入桌面运行包，启动时核对字体文件。字体安装与系统设置由 Windows 管理，客户端从本地运行包直接读字形。[Noto Sans CJK 2.004 上游版本](https://github.com/notofonts/noto-cjk/releases/tag/Sans2.004) · [原始许可证](https://github.com/notofonts/noto-cjk/blob/523d033d6cb47f4a80c58a35753646f5c3608a78/LICENSE)
- 实窗验证可用 `--test-no-system-cjk-font` 配合 `--out` 跳过系统候选，`ready.font_source` 记录实际字体来源。

## ADR-030

### DX12 装配名称与视口标注的显示和拾取

- 装配大纲和选中零件标注共用当前修订的 BOM。选中状态按零件或运动副 ID 关联，显示文本单独测量、换行和绘制，名称中的 `##` 保留原义。窄栏 BOM 在同一行内分行列出名称、编号、计划用量及实例数，分组和计数规则沿用 ADR-019。
- 运动副锚点按 A 端零件当前渲染变换投影。文字框在中央停靠区内避开锚点、变换手柄和其他文字框，命中区域沿用实际绘制框。选中标注只更新界面选择。控制绑定仍使用锚点坐标，布局和拾取均不改变设计、求解与历史。
- 视口空间不足时，优先为选中的运动副安排完整标注。无法完整放下的文字框不绘制，侧栏仍可换行并纵向滚动查看全名。
