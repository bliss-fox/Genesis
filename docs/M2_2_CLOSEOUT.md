# Genesis M2.2 收口工单｜交给 Gemini

2026-12-17 · [开发规划](GENESIS_ROADMAP.md) · [阶段放行表](ARCHITECTURE.md#genesis-release) · [工程契约](../AGENTS.md)

> **历史工单，停止派发。** A、B 已独立通过，C 原始裁决见[限定放行记录](M2_2_RELEASE.md)。下文保留当时指令与停点，不据此重开补测。当前任务见[手工比较与隔离](M2_2_AI.md#start)。

原任务为完成下方整批 A，交付后等待独立复验。本文件取代旧任务书中另建工作树、逐轮打包、禁止推送和仅按单个反例交接的安排。历史原件及其验收结论保持不变。

## 工作方式

- 只在 `E:\Genesis` 的 `main` 开发。`E:\assembly-engine-client` 是同一目录的连接。主线已合入第八轮 `df515ca` 与规划 `3cb4dd4`，从最新已同步的主线开始。不要切回旧提交，禁止多方同时写同一工作区。
- 开工先读工程契约、架构矩阵、决策录、[世界内核蓝图](WORLD_ENGINE.md)及本工单。核对 `git status -sb`、`git remote -v`、`git fetch origin main`、`git rev-parse HEAD origin/main` 和 `git merge-base --is-ancestor df515ca HEAD`。若落后且工作区干净，仅快进。遇分叉或未归属改动先查清，不重置、覆盖、强推或代提交。
- 当前目标是一次交付完整的审核修复、复现工具和正式验收准备。可以按职责拆成几个可回退的提交，整批完成后统一交接。每个修复先见精确红灯，随后验证转绿。共同底稿、同一入口同一目的只跑一次。缺证必须写明。
- 源码、最小合成用例及简明结果通过 GitHub `origin/main` 交接。禁止每轮在盘根创建开发树、全库 ZIP、Git bundle、补丁套件或整套历史证据副本。临时输入副本和解包验证放在系统临时目录。必要的新原始回执只留一份，放在被忽略的 `build/verification/<受测提交>/`，报告列出路径及摘要。正式候选包、唯一原始材料、私有真人记录按原规程保留。禁止上传私有证据、二进制依赖与密钥。

## A · 本次开发一次完成以下四项

### 1. 统一会话、设计和时序检查

从 `scripts/check_viewer.py` 的 `session_protocol`、`check_shutdown`、`check_authority` 和 `check_trial_chronology` 入手，核对 `audit_m22.py`、`replay_m22_runs.py` 和 `recheck_m21c.py` 的调用。协议分类、修订状态和按运行身份追踪的授权规则各维护一份。保留各入口独有的几何、源文件、报告、复算及摘要验证。检查完整关联关系，避免只修给出的字段值。用真实入口拒绝能通过简化构造路径的破损记录。

| 退回项 | 统一规则与首差 | 最少相邻边界 |
| --- | --- | --- |
| R8-1 启动状态 | 严格 M2.2 的 start 必须显式记录字符串 `design_state=hinged`。核对同一作品当前修订和设计档，状态随有效 ready、commit 变化。缺失和空台副本均在 #19 拒绝，报运行、修订、字段及预期实值 | 错型、无轴件、非法设计、错修订、合法新旧修订。不得默认补值或要求真实 M2.1 补写新协议字段 |
| R8-2 样例来源 | 同一会话 ready、每个 present 与各应有修订的 `design-rN.json` 必须声明一致的严格布尔 `sample_mode`。两旧入口须指出 R1 档案 false 与会话 true 冲突。保留主入口正确拒绝 | 缺失、整数替代布尔、字符串、首帧早于 ready、非法输入的正常诊断及旧协议。仅删除 #1 的 present.sample_mode 时，首差只能命中该字段，保留合法的 ready.delay_result_ms |
| R8-3 延迟下界 | 保留正延迟活动期不得直接结算的规则。按会话、身份、代次及 result_run 找到对应松手。普通归档必须满足 `result.wall_ms - release.wall_ms >= ready.delay_result_ms`。异常例在 #194 关联 #139 与 #7，给出 990 ms、900.4365 ms 及差额 89.5635 ms | 临界相等、略早、合法排队迟到、零延迟、焦点撤权、跨运行迟到、真实关窗清理。取消、未应用及以后才关窗均不得提前豁免 |

依据 `apps/world_viewer/main.cpp` 的 record、start、save_design_artifact、release、harvest、present 和 ready 写入路径，以及 `creation.cpp`、`client.hpp`、`trial.hpp`。延迟是 0–60000 的严格整数，按同源单调时间核对，不截断为整毫秒。仅允许有数值依据的舍入误差，不能设经验宽容区间。修正合成测试里 900 ms 延迟配数毫秒时间轴的假正例。

检查同一根因涉及的字段和状态转换，在本批内补齐已能实证的同类漏检与误拒。附一张“原生写入条件 → 共享校验 → 受影响入口 → 正反例”的覆盖表。不得为凑覆盖扩大到其他产品功能，遇到超范围问题另列依据。

### 2. 补齐真实精简目录依赖

核对 `scripts/recheck_m21c.py` 的 `suite --client` 所建 gate-root。原五文件清单缺 `exercise_viewer.py` 依赖的 `m22_target.py`。旧自验复制六件却只导入两个审核模块。补齐必要依赖，让生产复制和隔离检查复用同一份清单。对实际生成的精简目录核对文件名、摘要及依赖解析路径，缺件负例必须准确指出模块。隔离开发检出和 PYTHONPATH，使用静态依赖与受限路径解析，禁止启动窗口、gate、输入或捕获。只报告 D13 的依赖预检，不能签署 D13。

### 3. 建立可复用的定向复验入口

复用现有测试或增加轻量参数化入口。将共享底稿、单字段变异、应命中的诊断、正反账本断言放入版本控制，运行时从只读输入生成临时副本。输出逐案命令、退出、标准流、应用版本、实际模块路径与哈希、首差及账本。开发者和独立审核者可分别从干净输入重建，禁止把开发自验结果作为独立结论。只保存必要差量和复现方法，自动化原始材料不得提交给 GitHub。

本机只读证据根 `R = E:\G8i-49e11ad`。先读 `REPORT.md`、`RECHECK.md`、`identity.json`、`source.txt`、`extra/delta.json`、`extra/results.json`、`delay-change.json`、`extra/retired.json`、`gate.json` 和 `legacy.json`。在 `R` 下可找到第八轮独立 ZIP，摘要见阶段放行表。历史开发原包 `E:\G8-r8d14\Genesis-M2.2-df515ca85ee8-D14-Offline.zip` 的 SHA-256 为 `eea3bf91c23f4fd80a62627bd7ba587f9e00a7b330dcc542b6522e7312e03ff3`。核对 `compat/version.json` 和原客户端清单。`f2bf4bb3cc1a` 仅作兼容客户端，使用新审核工具。

P 为 `replay_m22_runs.py --roots`，V 为 `check_viewer.py`，L 为 `recheck_m21c.py audit`。命令参数见 `R\RECHECK.md`。只替换新工具、匹配的客户端、独立输入副本和输出目录，勿执行会写回原证据目录的旧驱动。

| 相对 R 的输入 | 修后实入口 | 必须得到的结果 |
| --- | --- | --- |
| `delivery/inputs/last-good` | P、V、L 各一次 | 全部通过，同一运行跨入口去重 |
| `extra/data/start-absent`、`extra/data/start-empty` | 两件各 P、V、L | 6 次拒绝，#19 |
| `extra/data/design-mode` | V、L | 2 次拒绝，R1 样例属性冲突 |
| `protocol/delay-990` | P | 拒绝，#194 关联 #139、#7 |

基本 12 次，3 正 9 负。主入口实际调用的来源校验有变时，补 1 次 design-mode 的 P 负检。另用 `audit_m22.audit_history(folder, allow_edits=True, strict_window=True)` 核对 `protocol/delay-900` 正检和 `delay-990` 的失败断言。合法原件保留 `cancelled` 与 `applied=false`。`extra/data/present-no-mode` 只需精准字段断言。调整协议分流才选匹配的 M2.1 旧件和防降级保护例。

异常 P 退出 1，`complete=false`，`first_mismatch` 命中真实矛盾，`required` 不丢，冲突 ID 只留在未验侧，其他已核项保留。V、L 异常非零且无完成凭证。缺依赖或摘要异常不能替代内容拒绝。完整包生成路径受影响才做最小生成验证，检查锁、实际加载位置、内容先于二级摘要拦截及最终封印。内置检查不得再单跑。

### 4. 把 B 的准备做完，停在正式执行前

- 以 `R\delivery\M22-EVIDENCE.csv` 的 14 项为底稿，生成一份轻量清单。逐项记录可沿用证据与限制、仍缺原件、补测触发条件、版本身份、所需环境、责任人和验收出口。按可共享会话和必须独立执行的场景分组，准备好正式候选的取证顺序。只做材料核对和环境依赖预检。
- 更正 225 份旧归档的覆盖口径。没有逐件留档则只引用独立确认的 hz60 一个会话、332 个事件、3 笔运行、两个旧入口，不补跑凑数。历史 487 项也不作为本版固定总量。
- 列出本次已跑、引用旧证、合成构造、未验和需授权项目。已通过的无关项目、旧矩阵、整套工程、性能、实窗、Live、WGC、真人试验均不在本批。不得改客户端、物理、模型、原 K、容差和放行门槛。

## 交付与放行

先审查 `git diff --cached`，按职责在主仓提交。完成定向验证后执行 `git push origin main`，用 `git ls-remote origin refs/heads/main` 核对远端和本地 HEAD 一致。报告代码起止提交、受测树、提交清单、结果索引、最小复验命令、未验项和证据路径。若远端已前进，先保全本地工作和核对分歧，禁止强推。

本批交付只代表开发自验完成。独立复验通过且正式交付已安排后，B 才可在同一干净候选上构建、冻结、补齐同版开发证据并封存。C 由独立验收者和未参与实现的真人进行，D12 先做关闭辅助的陌生题，D14 在干净目录复现。全部 D01–D14 同版通过才能登记 M2.2。M2.2-AI、M2.3 均不得提前启动。

## A 批次第九轮退回收口记录（开发自验，待独立复验）

- **第九轮独立结论保留**：`96fe9f4` 在第九轮独立复验（`build/verification/96fe9f4/independent-f39e6145/REPORT.md`，SHA-256 `cf2d9bd152fe1f4e349ec90a18c285b07378a4741748dfcaba6d82d752df8726`）通过原 R8 三项、13 次指定入口、4 项协议保护、D13 精简预检与离线生成核对，因 A9-1（`hinge_outside_part`）、A9-2（`design.hinge.part_id`）、A9-3（`design_fingerprint` 缺失）、复验工具错位首差与旧 `sample-flag` 断言不兼容退回 A，B 暂停。
- **本轮统一修复与受测代码提交**：基于 `88caac9`（含 `96fe9f4`）依次落地 `3a0ec71`（统一设计档/引用/三指纹/预热与多修订绑定）、`2cb5cf2`（复验工具真实差量 T1、定向选择 T2、子进程模块取证与失败回执持久化 T3）、`83192e7`（旧 `check_m22_replay.py` `sample-flag` 结构化判定）。完整契约与覆盖矩阵见 [M2_2_AUDIT_CONTRACT.md](M2_2_AUDIT_CONTRACT.md)。
- **开发自验回执**（受测提交 `83192e72a58cc27c53666638b18d19b3ef4e80ff`，树 `31dc9c6b9469aba3bc9aaca07b797d281c60427d`）：仅留一份于 `build/verification/83192e7/`（`pre_fix_red.json`、`pytest-post-fix.json`、`targeted-recheck.json`、`SHA256SUMS.txt`）。最小复验命令：
  ```powershell
  .\.venv\Scripts\python.exe -I -B -X utf8 scripts/recheck_m22_targeted.py `
    --evidence-root E:\G8i-49e11ad --client E:\G8i-49e11ad\client\Genesis `
    --kit E:\G8i-49e11ad\delivery\compat\tools --tools-root E:\Genesis `
    --python E:\Genesis\.venv\Scripts\python.exe `
    --gen-source-archive E:\G8-r8d14\Genesis-M2.2-df515ca85ee8-D14-Offline.zip `
    --group a9,package,sample-flag --case present-no-mode-exact-field,design-mode `
    --out "$env:TEMP\m22-a9-recheck.json"
  ```
- **开发自验阶段声明（保留原记录）**：`83192e7` / `f38d0bb` 交付时仅声明 A 批次协议完整性统一修复开发自验完成、等待独立复验；未签署 D01–D14，D12 未验，M2.2 仍为 `退回`。

## 第十轮 A 批次独立复验通过与进入 B 批次（2026-12-17）

- **独立复验通过提交**：`f38d0bb04a71a65c2b1f264ff0bfd053d7b3b408`（Git Tree `b11c055bdb73a86f2d926f67ef3e2196c0c17a19`），证据根 `build/verification/f38d0bb/independent-10c2f2aa/`，报告 `REPORT.md` SHA-256 `abd20f60d029f8415d286226e327bb7e85ae021c16551953d82cf0f9a8e06edd`。
- **独立结论**：**A 批次通过，五个约定验收出口全部满足**，第九轮退回项（A9-1、A9-2、A9-3、复验工具 T1–T3、旧 `sample-flag` 断言）全部关闭。
- **阶段边界**：现正式进入 **B 批次（B0 唯一候选构建与冻结 → B1 无窗数值与工程 → B2 共享实窗创作与物理复算 → B3 独立专项/性能/回归/录像 → B4 正式八件套封存与离线自验）**，完成后停在 C 批次独立验收入口。A 批次通过不代表 M2.2 整体通过；D12 真人陌生题尚未验收，D14 尚未完成同版独立复现，C 批次、M2.2-AI 与 M2.3 均未启动。
