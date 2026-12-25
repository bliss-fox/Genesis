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
| [ADR-023](#adr-023) | 单栈化深度精简、废除重审计阶段锁与四阶段完成度转型 | **最新生效（2026-12-25）** |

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
