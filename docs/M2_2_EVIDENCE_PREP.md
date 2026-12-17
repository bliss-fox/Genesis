# Genesis M2.2 · A 批次审核收口与 B 阶段正式验收准备清单

2026-12-17 · [统一审核契约](M2_2_AUDIT_CONTRACT.md) · [收口工单](M2_2_CLOSEOUT.md) · [阶段放行表](ARCHITECTURE.md#genesis-release) · [开发规划](GENESIS_ROADMAP.md) · [工程契约](../AGENTS.md)

> [!IMPORTANT]
> **历史清单**　以下状态和任务停留在 A 交接 B 时。B、C 已按[限定放行记录](M2_2_RELEASE.md)留存结果，不再据此取证。开工以[阶段放行表](ARCHITECTURE.md#genesis-release)为准。
>
> **交接时状态**　A 批次已通过第十轮独立复验（`f38d0bb`，`build/verification/f38d0bb/independent-10c2f2aa/REPORT.md` SHA-256 `abd20f60d029f8415d286226e327bb7e85ae021c16551953d82cf0f9a8e06edd`，五个约定出口全部满足，第九轮退回项全部关闭），随后进入 B 批次。当时 M2.2 整体独立状态仍为 `退回`（尚未通过），D12 真人陌生题未验，D14 尚未完成正式同版独立复现，C 批次、M2.2-AI 与 M2.3 均未启动。
> 本文保留 A 批次开发自验、引用旧证边界与历史退回记录，以及 B 阶段正式取证与去重准备清单。全部开发自验**不替代独立复验、不签署 D01–D14 任一项**；不得将 A 批次通过写成 M2.2 整体通过。

---

## 1. 统一校验覆盖表（完整契约见 [M2_2_AUDIT_CONTRACT.md](M2_2_AUDIT_CONTRACT.md)）

所有严格 M2.2 窗口审核入口统一经 `scripts/check_viewer.py` 的 `session_protocol`、`validate_design_artifact`、`check_design_matches_view`、`_check_present_against_design_doc`、`_check_event_against_design_doc`、`check_authority`、`check_shutdown`、`check_trial_chronology` 共享校验，保留各入口独有的几何、源文件、报告、复算与摘要验证。第九轮退回暴露的三类同根因漏洞（A9-1、A9-2、A9-3）、复验工具缺陷（T1–T3）及旧 `sample-flag` 断言不兼容均已纳入单一真值源统一收口：

| 退回项 / 主题 | 原生写入条件（C++ 依据） | 共享校验规则（单一真值源） | 受影响入口 | 正例 | 反例与首差 |
| --- | --- | --- | --- | --- | --- |
| **A9-1 · 同修订 `hinge_outside_part` 状态一致性** | `main.cpp:86–88,99,125,331–332`、`pivot.cpp:298,350,387–406,437`：`hinged` 档案与 `present` 必写同值严格布尔，`empty`/`part_only` 不写，`commit` 始终写（非 `hinged` 为 `false`，`hinged` 与新修订一致）；未提交草稿与放轴预览不改写正式值 | 初始 `design-r{rev}.json` 在事件循环前加载；`validate_design_artifact` + `_check_present_against_design_doc` + `_check_event_against_design_doc` 逐修订强制校验严格 `bool`、适用态及同版一致，包含 `ready` 前预热帧 #1，按修订独立绑定不覆盖历史 | **P/V/L**、`audit_m22`、`check_m22_legacy`、`check_pivot`、`recheck_m22`（Offline 阶段 4） | `last-good`（111 帧全 `false`）、`delay-900`、多修订 `move(True)→undo(False)` 与草稿/放轴预览 | `hinge-outside`（`false→true`）在 **P/V/L** 均于 **#1** 拒绝（`present.hinge_outside_part expected True from design-r1.json R1, actual False`）；Offline 复打包 `d09_public_suite/design-r3.json` 拒于 **#210**（先于阶段 5 封印）；另覆盖 `0`/`1`/字符串/`null`/缺件与非 `hinged` 禁写单测 |
| **A9-2 · 铰链内部引用完整性（`design.hinge.part_id`）** | `experiment.cpp:42–97,288–291,987`：原生解析器拒绝未解析 `hinge.part_id != part.id`、重复 `hinge.id == part.id`、非法 UTF-8 空白/控制字符 ID 与无效 `pivot_mm`/`axis` | `validate_design_artifact` 校验单零件协议 `design.hinge.part_id == design.part.id`、`hinge.id != part.id`、原生 UTF-8 可见基字符 ID 及有限 `pivot_mm`/非零 `axis`；档案缺件直接报档案与修订，不虚构事件号 | **P/V/L**、`audit_m22`、`check_m22_legacy`、`check_pivot` | `last-good`、`delay-900`、`d09_*` | `hinge-part-id`（`example-01→example-02`）在 **P/V/L** 均拒绝并报 `work-17974093839577606-24240`、`design-r1.json`、`R1`、`design.hinge.part_id`、`example-01`、`example-02`；另覆盖缺失/空白/零宽/控制字符/错型/重复 ID/零轴单测 |
| **A9-3 · 有效设计档三类必写指纹与跨文件一致性** | `main.cpp:46–59,64–76`、`experiment.cpp:314–324,615–668`：`empty`/`part_only`/`hinged` 有效档案必写 `design_fingerprint`、`simulation_fingerprint`、`experiment_fingerprint`（64 位小写 hex）；`start`/`commit`/`edit_begin` 携带同版三指纹；`ready`/`present` 不写；`result` 仅携带来源 `result_experiment_fingerprint` | `validate_design_artifact` 校验三类必写指纹存在性与 64-hex 格式（废除 `if key in doc` 跳过）；`_check_event_against_design_doc` 绑定 `start`/`commit`/`edit_begin`；`check_design_matches_view` 在 V/L 跨核 `design-rN` 与 `view*`；加固 `audit_m22.same` 禁裸 `KeyError`；`ready`/`present` 不强求指纹；迟到 `result` 按来源 `start` 核对 | **P/V/L**、`audit_m22`、`check_m22_legacy`、`check_pivot` | `last-good`、`delay-900`、跨修订迟到 `result`、`invalid` 无档案 | `design-fingerprint-missing` 在 **P/V/L** 均以显式协议诊断拒绝（`design-r1.json R1 missing required design_fingerprint ... actual <missing>`，零裸 `KeyError`、零虚构事件号）；另两项指纹与 `empty`/`part_only`/`hinged` 缺件/错型由单测覆盖（诚实标注未另行实跑另两项外部副本） |
| **T1–T3 · 复验工具真实差量、选择与模块取证** | 第九轮实证 `recheck_m22_targeted.py` 错位放行 #10、正则无数字边界、静态拼模块清单与异常不落盘 | `compute_real_delta`+`verify_mutation_delta` 双模式真算差量；`assert_first_mismatch` 单行精确数字边界；`--group`/`--case`/`--entry`/`--cited-prior` 选择与 6 态 `verdict`；`-I` + `runpy` 采集子进程实际 `sys.modules` 来源与 SHA-256；每案增量落盘并先写回执再清临时目录 | `scripts/recheck_m22_targeted.py` | A9 12 案 + 触发回归 18/18 通过；`last-good-L` 真载 `world_reference` 而负例未强载 | 单测保护 #10 错位、#1+#10 多改、同事件错字段、无语义修改、`event 1` vs `10`/`11`、`19` vs `190`、`7` vs `70`、`<absent>` vs `null`、`bool` vs `int`、非法模块来源与异常回执持久化 |
| **旧断言兼容 · `check_m22_replay.py` `sample-flag`** | 第九轮实证 `d09_heptagon_regression` 改 #7 `ready.sample_mode=true` 已被 P 正确拒于 `ready.design_state`，旧脚本仍找 `sample_mode mismatch` | 新增 `sample_flag_expectation` 与 `evaluate_replay_result`，按精确事件号 #7、结构化关键片段与多运行账本（保留已验、冲突留 `unverified`）判定 | `scripts/check_m22_replay.py` | 真实变异 `d09_heptagon_regression` 经 `change_event` + P + `evaluate_replay_result` 通过 | 单测拒收错事件号（`event 70`）、无关 `sample_mode` 报错、任意 exit 1 及破损多运行账本 |
| **沿用第九轮已验 · R8-1 / R8-2 / R8-3 / 协议分流 / D13 预检** | 见第九轮独立复验报告 `E:\Genesis\build\verification\96fe9f4\independent-f39e6145\REPORT.md`（SHA-256 `cf2d9bd1...`） | 维持既有规则不变；因调整预热期设计档加载时机，本批定向复核 R8-2 `present-no-mode` 与 `design-mode`；其余未受影响项沿用第九轮独立证据（附单测保护） | 同上 | 第九轮 13/13 实入口、4 协议保护、D13 7 文件 13 关系、52 单测 | 本批不重复跑未受影响的 R8-1/R8-3/M2.1 `hz60`/D13 外部命令 |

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

以只读证据根 `E:\G8i-49e11ad\delivery\M22-EVIDENCE.csv` 的 14 项为底稿整理。A 批次第十轮独立复验（`f38d0bb`）已关闭第九轮审核体系退回项并允许启动 B 批次；所有 14 项在进入 B 批次时仍维持**历史独立状态**（D01–D13 未验，D14 仍待 B 正式封包与 C 阶段同版独立复现），M2.2 整体尚未通过。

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
| **本批实跑（开发自验，受测提交 `83192e7`，回执 `build/verification/83192e7/`）** | 1) **核心 12 次真实入口**（`last-good` × P/V/L 3 正，跨入口去重 1 笔 `17974093839577606-24240-1`；**A9-1** `hinge-outside` × P/V/L 3 负命中 #1；**A9-2** `hinge-part-id` × P/V/L 3 负命中 `design-r1.json` R1；**A9-3** `design-fingerprint-missing` × P/V/L 3 负显式缺件无裸 `KeyError`，全部经真实子进程 `sys.modules` 取证）；2) **触发回归 #1（预热加载序变更）**：`present-no-mode-exact-field`（精确命中 #1 `present.sample_mode`）+ `design-mode` × P/V/L（3 负）；3) **触发回归 #5（离线包内置工具变更）**：最小 Offline 打包生成核对（工具锁 + 7 阶段正检 + `#2534` 内容先于二级摘要 + **A9-1** `d09_public_suite/design-r3.json` 阶段 4 拒于 #210）；4) **旧 `sample-flag` 兼容实证**：真实变异 `d09_heptagon_regression` 经 `change_event` + P + `check_m22_replay.evaluate_replay_result`；5) **先红后绿单测**：修前 `96fe9f4` 实测 60 失败 1 通过 → 修后 `83192e7` 5 份 M2.2 测试文件 **238/238** 通过 + `test_architecture_gates.py -k genesis` **2/2** 通过 |
| **引用第九轮及更早独立旧证（未重复跑，附限制）** | 1) **第九轮独立复验**（`build/verification/96fe9f4/independent-f39e6145/REPORT.md`，SHA-256 `cf2d9bd152fe1f4e349ec90a18c285b07378a4741748dfcaba6d82d752df8726`）：R8-1 `start-absent`/`start-empty` 6 次实入口、R8-3 `delay-900`/`delay-990`、M2.1 `hz60`（1 会话、332 事件、3 运行、2 旧入口）与 `stripped-good` 防降级、D13 精简目录 7 文件 13 关系静态预检（本批 `GATE_ROOT_SCRIPTS` 与非标准库依赖未变，另经 `test_m22_delivery.py` 单测复核）；2) R8 独立根 `E:\G8i-49e11ad`、兼容客户端 `f2bf4bb3cc1a`（435 文件）与历史开发包 `E:\G8-r8d14\Genesis-M2.2-df515ca85ee8-D14-Offline.zip`（SHA-256 `eea3bf91...`），仅作工具兼容核验，不代表 B 阶段冻结候选；3) G4 历史无窗/离线记录仅作参考，不代签同版实窗 |
| **合成构造（版本受控单测）** | `tests/test_m22_protocol_integrity.py`（A9-1/2/3、另两项指纹与 `empty`/`part_only`/`hinged`、多修订草稿/撤销重做、跨文件 view 校核、session/work_id、`geometry_revision <= revision`）、`tests/test_m22_targeted_recheck.py`（T1 #10 错位/多改/错字段/无语义修改/数字边界/null vs absent/bool vs int、T2 选择、T3 真实模块取证与崩溃落盘）、`tests/test_m22_replay.py`（旧 `sample-flag` 结构化判定与多运行账本）、`tests/test_m22_display_history.py`、`tests/test_m22_delivery.py` |
| **本批明确未验** | D01–D11 全部同版实窗、D12 真人陌生题、D13 完整实窗/工程/前端/Rust/WGC 回归、全量旧矩阵、冷热性能与录像、任何 Live 窗口测试、独立复验签署 |
| **需授权或前置门禁方可启动** | 1) **A 批次独立复验**：**已通过第十轮独立复验**（`f38d0bb`，`REPORT.md` SHA-256 `abd20f60...`）；2) **B 阶段**：**已正式启动**（一次构建与唯一冻结、同版无窗/实窗/性能/回归/录像取证与八件套封存，停在 C 入口）；3) **C 阶段与 D12 真人**：须 B 正式封存交接后由未参与实现真人与独立验收者完成；4) **M2.2-AI / M2.3**：严禁在 M2.2 D01–D14 全部同版独立签署前启动 |
