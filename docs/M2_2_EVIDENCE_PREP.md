# Genesis M2.2 · A 批次审核收口与 B 阶段正式验收准备清单

2026-12-17 · [收口工单](M2_2_CLOSEOUT.md) · [阶段放行表](ARCHITECTURE.md#genesis-release) · [开发规划](GENESIS_ROADMAP.md) · [工程契约](../AGENTS.md)

> [!IMPORTANT]
> **当前独立状态仍为 `退回`（M2.2 未通过；M2.2-AI、M2.3 均未启动）。**
> 本文仅记录 A 批次审核工具修复、D13 精简依赖预检、定向自动复验入口以及 B 阶段正式取证准备。全部测试均属**开发自验**，不替代独立复验、不签署 D01–D14 任一项。未改动任何客户端二进制、物理求解、模型权重、原题库 K、容差或放行门槛；B 阶段正式构建冻结与实窗取证须在 A 批次独立复验通过并获安排后启动。

---

## 1. 统一校验覆盖表（原生写入条件 → 共享校验 → 受影响入口 → 正反例）

所有严格 M2.2 窗口审核入口统一经 `scripts/check_viewer.py` 的 `session_protocol`、`check_authority`、`check_shutdown`、`check_trial_chronology` 共享校验，保留各入口独有的几何、源文件、报告、复算与摘要验证。最小合成协议构造路径（`strict_window=False`）与真实严格窗口路径（`strict_window=True`）明确分离，同时前者仍对已出现的字段执行严格类型与逻辑一致性检验。

| 退回项 / 主题 | 原生写入条件（C++ 依据） | 共享校验规则（单一真值源） | 受影响入口 | 正例 | 反例与首差 |
| --- | --- | --- | --- | --- | --- |
| 预热与 `ready` 前序 | `main.cpp:657–709`：进入主循环先渲染 6 帧预热 `present`（期间 `ready=false`，屏蔽键鼠与业务动作），随后记录唯一 `ready` | `check_authority`：严格要求仅 1 条 `ready`；`ready` 之前仅允许 `present`，禁止任何 `start` / `commit` / `release` / `result` / `edit_begin` / `closing_begin` | `check_viewer.py`、`replay_m22_runs.py`、`audit_m22.py`、`recheck_m21c.py`、`check_m22_legacy.py`、`check_pivot.py` | 含 6 帧预热 `present` 的 `last-good`、`delay-900`、D09 归档 | `start` 置于 `ready` 之前 → 拒于事件 #1（`unexpected start event before ready`） |
| 协议分流与防降级 | M2.2 固定写出 `event_number`、`design_state`、`sample_mode`、`closing_begin` 与 `design-r*.json` / `runtime.json`；M2.1 冻结基线 `1560d69` 无上述字段 | `session_protocol`：联合客户端 `version.json`、目录标记与精确事件 Schema 分流；存在任一 M2.2 标记时缺 `event_number` 即拒绝，严禁降级为 M2.1；真实 M2.1 不要求补写 M2.2 字段 | 同上 + `match_report` | 真实 M2.1 `hz60` 配 `1560d69` 客户端通过 V/L；完整 M2.2 `last-good` 通过 P/V/L | `stripped-good` / `stripped-after` 删 `event_number` → 第 1 行 `broken M2.2 protocol: missing event_number at row 1`；M2.1 日志配 M2.2 客户端或 `design-r1.json` 拒收 |
| R8-1 · `start.design_state` 与当前修订状态 | `main.cpp:46–59, 147–161`、`creation.cpp:158–166`：仅 `design && view_has_hinge(design)` 可启动，必写 `design_state="hinged"`、`work_id`、`part_id`、`hinge_id`、`geometry_revision`、`geometry_key`、三指纹与 `pivot_mm` | `check_authority` + `check_trial_chronology`：随 `ready` 与有效 `commit` 持续追踪 `revision` 与 `current_design_state`；`start` 仅允许在 `current_design_state == "hinged"` 且 `row["revision"] == revision` 时发生；严格 M2.2 必含字符串 `start.design_state == "hinged"`，并核对 `design-r{rev}.json` 身份与几何字段 | P (`replay_m22_runs.py`)、V (`check_viewer.py`)、L (`recheck_m21c.py`)、`audit_m22.py`、`check_m22_legacy.py`、`check_pivot.py`、`exercise_m22.py`、`record_m22_session.py` | 合法 R1 显式样例 `last-good`；多修订 `empty → part_only → hinged → start` 与 `move` R2 `hinged → start`；真实 M2.1 `hz60` | `start-absent` / `start-empty` 均在 #19 拒绝，报 `run_id`、`run 1 R1`、`start.design_state expected 'hinged', actual <missing>` / `'empty'`；另覆盖 `part_only`、`invalid`、整数/布尔/`None` 错型、非 `hinged` 当前态伪造 `start`、错修订 R1/R2 |
| R8-1 同类 · `commit` / `edit_begin` / `present` 状态转换 | `main.cpp:46–59, 284`、`pivot.cpp:41, 111, 424–443`：`commit` 仅产生 `empty`/`part_only`/`hinged` 且不可在 `invalid` 上提交；`edit_begin` 仅在空闲非关闭 `hinged` 态写入 `design_state="hinged"`；每帧 `present` 写出实时 `design_state` | `check_authority`：校验 `ready.design_state` 合法枚举及与 `sample_mode`/`revision`/`input_error` 的耦合；`commit` 须递增修订、禁 `invalid`、核对 `work_id` 与 `design-r{rev}.json`；`edit_begin` 须处于非运行/非关闭 `hinged` 态并显式声明 `hinged`；每帧 `present`（含 `ready` 前预热帧）须匹配当前 `design_state` | 同上 | 合法空台→建形→放轴→移轴→撤销重做（含 `d09_public_suite` 2566 行与 `d09_heptagon_regression` 520 行） | `edit_begin` 缺 `design_state` 或在 `part_only` 态触发拒收；`commit` 写 `invalid` 或在 `invalid` 会话提交拒收；`present.design_state` 与当前修订不一致拒收 |
| R8-2 · `sample_mode` 会话与设计档一致性 | `main.cpp:64–90, 92–145, 285, 702`、`pivot.cpp:429`：`sample_mode` 启动时一次性确定，同步写入 `ready`、每帧 `present` 及每个有效修订的 `design-r{rev}.json`；无效显式输入（`design_state="invalid"`, `revision=0`）不写 `design-r*.json` | `check_authority` + `_load_design_artifact`：校验 `ready.sample_mode` 为严格 `bool`；校验所有 `present`（含预热帧 #1）与会话一致且为严格 `bool`；非 `ready`/`present` 禁带 `sample_mode`；校验每个应有修订 `design-r{rev}.json` 存在、同 `work_id`、同 `revision`、同 `state` 且 `sample_mode` 为一致的严格 `bool`；`invalid` 态禁存在 `design-r*.json`；缺失 `design-r1.json` 显式报错不得降级 | P、V、L、`audit_m22.py`、`check_m22_legacy.py`、`check_pivot.py` | 显式样例 `last-good`（全 `true`）；空台创作 `delay-900`（R1–R3 全 `false`）；非法输入（`sample_mode=true`, `design_state="invalid"`, `revision=0`, 无 `design-r*.json`）；真实 M2.1 `hz60` | `design-mode`（R1 `design-r1.json` 改 `false`）在 P/V/L 均拒于 `design-r1.json R1 sample_mode expected True, actual False`；`present-no-mode` 首差精确命中 `#1 present.sample_mode expected True, actual <missing>`（保留合法 `ready.delay_result_ms=0`）；另覆盖 `1`/`0`/`"true"`/`None` 错型、缺 `design-r1.json`、`invalid` 态偷放 `design-r1.json` |
| R7-2 保留 · 正延迟活动期禁结算 | `main.cpp:226`：`active && active->done && !delay_result_ms` 才允许活动期 `finish(*active)` | `check_authority`：`delay_result_ms` 须为 `0..60000` 严格整数；`delay_result_ms > 0` 时活动运行禁止直接结算 | P、V、L、`audit_m22.py` | `delay_result_ms=0` 活动结算（`last-good`） | `delay-active`（`delay_result_ms=1`）在 #89 关联 #7 拒绝 |
| R8-3 · 松手后普通归档延迟下界 | `trial.hpp:14` 与 `client.hpp:111` 共用 `steady_clock`；`main.cpp:35–44, 182–186, 228–238, 715–724`：先记录 `release`，再设 `deliver_after = Clock::now() + milliseconds(delay_result_ms)`；非关闭 `harvest(false)` 须满足 `Clock::now() >= deliver_after` 方可记录 `result` / `result_held`；仅 `closing_begin` 后的 `harvest(true)` 豁免 | `check_authority` + `_check_delay_lower_bound`：按 `result_run` 绑定每笔独立 `release`（核对会话、`work_id`、`run_id`、`result_revision`、`result_generation`）；`delay_result_ms > 0` 且 `not closing` 时，用 `Decimal` 精确求 `result.wall_ms - release.wall_ms`，仅允许由 `elapsed_ms` 二进制浮点转换引入的 `ulp(rel) + ulp(res)` 舍入界（不截断、无经验宽容），否则拒绝并报运行、结果事件、松手事件、`ready` 事件、配置值、实测耗时与差额；`result_held` 同受此界约束 | P、V、L、`audit_m22.py`、`check_m22_legacy.py`、`check_pivot.py` | `delay-900`（`4340.1437 → 5240.5802`, `900.4365 ms ≥ 900 ms`，保留 `cancelled` 与 `applied=false`）；临界相等 `900.0 ms`；排队迟到 `1350.5 ms`；零延迟；跨运行迟到（Run 1/Run 2 各自 ≥900 ms）；真实关窗清理（`closing_begin` 之后，含提前松手后遇关窗清理） | `delay-990` 在 #194 关联 #139 与 #7 拒绝（`990 ms`、`900.4365 ms`、差额 `89.5635 ms`）；略早 `0.0001 ms`（`899.9999 ms`）拒绝；焦点撤权/取消/未应用且以后才关窗均不豁免；跨运行中 Run 2 仅隔 `100 ms` 拒绝（不误减 Run 1 松手） |
| R6 / R7-3 保留 · 试摆终帧与单调标志 | `trial.hpp:51–62`、`main.cpp:243, 249, 279–281` | `check_trial_chronology` + `check_present_tick`（含 `start` 必为 `hinged` 的防御复核） | P、V、L、`audit_m22.py` | `settled-good`、`nonterminal-current-N-late-count`、`terminal-true`、`cancel-full-Nminus1` | `settled-lag`（#5 关联 #4）、`after-result`（#90 关联 #89）、`terminal-false`、`cancel-full-Nminus2` |

**明确排除的超范围项（不做无依据扩张）**：
- `apps/world_viewer/pivot.cpp:544` 与 `creation.cpp:259` 未在 C++ 端禁止 `sample_mode=true` 时按 `N` 启动草图，因此审核器不虚构 `creation_begin` 与 `sample_mode` 互斥规则。
- 客户端二进制（`Genesis.exe`、`world.dll`、`world_release.exe`）、物理求解器、AI 意图模型权重、原题库 K、误差容差与放行门槛均不在本批修改范围。

---

## 2. D13 精简目录依赖补齐与隔离预检（仅预检，不签署 D13）

- **唯一共享清单**：`scripts/recheck_m21c.py` 定义 `GATE_ROOT_SCRIPTS`（7 文件：`exercise_viewer.py`、`check_viewer.py`、`capture_m22.py`、`record_m22_session.py`、`recheck_m22.py`、`m22_target.py`、`audit_m22.py`）与 `stage_gate_root()`、`verify_gate_root_dependencies()`。
- **生产与自检同源**：`scripts/recheck_m21c.py`（`suite --client --parts gate`）与 `scripts/check_m22_legacy.py`（`group == "gate"`）均直接调用 `stage_gate_root()`，消除原 5 文件清单缺 `m22_target.py`、旧自检复制 6 文件且未覆盖延迟导入 `audit_m22.py` 的割裂。
- **隔离静态核验方法**：`recheck_m21c.py preflight-gate <gate-root> --source-scripts <dir>` 以 `python -I -B -X utf8`、清空 `PYTHONPATH`、临时 `cwd` 执行，仅用 `ast` 与限定搜索路径 `[<gate-root>/scripts]` 的 `importlib.machinery.PathFinder.find_spec`，**不导入/执行脚本、不启动窗口、不执行 `gate.py`、不做输入或捕获**。删去 `m22_target.py` 的负例准确报 `unresolved gate-root module 'm22_target' imported by exercise_viewer.py:17`。
- **边界声明**：本项仅输出 D13 精简依赖预检（`preflight_only: true, d13_signed: false`），**不能替代或签署 D13**。

---

## 3. 历史归档与测试总量口径更正

1. **M2.1 旧归档覆盖口径**：历史报告曾提“225 份归档”，但随包留档无逐件清单或回执，本版不采信该数字，亦不补跑凑数。经独立确认的 M2.1 旧协议证据严格限定为 **`hz60` 单一会话**：
   - 客户端：`E:\Genesis\build\m21c-fix\Genesis-M2.1c-fix-x64.zip`（`Genesis M2.1c-fix`，对应 `1560d69`，435 文件）
   - 会话：`E:\Genesis\build\m21c-fix\regression\a\hz60`（**1 个会话、332 个事件、3 笔完成运行**）
   - 审核入口：**2 个旧入口**（`check_viewer.py` 与 `recheck_m21c.py audit`）均退出 0 并核对同一组 3 笔完成记录。
2. **D13 历史测试总数口径**：历史报告中的 `487` 项（及早期 `382` / `124`）均不作为正式候选的固定总量门槛；B 阶段正式候选须按当版实际完整测试集如实清点总数、通过数、跳过项、中止项及分批补测明细。

---

## 4. D01–D14 证据缺口与 B/C 正式验收准备清单

以只读证据根 `E:\G8i-49e11ad\delivery\M22-EVIDENCE.csv` 的 14 项为底稿整理。所有 14 项在 A 批次结束后仍维持**历史独立状态**（D01–D13 未验，D14 失败待独立复验 A 批次修复并在 B/C 补齐同版复现）。

### 4.1 D01–D14 逐项缺口与出口表

| 编号 | 工程项 | 当前独立状态 | 可沿用证据与适用限制 | 仍缺原件 | 补测触发条件 | 版本身份 | 所需环境 | 责任人 | 验收出口 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| D01 | 空白与兼容 | 未验 | 仅当 B 冻结二进制与 `f2bf4bb` 逐字节一致时，G4 无窗 CLI/stdin/API 101 例可作无窗子项参考；不代签实窗 | 同版实窗：移开全部样例无参空台并按 Space；原包显式打开旧 L/T 并标示例；不存在/损坏文件可见诊断且不静默回退（命令、清单、画面、`events.jsonl`） | B 冻结后必补同版实窗；若改动 `world.dll`/`world_release.exe` 则无窗子项亦全重跑 | 当前仅历史兼容客户端 `f2bf4bb`；待 B 冻结单一候选 | Windows DX12 可见桌面 + 冻结客户端与无样例副本 | B 开发方取证 → C 独立复核 | 原 K §2 D01 全部通过并由 C 签署 |
| D02 | 工作面和落点 | 未验 | 若渲染/相机/拾取未改，G4 49 落点（最大偏差 ~0.000012 px）可作比对参考；不免除阻断实测 | 同版实窗：正/斜/背视、变焦、两客户区尺寸后续画、≥12 非退化样本独立射线回投（≤2 物理像素）、近平行/遮挡/标签点击各一次阻断及显式闭合吸附记录 | B 冻结后必补同版实窗 | 同上 | Windows DX12 可见桌面（两客户区尺寸） | B → C | 原 K §2 D02 全部通过并由 C 签署 |
| D03 | 自由轮廓和厚度 | 未验 | G4 交错捕获/旋转调厚分流/24 端点仅作历史参考；未覆盖真实系统捕获、失焦与 DPI 变化 | 同版实窗：空台画三角形、内凹八边形、反向绕序非样板、同向共线中间顶点；退点/修改/闭合/拖厚/小数/切密度来源；凹口不可拾取；真实捕获、失焦回滚与 DPI 变化 | B 冻结后必补同版实窗 | 同上 | Windows DX12 桌面 + 真实窗口捕获/焦点/DPI 切换 | B → C | 原 K §2 D03 全部通过并由 C 签署 |
| D04 | 无效输入 | 未验 | 若解析器与 `world.dll` 未改，G4 3 个无窗入口的 NUL/SUB/UTF-8 与数值边界可作无窗子项参考；不代签中文前台输入 | 同版实窗：全部非法几何/厚度/密度/空来源/不可表示数可见原因与零提交；前台中文布局（`0x0804`）、Unicode、直接字符、未结束组合、连续确认、失焦、数字中按 Space 逐键记录及纠正后一次提交 | B 冻结后必补同版实窗；若改动解析器或客户端则无窗+实窗全重跑 | 同上 | 空闲未锁屏 Windows 桌面 + 中文键盘布局 `0x0804` | B → C | 原 K §2 D04 全部通过并由 C 签署 |
| D05 | 同版实体 | 未验 | 若 `world.dll` 与网格派生未改，G4 离线网格积分与 9 项惯量可作离线子项参考；不代签故障与恢复链 | 同版实窗：单次确认、双击去重、构形中取消与受控故障（GPU 准备/部分失败/发布中止）保旧可修、无轴按 Space 无运行、错版物性/网格/旧身份负检与 B-Rep/网格原数据 | B 冻结后必补同版实窗 | 同上 | Windows DX12 桌面 + 冻结客户端与测试故障开关 | B → C | 原 K §2 D05 全部通过并由 C 签署 |
| D06 | 第一根轴与试摆 | 未验 | G4 离线复核（两面/轴端/质心/凹口/边界/同轨迹/取消前缀）仅作参考；不代签新窗全链 | 同版实窗：两面斜视放轴（+Z 投 Z=0）、凹口与边界拒绝、精确设轴、按住 Space 至 1 s 松开（零速/中间可见帧/复位）、移轴过质心撤销重放与提前松手取消前缀 | B 冻结后必补同版实窗 | 同上 | Windows DX12 桌面 + 同版 CLI | B → C | 原 K §2 D06 全部通过并由 C 签署 |
| D07 | 历史与换件 | 未验 | G4 离线还原 21 次提交与两条历史栈仅作参考；未验新窗交互与旧网格无残留 | 同版实窗：造件→放轴→移轴逐次撤销到空台再逐次重做、空台分支画凹件清重做栈、同形重画新身份、取消/无变化/失败保重做栈、无残留网格/选中/轴标/通过标记 | B 冻结后必补同版实窗 | 同上 | Windows DX12 桌面 | B → C | 原 K §2 D07 全部通过并由 C 签署 |
| D08 | 迟到与错版 | 未验 | G4 41 会话/27 笔历史对账与本批 `delay-900` 离线审核仅证历史归档与审核边界；不代签同版异步交错与 20 轮换件 | 同版实窗：延迟试摆结算与模型回复在撤销/同坐标重做/换件/关窗后隔离、异步建形反序完成、错网格/旧句柄/错修订负检、试摆禁编辑与 20 轮换件对象/资源计数趋势 | B 冻结后必补同版实窗 | 同上 | Windows DX12 桌面 + 测试屏障开关 | B → C | 原 K §2 D08 全部通过并由 C 签署 |
| D09 | 数值与物理 | 未验 | 若冻结 `world_release.exe`/`world.dll` 与 `f2bf4bb` 一致，离线 20 题 + 4 篡改结果可对应参考；无论如何不代签同版实窗空台创作复算 | 同版实窗：空台创作公开试件（10 组）+ 七边形回归（3 组），以同版 CLI 逐帧复核 + `verify_prism.py`（Fraction/DOP853）独立解析与积分，及 4 类报告篡改审核拒绝 | B 冻结后必补同版实窗复算；若二进制变化则 20 题 + 4 篡改亦重跑 | 同上 | Windows DX12 桌面 + 同版 CLI + 原 K `verify_prism.py` | B → C | 原 K §2 D09 & §3 全部通过并由 C 签署 |
| D10 | AI 边界 | 未验 | G4 离线核对固定权重 `PivotIntent-MLP-4x8x3-v1-0a97a8d3aca3` 与旧像素仅作参考；不代签两窗实测 | 同版实窗：新造件移轴真实模型至少一次可见忽略 + 一次可见 Tab 采纳；规则/关闭/超时/失联/隐藏/改尺寸/换件旧回复；数字输入按 Tab；两窗像素与手工同点等价 | B 冻结后必补同版实窗（严禁掺入 M2.2-AI） | 同上 | 空闲未锁屏 Windows DX12 桌面（两窗尺寸） | B → C | 原 K §2 D10 全部通过并由 C 签署 |
| D11 | 流畅与等待 | 未验 | G4 114 轮旧会话重算仅作基线参考；不代签原 K §4 同版冷热实测 | 同版实窗：60 Hz 目标、1440×900 与 960×900 两客户区、连续落点预览与调厚各 3 轮（每轮 ≥160 更新、≥120 不同位置独立呈现、P95 ≤50 ms，合并/丢失/卡顿全列）；三角/八边形各 10 次热建第 19 排序样本 ≤500 ms；冷建与首启分项计时 + 录像 | B 冻结后必补同版实测与 C 独立重复 | 同上 | 低负载空闲 Windows DX12 桌面（记录显示器刷新率与 DPI） | B 取证 → C 独立重复复核 | 原 K §2 D11 & §4 预算全部达标并由 C 签署 |
| D12 | 陌生题 | 未验 | **无任何可沿用证据**（严禁开发代做、脚本注入、模板冒充或预演替代） | 冻结后由未参与实现的真人先做关闭 AI 的空台陌生题（零注入、不透露答案、经同意同窗连续私存录像、退步纠正/预测/改轴/撤销重做/因果解释、本人确认与独立 CLI+解析复算） | 仅在 B 正式冻结后由 C 安排，先做陌生题再视需披露公开题 | B 正式冻结客户端（移除全部参考答案/样例） | Windows DX12 桌面 + WGC 连续录制（独立私有目录，不入公开包） | C 未参与实现真人 + C 独立验收者见证与复算 | 原 K §2 D12 & §4 全部满足并由真人与 C 签署 |
| D13 | 存量回归 | 未验 | 本批仅完成 `gate-root` 7 文件依赖清单统一与隔离静态预检（`d13_signed=false`）及审核工具单测；G4 无窗/前端/headless 仅作历史参考 | 同版完整回归：原生构建日志与退出码、当版完整工程测试（含 `GENESIS_WINDOW=1`，不绑定旧 487 总数）、前端 `tsc`/`npm test`、Rust 按需检查、旧 A1–A6/P1/B1–B5/中文键盘/C1–C6（含误采纳撤销阳性对照）/V1–V12/五模式性能与 WGC 独立复验 | A 独立通过且 B 冻结后在同版构建上完整执行，逐项披露任何跳过或分批 | B 正式冻结客户端与同步源码树 | Windows DX12 桌面（中文 `0x0804`）、Python `.venv`、`uv`（`av`/`windows-capture`）、Node/Rust 工具链 | B → C | 原 K §2 D13 & §5 全部通过并由 C 签署 |
| D14 | 交付复现 | 失败 | R6/R7/R8 原题在未改逻辑与 `f2bf4bb` 兼容边界内保留参考；本批开发自验关闭 R8-1/R8-2/R8-3、补齐同类校验与 D13 依赖预检、完成最小离线生成核对（仅开发自验） | 1) A 批次独立复验关闭 R8-1/R8-2/R8-3；2) B 阶段单一候选一次 `--freeze-client` + `--pack-evidence` + `RECHECK.ps1 -Mode Offline`；3) C 阶段另一验收者在全新干净目录复做关键路径与 D12 真人链 | 立即待独立复验 A；随后进入 B 冻结与 C 干净目录复现 | 当前为 A 工具提交；正式候选待 B 冻结 | 干净临时目录 + 隔离 Python + 冻结客户端/证据包 + 原 K | A 独立复验 → B 封存 → C 另一验收者复做 | A 复验通过 + B 完整冻结 + C 干净目录独立复现与 D01–D14 联合签署 |

### 4.2 B → C 正式候选取证分组与执行顺序（停在正式执行前）

正式候选经独立复验 A 通过并获安排启动 B 后，按以下顺序取证，避免重复跑无关项，同时严格区分可共享会话与必须独立执行的场景：

1. **阶段 B0 · 单次构建与唯一冻结（不可重复覆盖）**
   - 核对干净工作区与目标提交 → `build_world.ps1` + `build_viewer.ps1 -SkipWorld` → `package_m22.py --freeze-client` 一次生成 `Genesis-M2.2-x64.zip`、`version.json`、`manifest.json`。此后严禁改动客户端 ZIP 或 `version.json`。
2. **阶段 B1 · 可共享 CLI 的离线无窗批（零桌面依赖）**
   - D01 / D04 无窗 CLI、stdin、原生 API 反例（NUL/SUB/UTF-8/严格 JSON 数值边界）。
   - D09 原 K 20 题 + 4 类篡改 (`verify_prism.py --self-test`)。
   - D13 无窗工程测试（全量无窗 `pytest`）、前端 `tsc --noEmit` & `npm test`、Rust `cargo check`（如有改动）、M2.1 `check_headless.py --self-test`、`recheck_m21c.py preflight-gate`。
3. **阶段 B2 · 可共享实窗会话组（受控桌面、同一冻结客户端）**
   - **共享组 S1（空白主创 + 物理复算）**：合并覆盖 D02（多视角/变焦/两尺寸射线回投）、D03（三角/凹八边形/反向绕序/共线/调厚/密度）、D05（单次确认/OCCT 积分/无轴按 Space）、D06（两面斜视首轴/1 s 试摆/移轴过质心/撤销重放/提前松手取消）、D07（空台全栈撤销重做/异形分支/同形重画）、D09（公开 10 组 + 七边形 3 组实窗 + 同版 CLI & `verify_prism.py` 逐帧复算）。
4. **阶段 B3 · 必须独立执行的实窗专项组（各自独占会话目录与前置条件）**
   - **独立组 I1（D01 启动与兼容）**：`check_m22_legacy.py startup`（移开全部样例的无参空台 + 显式 `start.json`/`tee.json` + 缺失/损坏文件可见诊断）。
   - **独立组 I2（D02 阻断 & D03 捕获/失焦/DPI）**：近平行/遮挡/标签点击阻断；真实系统指针捕获、失焦回滚、DPI 变化。
   - **独立组 I3（D04 前台中文输入）**：空闲中文 `0x0804` 桌面逐键实测非法值、Unicode、直接字符、未结束组合、连续确认、失焦与数字中按 Space。
   - **独立组 I4（D05 受控资源故障 & D08 异步交错）**：GPU 准备/部分失败/发布中止/跨几何撤销恢复；延迟试摆与模型回复撤权、异步建形反序、关窗隔离、20 轮换件资源计数。
   - **独立组 I5（D10 AI 边界）**：新造件移轴下真实模型可见忽略与 Tab 采纳、规则/关闭/超时/失联/隐藏/改尺寸/换件、数字输入按 Tab 与两窗像素。
   - **独立组 I6（D11 性能与等待）**：低负载空闲桌面下 1440×900 与 960×900 两尺寸 × 落点预览/调厚各 3 轮 + 三角/八边形各 10 次热建 + 冷建分项计时 + 录像。
   - **独立组 I7（D13 存量桌面回归）**：`check_m22_legacy.py` 的 `gate`（复用统一 7 文件 `gate-root`）、`a`、`b`、`keyboard`、`keyboard-movie`、`c`（含 C6 误采纳撤销阳性对照）、`v` 及 `GENESIS_WINDOW=1` 工程窗测 + WGC 独立核验。
5. **阶段 B4 · 证据封存与离线复现交接**
   - `package_m22.py --pack-evidence` 封存 `Genesis-M2.2-evidence.zip`、`RECHECK.ps1`、`manifest.json`、`SHA256SUMS.txt`（核验客户端 ZIP 字节未变）→ `RECHECK.ps1 -Mode Offline` 7 阶段自验 → 交接等待 C。
6. **阶段 C · 独立验收与真人陌生题（开发方不参与）**
   - 先由未参与实现的真人完成关闭 AI 的 D12 陌生题（私存录像、本人确认与独立复算），再由另一独立验收者在全新目录完成 D14 复现与 D01–D14 逐项复核，全部通过后签署 `docs/reviews/M2.2.md` 并更新[阶段放行表](ARCHITECTURE.md#genesis-release)。

### 4.3 本机环境与依赖预检摘要（不启动窗口）

- Python 工具环境：`E:\Genesis\.venv\Scripts\python.exe`（含 `pytest`、`numpy 2.5.5`、`scipy 1.18.1`）可用；只读历史环境 `E:\G4-8f90d4f2\env\Scripts\python.exe` 保持只读未改。
- D13 精简 `gate-root` 静态依赖预检：已通过隔离 `PathFinder` 正反两检（7 文件闭合，删 `m22_target.py` 精确报错），无 GUI/gate/输入/捕获执行。
- 实窗、中文输入法 `0x0804`、WGC（`av==19.1.0`, `windows-capture==2.0.1`）、低负载 60 Hz 性能测量与未参与实现的真人操作均须在 B/C 获批后于目标桌面核查，本批不执行。

---

## 5. A 批次范围清点（已跑 / 引用旧证 / 合成构造 / 未验 / 需授权）

| 分类 | 具体项目 |
| --- | --- |
| **本批已实跑（开发自验）** | 1) 13 条真实入口复验（`last-good` × P/V/L 3 正，跨入口去重为 1 笔 `17974093839577606-24240-1`；`start-absent` × P/V/L 3 负；`start-empty` × P/V/L 3 负；`design-mode` × P/V/L 3 负；`delay-990` × P 1 负）；2) 3 项严格内容/字段断言（`audit_history` 对 `delay-900` 正检保留 `cancelled` 与 `applied=false`、`delay-990` 负检命中 #194/#139/#7/990/900.4365/89.5635、`present-no-mode` 精确命中 #1 `present.sample_mode`）；3) 4 项协议分流保护（`stripped-good` × V/L 防降级 + 真实 M2.1 `hz60` 配 `1560d69` 客户端 × V/L）；4) D13 精简 `gate-root` 隔离静态依赖预检（正检 + 缺 `m22_target.py` 负检）；5) 最小离线打包生成复核（新工具锁、7 阶段完好通过、`#2534` 在第 4 阶段内容先于第 5 阶段二级摘要拦截）；6) 审核工具定向 `pytest` 与 `test_architecture_gates.py -k genesis` |
| **引用旧证（附限制）** | 1) R8 独立复验 `E:\G8i-49e11ad` 的原题与只读输入、历史开发包 `E:\G8-r8d14\Genesis-M2.2-df515ca85ee8-D14-Offline.zip`（SHA-256 `eea3bf91c23f4fd80a62627bd7ba587f9e00a7b330dcc542b6522e7312e03ff3`）、R8 独立包（SHA-256 `3c5f2e5bcd6b97ffab2384eacbee54869be9ebe683534580e8095687907ffba3`）；2) 历史兼容客户端 `f2bf4bb3cc1a`（435 文件），仅作工具兼容核验，不代表 B 阶段最终冻结候选；3) 真实 M2.1 归档仅引用经独立核对的 `hz60`（1 会话、332 事件、3 笔运行、2 旧入口）；4) G4 历史无窗/离线记录仅作参考，不代签同版实窗 |
| **合成构造（版本受控单测）** | `tests/test_m22_display_history.py`、`tests/test_m22_replay.py`、`tests/test_m22_delivery.py`、`tests/test_m22_targeted_recheck.py` 中的单字段变异、错型、状态转移、多修订、`edit_begin`、临界相等/0.0001 ms 略早/合法迟到/跨运行/关窗清理及单字段变异器测试（含修正原 900 ms 延迟配数毫秒时间轴的假正例） |
| **本批明确未验** | D01–D11 全部同版实窗、D12 真人陌生题、D13 完整实窗/工程/前端/Rust/WGC 回归、全量旧矩阵、冷热性能与录像、任何 Live 窗口测试、独立复验签署 |
| **需授权或前置门禁方可启动** | 1) **A 独立复验**：由独立审核者从干净输入与本仓提交独立复现；2) **B 阶段**：须 A 独立通过且正式交付已安排，涉及桌面实窗、输入、性能、WGC 与单次冻结；3) **C 阶段与 D12 真人**：须 B 冻结后由未参与实现真人与独立验收者完成；4) **M2.2-AI / M2.3**：严禁在 M2.2 D01–D14 全部同版独立签署前启动 |
