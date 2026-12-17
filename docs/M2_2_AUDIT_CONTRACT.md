# Genesis M2.2 · 统一协议完整性审核契约与覆盖矩阵

2026-12-17 · [架构基线](ARCHITECTURE.md) · [收口工单](M2_2_CLOSEOUT.md) · [验收准备清单](M2_2_EVIDENCE_PREP.md) · [工程契约](../AGENTS.md)

> [!IMPORTANT]
> **历史范围**　下文为第十轮交接时的口径。协议约束保留，后续结论与工作范围见[阶段放行表](ARCHITECTURE.md#genesis-release)和[限定放行记录](M2_2_RELEASE.md)。
>
> 本文件以现有 M2.2 原生程序实际写出的数据路径为唯一依据，建立设计档、事件流、修订绑定与异步运行来源的统一审核契约与验收终点。
> A 批次审核器与复验工具修复已于 2026-12-17 通过第十轮独立复验（`f38d0bb`，`build/verification/f38d0bb/independent-10c2f2aa/REPORT.md` SHA-256 `abd20f60...`，五个出口全部满足），随后进入 B 批次（唯一候选构建、冻结与同版取证）。**不修改**物理求解器、AI 意图模型权重、原题库 K、容差或 D01–D14 放行门槛。交接时 M2.2 整体独立结论仍为 **`退回`**（D12 未验，D14 待同版独立复现，C、M2.2-AI、M2.3 均未启动）。

---

## 1. 适用范围与五层职责划分

### 1.1 协议适用范围

- **严格 M2.2（`protocol == "m22"`）**：由 `scripts/check_viewer.py:session_protocol` 联合客户端 `version.json`、会话目录标记（`design-r*.json`、`runtime.json`、`source.json`、含 M2.2 几何字段的 `view*.json`）与事件 Schema 判定。凡带任一 M2.2 标记但缺 `event_number` 的损坏会话一律显式拒绝，严禁降级至 M2.1。
- **M2.1 兼容边界（`protocol == "m21"`）**：冻结基线 `1560d69` 无 `event_number`、`design-r*.json`、`sample_mode`、`design_state`、`hinge_outside_part`，不强制 M2.1 补写 M2.2 字段。
- **单一真值源**：跨入口协议完整性统一收敛在 `scripts/check_viewer.py`（`validate_design_artifact`、`check_design_matches_view`、`_check_event_against_design_doc`、`_check_present_against_design_doc`、`check_authority`、`check_shutdown`、`check_trial_chronology`），无第二套重复解释器，不新增 `GATE_ROOT_SCRIPTS`（维持 7 文件、13 条本地解析关系）。

### 1.2 五层职责架构

| 层级 | 职责边界 | 共享实现入口 | 保留的入口独有职责 |
| --- | --- | --- | --- |
| **第一层：档案结构与字段契约** | `design-r{rev}.json` 顶层字段存在性、严格类型、三类必写 64 位小写 hex 指纹、`simulation`/`design` 对象、状态允许/禁止字段集 | `check_viewer.validate_design_artifact` / `_load_design_artifact` | P（`replay_m22_runs.py`）与 `audit_m22.py` 保留原始文本字段级 SHA-256 与 `raw_input` 校验 |
| **第二层：设计档内部引用完整性** | `design.part.id` 与 `design.hinge.id` 原生 UTF-8 文本合法性、`hinge.id != part.id`、`hinge.part_id == part.id`、`pivot_mm` 与非零 `axis`、`1 <= geometry_revision <= revision`、`hinge_outside_part` 严格布尔 | `check_viewer.validate_design_artifact` | P/V/L 保留 `view*.json`、网格、几何与 CLI 复算校验；V/L 同步经 `check_design_matches_view` 核对 `design-r*.json` 与 `view*.json` |
| **第三层：事件与所属修订的一致性** | 初始 `design-r{rev}.json` 在事件循环前加载（不虚构档案缺件的事件号），逐帧校验 `present`（含 `ready` 前预热帧 #1）与每笔 `commit`/`start`/`edit_begin` 对各自修订 `design_docs[rev]` 的绑定；区分已提交态与未提交拖轴/数值草稿及放轴预览 | `check_viewer._check_present_against_design_doc` / `_check_event_against_design_doc` / `check_authority` | `audit_m22.check_presentation` 与 `check_viewer.audit` 保留位姿、投影与草稿构建轨迹校验 |
| **第四层：会话、代次、运行及异步来源一致性** | `session`/`work_id`/`run_id`、`generation`、`delay_result_ms` 活动期禁结算与松手后精确 `Decimal`+`ulp` 下界、迟到 `result` 按来源 `start`（`result_revision`/`result_generation`/`result_experiment_fingerprint`）核对、`closing_begin` 后撤权 | `check_viewer.check_authority` / `_check_delay_lower_bound` / `check_shutdown` / `check_trial_chronology` | `replay_m22_runs.py` 保留 `runtime.json` 进程/二进制核验、`verify_record` 与 `verify_prism.py` 独立复算 |
| **第五层：统一诊断与验收账本输出** | 禁止裸 `KeyError` 代替协议诊断（同步加固 `audit_m22.same`）；P 输出 `complete`/`first_mismatch`/`required`/`verified`/`unverified`（多运行保留既有已验项）；V/L 非零退出且不产出完成凭证 | `check_viewer.py`、`audit_m22.same`、`replay_m22_runs.py`、`recheck_m21c.py`、`recheck_m22_targeted.py` | 复验工具另负责真实单字段差量、单行精确首差、真实子进程模块取证与异常回执持久化 |

---

## 2. 原生写入依据与完整协议覆盖矩阵

以下逐项对应 `apps/world_viewer/main.cpp`、`pivot.cpp`、`creation.cpp`、`client.hpp`、`trial.hpp` 与 `native/world/src/experiment.cpp`。

| 分组 | 字段 / 关系 | 原生写入位置 | 协议版本 | 适用设计状态 | 适用档案 / 事件 | 必填 / 可选 / 禁止 | 数据类型与格式 | 跨记录引用与修订/运行绑定 | 共享校验函数 | 受影响入口 | 已有正例 / 负例 | 尚未覆盖边界 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| **1. 作品与会话身份** | `session` | `main.cpp:559,701` | M2.1/M2.2 | 全部 | `ready` | 必填 | 非空 `str`，`"<digits>-<digits>"` | 与 `work_id="work-"+session`、`run_id=session+"-"+run` 绑定 | `check_authority` | P/V/L、`audit_m22`、`check_m22_legacy`、`check_pivot` | 正：`last-good`、`delay-900`；负：非数字 session、重复 session | 跨进程持久化会话（非 M2.2 范围） |
| **1. 作品与会话身份** | `work_id` | `main.cpp:48,68,206,701` | M2.1/M2.2 | 全部 | `ready`、`design-rN`、`start`、`commit`、`edit_begin`、`result`（`present` 不写） | 必填（`present` 禁止要求） | `str == "work-" + session` | 全会话所有有效档案与携带该字段的事件同源一致 | `validate_design_artifact`、`_check_event_against_design_doc`、`check_authority` | 同上 | 正：`last-good`、`delay-900`；负：`design-r1` 错 `work_id`、`start`/`result` 错 `work_id` | — |
| **2. 修订与设计状态** | `revision` / `base_revision` | `main.cpp:45,69`；`pivot.cpp:427,435` | M2.1/M2.2 | `invalid` 为 `0`；有效态 `>=1` | 全事件（`revision`）；`commit`（`base_revision`）；`design-rN`（`revision`） | 必填 | 严格 `int`（非 `bool`）；`commit`: `base_revision == prev`, `revision == prev + 1` | 每条记录绑定当前修订 `design_docs[rev]`，绝不拿最后修订覆盖历史 | `validate_design_artifact`、`_check_present_against_design_doc`、`check_authority` | 同上 | 正：多修订 `delay-900`、`d09_public_suite` (21 版)；负：`start` 错修订、`commit` 错 `base_revision` | — |
| **2. 修订与设计状态** | `generation` | `main.cpp:43,151,166,185`；`pivot.cpp:359,382` | M2.1/M2.2 | 全部 | 全事件（`result` 另含 `result_generation`） | 必填 | 严格 `int >= 0` | `start`/`release`/`commit`/`build_cancel`/`closing_begin` 递增；`result.result_generation == start.generation` | `check_authority`、`check_shutdown` | 同上 | 正：全部正例；负：提前/篡改代次、关窗后代次未增 | — |
| **2. 修订与设计状态** | `design_state` / 档案 `state` | `creation.cpp:158–166`；`main.cpp:49,70,284,703`；`pivot.cpp:436` | 严格 M2.2 | 全部（档案仅 `empty`/`part_only`/`hinged`） | `ready`、`present`、`start`、`commit`、`edit_begin`；`design-rN.state` | 严格 M2.2 必填；`invalid` 禁写 `design-r*` | `str` ∈ `{"empty","part_only","hinged","invalid"}`（`commit`/档案不含 `invalid`）；`start`/`edit_begin` 仅 `"hinged"` | `ready` 耦合 `sample_mode`/`revision`/`input_error`；每帧 `present` 与当前修订 `design_docs[rev].state` 一致 | `validate_design_artifact`、`_check_present_against_design_doc`、`_check_event_against_design_doc`、`check_authority` | P/V/L、`audit_m22`、`check_m22_legacy`、`check_pivot`、`check_m22_replay` | 正：`last-good`、`delay-900`、`invalid` 单测；负：R8-1 `start-absent`/`start-empty`、错型、`part_only` 启动、`sample-flag` | — |
| **2. 修订与设计状态** | `state`（UI 态） | `main.cpp:104,130,133,158,189,220,284` | M2.1/M2.2 | 全部 | `present` | 必填 | `str`（`empty`/`part_only`/`design`/`invalid`/`running`/`stopping`/`completed`/`cancelled`/`computation_failed`/`error`） | 随设计态、试摆、松手取消与结算单调演进 | `check_trial_chronology` | P/V/L、`audit_m22` | 正：全部正例；负：松手取消未进 `stopping`、未结先显结论 | — |
| **2. 修订与设计状态** | `sample_mode` | `main.cpp:71,93,109,285,702` | 严格 M2.2 | 全部 | `ready`、`present`、`design-rN`；其余事件禁止 | `ready`/`present`/`design-rN` 必填；他事件禁止 | 严格 `bool`（拒绝 `0`/`1`/字符串/`null`） | 会话一次性确定，`ready`、含预热帧 #1 的每帧 `present`、每版 `design-rN` 全程一致 | `validate_design_artifact`、`_check_present_against_design_doc`、`check_authority` | 同上 | 正：`last-good`(True)、`delay-900`(False)；负：R8-2 `design-mode`、`present-no-mode`（#1）、错型、旧 `sample-flag` | — |
| **3. 零件、铰链及归属** | `design.part.id` / 事件 `part_id` | `experiment.cpp:42–97,276–286`；`main.cpp:50,79,207,287` | M2.2 档案；M2.1/M2.2 事件 | `part_only`/`hinged` 非空；`empty`/`invalid` 为 `""` | `design-rN.design.part.id`；`present`/`start`/`commit`/`edit_begin`(`part_id`)；`result`(`result_part_id`) | `part_only`/`hinged` 必填；`empty`/`invalid` 档案禁止、事件为 `""` | 原生 UTF-8 非空白可见基字符 `str`（禁控制字符、零宽空白、盲文空白） | 事件 `part_id` 等于同修订 `design.part.id`；`result_part_id == start.part_id` | `_is_valid_native_text`、`validate_design_artifact`、`_check_event_against_design_doc`、`_check_present_against_design_doc` | P/V/L、`audit_m22`、`check_m22_legacy`、`check_pivot` | 正：`last-good`、`delay-900`；负：空白/控制字符/缺件/错 `part_id` | 多零件装配（超出 M2.2 范围） |
| **3. 零件、铰链及归属** | `design.hinge.id` / 事件 `hinge_id` | `experiment.cpp:288–290`；`main.cpp:51,287` | 同上 | `hinged` 非空；`empty`/`part_only`/`invalid` 为 `""` | `design-rN.design.hinge.id`；`present`/`start`/`commit`/`edit_begin`(`hinge_id`) | `hinged` 必填；非 `hinged` 档案禁止、事件为 `""` | 原生 UTF-8 非空白 `str`，且 **`hinge.id != part.id`** | 事件 `hinge_id` 等于同修订 `design.hinge.id` | `validate_design_artifact`、`_check_event_against_design_doc`、`_check_present_against_design_doc` | 同上 | 正：`last-good`、`delay-900`；负：重复 `hinge.id == part.id`、非 `hinged` 携带 `hinge_id` | — |
| **3. 零件、铰链及归属** | **`design.hinge.part_id`**（A9-2） | `experiment.cpp:289–291,987` | 严格 M2.2 档案 | 仅 `hinged` | `design-rN.design.hinge.part_id` | `hinged` 必填；`empty`/`part_only` 禁止 | 原生 UTF-8 非空白 `str` | 单零件协议严格满足 **`design.hinge.part_id == design.part.id`** | `validate_design_artifact`（P/V/L 共享） | **P/V/L**、`audit_m22`、`check_m22_legacy`、`check_pivot` | 正：`last-good`、`delay-900`；负：**A9-2**（`example-01` vs `example-02`）P/V/L 3 入口 + 缺/空/空白/控制字符/错型单测 | 多零件装配引用表（超出 M2.2 范围） |
| **3. 零件、铰链及归属** | **`hinge_outside_part`**（A9-1） | `main.cpp:86–88,99,125,331–332`；`pivot.cpp:298,350,387,395,406,437` | 严格 M2.2 | 档案/`present` 仅 `hinged` 写；`empty`/`part_only` 不写；`commit` 始终写 | `design-rN`、`present`、`commit`；其他事件禁止 | `hinged` 档案与 `present` 必填；`empty`/`part_only`/`invalid` 的档案与 `present` 禁止；`commit` 始终必填 | 严格 `bool`（拒绝 `0`/`1`/字符串/`null`） | `hinged` `present`（含预热 #1 及拖轴/数值草稿帧）与同版 `design-rN` 一致；`commit` 在 `empty`/`part_only` 为 `False`，在 `hinged` 与新修订 `design-rN` 一致；多修订与撤销重做按修订独立绑定 | `validate_design_artifact`、`_check_present_against_design_doc`、`_check_event_against_design_doc`、`check_authority` | **P/V/L**、`audit_m22`、`check_m22_legacy`、`check_pivot`、`recheck_m22`（Offline 阶段 4） | 正：`last-good`、`delay-900`、多修订 `move(True)→undo(False)`、草稿/放轴预览；负：**A9-1** P/V/L 均命中 #1 + Offline `design-r3` 命中 #210 + 错型/禁态单测 | 不在 Python 侧重算 OCCT 点在多边形内判定（仍由原生几何内核负责） |
| **3. 零件、铰链及归属** | `pivot_mm` / `design.hinge.axis` | `experiment.cpp:292–296`；`main.cpp:58–59,338` | M2.1/M2.2 | 仅 `hinged` | `design-rN.design.hinge.{pivot_mm,axis}`；`present`/`start`/`commit`/`edit_begin`(`pivot_mm`) | `hinged` 必填；`empty`/`part_only`/`invalid` 禁止 | `pivot_mm` 3 有限数（事件为 3 `float`）；`axis` 3 有限非零数 | 事件 `pivot_mm` 等于同修订 `design.hinge.pivot_mm`（不与草稿 `draft_mm` 或 `hinge_preview_mm` 混淆） | `validate_design_artifact`、`_check_pivot_mm`、`_check_event_against_design_doc`、`_check_present_against_design_doc` | 同上 | 正：`last-good`、`delay-900`、草稿 `draft_mm`；负：零向量 `axis`、非 `float` 坐标、错修订 `pivot_mm` | — |
| **4. 几何身份** | `geometry_revision` / `geometry_key` | `experiment.cpp:453–457,748–755`；`main.cpp:52–55,80–81,208–209,326–327` | 严格 M2.2（`geometry_key` 亦见 M2.1） | `part_only`/`hinged` 有；`empty`/`invalid` 禁止 | `design-rN`、`present`、`start`、`commit`、`edit_begin`；`result`(`result_geometry_*`) | `part_only`/`hinged` 必填；`empty`/`invalid` 禁止 | `geometry_revision`: 严格 `int` 且 `1 <= geometry_revision <= revision`；`geometry_key`: 64 位小写 hex SHA-256 | 同修订事件匹配 `design-rN` 及 `view*`；`result` 匹配来源 `start` | `validate_design_artifact`、`check_design_matches_view`、`_check_event_against_design_doc`、`_check_present_against_design_doc`、`check_authority` | P/V/L、`audit_m22`、`check_m22_legacy`、`check_pivot` | 正：`last-good`、`delay-900`；负：`geometry_revision > revision`、错 `geometry_key` | — |
| **5. 三类指纹** | **`design_fingerprint` / `simulation_fingerprint` / `experiment_fingerprint`**（A9-3） | `experiment.cpp:314–324,615–617,637–640,666–668`；`main.cpp:56–57,73,75–76,210` | 严格 M2.2 档案；M2.1/M2.2 事件 | 所有有效态（`empty`/`part_only`/`hinged`）；`invalid` 无档案 | 必写：`design-rN`、`start`、`commit`、`edit_begin`；`result` 仅写 `result_experiment_fingerprint`；`ready`/`present` 不写 | 有效 `design-rN` 与 `start`/`commit`/`edit_begin` 必填；`ready`/`present` **禁止强求** | 64 位小写 hex SHA-256 `str` (`^[0-9a-f]{64}$`) | 事件三指纹匹配所属修订 `design-rN`；迟到 `result.result_experiment_fingerprint` 绑定来源 `start`（不绑定最新修订）；缺件显式报字段，禁裸 `KeyError` | `validate_design_artifact`、`_check_event_against_design_doc`、`check_design_matches_view`、`check_authority`、`audit_m22.same` | **P/V/L**、`audit_m22`、`check_m22_legacy`、`check_pivot` | 正：`last-good`、`delay-900`、跨版迟到 `result`；负：**A9-3** 删 `design_fingerprint` P/V/L 实跑 + 另两项指纹与 `empty`/`part_only`/`hinged` 缺件/错型/大写/短串单测（另两项为同路径单测覆盖，诚实区分实跑与单测） | — |
| **6. 事件与来源绑定** | `ready` / `present` / `start` / `edit_begin` / `commit` / `result` | `main.cpp:39–62,147–239,278–392,696–725`；`pivot.cpp:41–51,110–128,424–443` | M2.2 完整编号流；M2.1 兼容子集 | 按各事件适用状态 | `events.jsonl` 顺序事件流（`event_number = 1..N`） | 唯一 `ready`、唯一 `closing_begin`、末条 `close`；`ready` 前仅允许 `present` | 单调 `wall_ms`、`Decimal`+`ulp` 延迟下界、严格整数/布尔事件类型 | `start`/`edit_begin`/`commit` 绑定当前修订；`present`（含预热 #1）绑定当前修订；`result` 绑定 `starts[result_run]` 及 `releases[result_run]`；`check_design_matches_view` 跨文件校核 `design-rN` 与 `view*` | `session_protocol`、`check_authority`、`check_shutdown`、`check_trial_chronology`、`check_design_matches_view` | P/V/L、`audit_m22`、`check_m22_legacy`、`check_pivot`、`recheck_m22` | 正：`last-good`、`delay-900`、`d09_*`、M2.1 `hz60`；负：R6/R7/R8/A9 全部反例与跨文件篡改单测 | 实窗交互/WGC/真人操作由 B/C 另行验收 |

---

## 3. 复验工具（T1–T3）与旧断言兼容契约

1. **真实单字段差量与精确首差（T1，`scripts/recheck_m22_targeted.py`）**：
   - `--evidence-root` 与 `--baseline-explicit` / `--baseline-delay` 两种输入模式统一执行 `compute_real_delta` + `verify_mutation_delta`：逐文件哈希比对、逐行字节比对（保留未改行与原有 CRLF/LF）、递归 JSON 字段比对（严格区分 `<absent>` / `null` / `False` / `0` / `True` / `1` / `str`，支持嵌套字段如 `design.hinge.part_id`）。
   - `parse_diagnostic_line` + `assert_first_mismatch` 仅在单一权威首差行上校验，按完整数字边界精确比对 `event_number`（`event 1` 不匹配 `event 10`/`11`、`event 19` 不匹配 `190`、`event 7` 不匹配 `70`），禁止拼凑多行，禁止接受 `KeyError`/`ModuleNotFoundError` 等意外异常，禁止档案缺件虚构事件编号。
2. **定向选择与诚实记账（T2）**：
   - 支持 `--group`（`a9`、`r8`、`all-real`、`content`、`protocol`、`d13`、`package`、`sample-flag`、`all`）、`--case`、`--entry`（`P`/`V`/`L`）、`--cited-prior`。
   - 回执显式拆分 `selected`、`executed`、`unselected`、`cited_prior_evidence`、`not_executed`、`failed` 与 6 态 `verdict`（`passed_positive`、`expected_reject`、`unexpected_reject`、`unexpected_accept`、`execution_error`、`not_executed`）；未选与引用旧证项永不计入本次通过。
3. **真实子进程模块取证与异常回执持久化（T3）**：
   - 真实入口子进程在 `-I -B -X utf8` 隔离模式（屏蔽外部 `PYTHONPATH`/`PYTHONHOME`/`cwd`）下经纯标准库 `runpy.run_path` 包装运行，在 `finally` 中采集 `sys.modules` 实际加载的非标准库模块 `__file__`、`__spec__.origin` 与真实 SHA-256（不强制导入未加载模块，不改变 CLI 退出码、标准流与业务逻辑），由 `verify_loaded_modules` 核对来源目录与摘要。
   - 每执行完一案即增量落盘 `--out` 回执，发生异常或 `--fail-fast` 时在清理系统临时目录前先完整保存已执行项、当前失败回执与 `not_executed` 列表。
4. **旧 `sample-flag` 断言兼容（`scripts/check_m22_replay.py`）**：
   - 新增结构化判定函数 `sample_flag_expectation(event_number)` 与 `evaluate_replay_result(...)`，将 `sample-flag` 同步为精确核验事件号（`event 7`）、`explicit sample session (sample_mode=True)`、`ready.design_state`、`'hinged' or 'invalid'`、`'empty'` 及多运行账本（保留既有已验会话、冲突会话留在 `unverified`、`required` 完整、`complete=false`）。

---

## 4. A 批次明确的验收终点与边界

**本批收口终点限定为**：
1. 第九轮实证的 3 个漏检（A9-1、A9-2、A9-3）及 12 次核心真实入口核验（`last-good` + A9-1/2/3 × P/V/L）。
2. 同根因涉及的设计档结构、三类指纹、内部引用完整性、状态适用性与同修订事件绑定（覆盖矩阵第 2 节）。
3. 复验工具 T1（真实差量与精确首差）、T2（定向选择）、T3（真实子进程模块来源与失败回执持久化）。
4. 旧 `check_m22_replay.py` `sample-flag` 结构化诊断兼容。
5. 本次修改直接触发的最小必要回归（R8-2 `present-no-mode` & `design-mode`；Offline 打包生成正检 + `#2534` + A9-1 `design-r3.json` 负检）。

**明确排除（不得无依据追加为本批阻断）**：
- 客户端二进制重建、物理方程/求解器/模型权重/原 K/容差/放行门槛变更。
- 未来多零件装配协议、M2.2-AI、M2.3 能力或未证实假设。
- 重复执行第九轮已通过且未受本次代码影响的无关项目（R8-1、R8-3、M2.1 `hz60`、D13 精简目录重跑、旧全量矩阵、实窗、Live、WGC、性能测试、真人试验）。
