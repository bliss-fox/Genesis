# AGENTS.md — 装配引擎客户端跨会话开发契约与防跑偏铁律

> 本文件是 Genesis 主仓的**强制开发规约**，适用于人和所有开发 Agent。原开发机的 `E:\assembly-engine-client` 是 `E:\Genesis` 的兼容连接。换机后以 `git rev-parse --show-toplevel` 确认主仓根目录，文中相对路径从该目录起算。修改代码前必须先阅读本文件、[架构与状态](docs/ARCHITECTURE.md)和[决策录](docs/DECISIONS.md)。

## 0. 新会话、换 Agent 与换机

**接手不依赖旧聊天。** 打开仓库后先运行 `git status -sb`、`git log -5 --oneline`、`git rev-parse HEAD origin/main`，联网时用 `git ls-remote origin refs/heads/main` 确认远端。区分本地改动、本地提交、远端提交和受测版本。若有差异，先查明影响并保护现场，禁止为对齐版本覆盖工作区。

1. 读[项目愿景](docs/PROJECT_VISION.md)和[总体蓝图](docs/WORLD_ENGINE.md)，明确创作者要亲手完成什么。
2. 读[长期记忆](docs/PROJECT_MEMORY.md)、决策录和架构矩阵，核对决定的适用范围、被替代的部分和留下的风险。新电脑按[迁移说明](docs/PROJECT_MEMORY.md#move)恢复环境与有权访问的材料。
3. 读[当前交接](docs/CURRENT_HANDOFF.md)，对照[阶段放行表](docs/ARCHITECTURE.md#genesis-release)、[开发规划](docs/GENESIS_ROADMAP.md)、当期工单和前置签署。交接页只指路，不能覆盖放行表、替代证据或扩大授权。若过期，按 Git 差异与原记录校正，未核实的结论保留为待确认。
4. 首次接手用几句话说明长期目标、当前阶段、已证实和未验的边界、应避免的旧问题、下一项可亲手操作的成果及停点。在用户授权和阶段范围内继续，无需为复述另设审批。旧会话的桌面操作、录制和数据外发许可不随文档转移。

**换手前由当前写入者维护。** 阶段变化、独立退回或通过、移交未完工作、换机前，按[交接格式](docs/CURRENT_HANDOFF.md#update)更新当前页。随相关变更一并提交，保留原始验收记录。影响后续取舍的经验按[记忆规则](docs/PROJECT_MEMORY.md#record)补入，架构变更仍先记 ADR 和状态矩阵。只有负责人确认改变长期目标时才改愿景。日常进度不逐条写入长期记忆。

---

## 1. 单一真值源（Single Source of Truth）

- **架构基线与真实达成状态**：`docs/ARCHITECTURE.md`
- **Genesis 近期最高目标**是 M3，由创作者本人从空台造出第一台未经预设、能带载运转的机械。按 [ADR-017](docs/DECISIONS.md#adr-017)、[总体蓝图](docs/WORLD_ENGINE.md)、[开发规划](docs/GENESIS_ROADMAP.md)及[阶段放行表](docs/ARCHITECTURE.md#genesis-release)领取工作。M2.2-AI 第一阶段六个出口独立交接后，依次做基础造形与存档、多零件、自由连接、动力与负载、首台机械。M3 通过后恢复完整 A01–A10。[ADR-015](docs/DECISIONS.md#adr-015) 仅授权原基版进入 M2.2-AI。保留 D12、D14 未验，不重开补测，不触发清理。体验、开发自验和文档检查均不能代签。
- **偏离初版蓝图的所有架构变更决策**：`docs/DECISIONS.md`（ADR）
- **自动化防跑偏红线门禁**：`tests/test_architecture_gates.py`
- **外部只读参考库**：`E:\project`（**严格只读，禁止写入、修改或提交任何变更**）
- **装配展示**按同版 BOM 分列加工件和标准件，逐项显示名称、编号、计划用量和所选装配实例数，分别汇总种数和件数。采购总成、内部件等保留原类别，缺项标“待确认”，示例单列单计。见 [ADR-019](docs/DECISIONS.md#adr-019)。

---

## 2. 不可妥协的工程红线（Hard Invariants）

1. **严禁“未检即通过”的虚假真值**
   - 工程验真账单（`verification_bill.py`）在必需检查未执行或已过期（stale）时，**绝不可**输出 `overall_passed: true`；必须显式区分 `overall_status: "passed" | "incomplete" | "failed"` 并记录未检项。
   - 轴向插装走廊检查（`l3_corridor`）必须纳入账单结构，失败即整单 `failed`。

2. **严禁对不支持的物理/运动工况静默误算**
   - 任何求解器收到当前模型不支持的输入（如将旋转副 `revolute` 设为驱动送入仅支持平移丝杠的 L4-A 求解路径），必须**显式抛出带诊断信息的异常**或走对应真实的旋转力学方程，严禁静默套用错误公式输出结果。

3. **严禁把演示场景假设硬编码进通用内核**
   - L3 螺纹/过盈白名单不得强制绑定 `source.kind == "standard_fastener"`，必须支持真实外部导入的 `STEP` 标准件。
   - L4-A → L4-B 弹性偏差注入必须按目标 `Port` 的真实三维世界旋转矩阵投影到局部端面坐标系，严禁硬编码丢弃 `dx` 或假设单一朝向。
   - `StockBridgeOp` 必须按两个目标 `Port` 的真实带符号矢量方向生成几何，严禁 `abs(dot)` 强行向 `+z` 拉伸。

4. **严禁“假桥接 / 假能力声明”（诚实度铁律）**
   - 严禁仅修改 `backend_name` 字符串而不实际委托计算；严禁写了 C++ 绑定（如 `ShmWriter`）却只在单测调用而生产路径从未启用。
   - 环境体检脚本（`scripts/check_env.py`）声称某项 `*_ready: true` 时，必须确保对应构建脚本的前置 CLI 工具真实可执行。
   - 打包脚本（`scripts/build_native.ps1`）若未内嵌裁剪 Python 运行时，不得宣称产出了零配置绿色安装包。

5. **AI 与精确几何的绝对分工红线**
   - 所有几何尺寸（孔径、轴径、节距、平面法向、深度、质量与惯量）必须 **100% 由 OCCT 确定性算法 + `Decimal`/`Fraction` 提取与计算**，严禁模型猜测或插值数值尺寸；规则/AI 仅做工程语义标注与配对排序。

6. **商业闭源许可证零 GPLv3 传染红线**
   - 严禁引入任何 GPL-3.0 强传染依赖（如 `SolveSpace` / `libslvs`、`Dune3D`、GPL 版 Qt）。
   - `OCCT`（LGPL-2.1）与 `OndselSolver`（LGPL-2.1）必须保持动态链接边界。

---

## 3. 防跑偏工作流（Contract-First Vertical Slices）

1. **按完整交付目标组织工作**。Genesis 在主仓（原开发机为 `E:\Genesis`）的 `main` 上直接开发，同一时刻只安排一个写入者。先核对本地状态和 `origin/main`，保留用户未提交的改动。默认不建新工作树、克隆、备份分支或逐轮源码包。一个工单完成同一阶段内相关规则、全部受影响入口、反例、必要回归、文档和交付准备，按逻辑分次提交，一次交接。严格按放行表授权范围开工。开工前冻结创作目标、反例与停点。按[开发规划](docs/GENESIS_ROADMAP.md#machine)集中修复，复验限原题和直接影响。同类阻断再现须复审共用机制，无关优化后移。
   - 版本历史交给 Git 和 GitHub。检查暂存范围，只推送当前任务的代码、轻量测试与文档到既有 `origin/main`，核实远端提交。禁止强推、改写共享历史、上传密钥、私有录制或原始运行库。无关改动不得搭车提交。
   - **禁止在 E 盘根目录新建 Genesis 任务、备份、交付、验收或临时文件夹。** 本规则同时适用于开发者、独立验收者、AI 助手和脚本。工单写入主仓 `docs/`，临时导出、解包及测试副本使用系统临时目录下的任务子目录，交付前清理。需长期保留的本机回执只存一份，放在主仓 `build/verification/<受测提交>/`。旧报告中的盘根路径仅供读取，禁止照搬为输出路径。
   - **历史归档与验收分开。** 按 [ADR-017 管理补充](docs/DECISIONS.md#m22-archive-decision)和[归档清单](docs/GENESIS_ROADMAP.md#m22-cleanup)执行。负责人可在全项签署前另行授权归档。明确列出绝对路径，先保留唯一证据、复现工具与反例，核对 SHA-256、依赖、恢复和目录边界。仅清理已核准的旧副本和可重建缓存。缺证、变化、仍被依赖或归属不明则保留。禁止按前缀批删、沿链接递归、删除主仓与兼容连接或影响其他项目。验收结论不随归档变更。换机时按[历史索引](docs/M2_2_ARCHIVE.md)独立核对本机材料，禁止上传原始回执或私有材料。
2. **先立门禁再改代码（Red → Green）**：
   - 修复真值漏洞或新增架构能力前，先在 `tests/test_architecture_gates.py` 或对应模块测试中写出可自动验证的失败断言；
   - 改代码将门禁打绿，且确保全部存量测试通过。
3. **架构偏离必须写 ADR**：任何对原设计书的取舍、降级、替代或延后，**禁止静默绕过**；必须在 `docs/DECISIONS.md` 新增或更新 ADR，并同步更新 `docs/ARCHITECTURE.md` 中的状态矩阵。
4. **检查范围**。Genesis 阶段内的修复按影响执行，列出已沿用的证据、适用依据与新增覆盖，已通过的无关项目不重复跑。正式候选按原规程补齐同版检查，不能把定向结果写成全量通过。正式交付及其他工作台切片仍执行以下本地检查。
   - Python 后端：`.venv\Scripts\python.exe -m pytest`
   - 前端类型与协议：`cd apps/desktop && npx tsc --noEmit && npm test`（如脚本存在）
   - Rust 壳改动时：`cd apps/desktop/src-tauri && cargo check`
5. **诚实交付报告义务**：每个切片结束时必须明确列出三件事：
   - **已端到端验证的项**（附真实命令与结果）；
   - **仍属简化/暂态原型的项**（不夸大、不粉饰）；
   - **未覆盖的盲区**（例如是否用真实多零件外部 STEP 测过、是否拉起真实 Windows WebView2 GUI 测过）。
