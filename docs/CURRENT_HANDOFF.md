# Genesis 当前交接｜M3 首台机械（已进入，四项待验；M3 冻结前结构瘦身完成）

2026-12-23 · [阶段放行表](ARCHITECTURE.md#genesis-release) · [当前规划](GENESIS_ROADMAP.md#m3) · [ADR-017](DECISIONS.md#adr-017) · [ADR-021](DECISIONS.md#adr-021) · [ADR-022](DECISIONS.md#adr-022) · [验证工具索引](VERIFICATION_TOOLS.md) · [M2.6 独立签署](reviews/M2.6.md) · [换机说明](PROJECT_MEMORY.md#move)

**M2.6 创作与保护均通过，已进入 M3。** 近期目标是由创作者本人关闭 AI，从空台造出一台未经预设、能带载完成任务的机械。M3 的亲手创造、带载运行、因果对照、重开再改四项均待现场核验。

**本次移交完成 M3 冻结前的无行为改动瘦身（[ADR-022](DECISIONS.md#adr-022)）。** 经负责人授权执行三项只重组、不改行为的工程整理（均已本地提交在 `main`，尚未推送 `origin/main`，推前需另获授权）：
- `d393ca6`：将 `native/world/src/experiment.cpp`（4,872 行）机械拆分为 9 个内聚单元与 `experiment_internal.hpp`，所有 592 次 `world_release.exe` 及 8 个 `world_*_contract.exe` 交互与 `aaad711` 签核二进制逐字节一致（掩码 55 个 `run_id`/`task_id`/`candidate_id`/`wall_ms`/`cancel_response_ms` 字段后 0 差异）。
- `af4b68a`：将 `apps/world_viewer/hud.cpp`（2,415 行，`Client::Compose()` ~2,350 行）拆为 `hud.cpp`（83 行）与 5 个绘制阶段文件及 `hud_frame.hpp`/`hud_frame_locals.inc`，并增设 `test_gate_genesis_source_files_stay_reviewable`（1,200 行上限与既有 4 文件棘轮）。获本轮桌面授权（不录像）完成 1280×800 像素对照（10 组确定性 HUD 状态与 `aaad711` 签核 `Genesis.exe` 0 像素差异）及 M2.3–M2.6 实窗回归。
- `cb3c09a`：抽出 `tests/harness/`（9 模块、1,502 行），改写全部现役产品测试及 `scripts/exercise_m22_ai_stage1.py`；退役 33 个已结项的 M2.1c/M2.2 专用脚本（14,588 行）与 8 个纯工具自测文件（3,190 行），保留 `recheck_m22_ai_stage1.py`/`exercise_m22_ai_stage1.py` 与 `recheck_m23..m26.py`。全量无窗 `pytest` 412 passed、116 skipped、0 failed、0 errors（与基线差异逐项对账，526 个共用用例 0 变化）。
- 现行本机构建产物哈希（`cb3c09a` / 与 `af4b68a` 同源产物）：`build/world/world.dll` 与 `build/world_viewer/world.dll` 均为 `ac45e7481682bac813a69fbebe95ab656523b88c99521ae4d7d51c46a44f364e`；`build/world_viewer/Genesis.exe` 为 `6dacc0dd94d2ee4b5488ba57afbe8ade16036b33e494a1f4783d7c1a1faaeaa7`；`build/world/world_release.exe` 为 `d243dc199f3595b7b362c25c5e47164649171042ccf5307257c473313398c264`。重构等价证据与 `aaad711` 签核二进制对照副本保存在本机 `build/verification/aaad711/refactor-baseline/` 与 `build/verification/aaad711/refactor-split/`。M2.6 原独立签署仍归属 `2cbd2aaa4d52`。

## 下一项本人操作与停点

下一责任角色为项目负责人和创作者本人。正式取数前，按[规划](GENESIS_ROADMAP.md#m3)冻结通用工具（如采用重构后二进制须登记上述新哈希）、功能目标、负载、可测输出、周期与时长、主半步、误差界和独立参照。本人自行决定结构、尺寸、连接、力源与负载。现场只提供功能目标，不预给机构或解法。

- 在仓库根目录运行 `& .\build\world_viewer\Genesis.exe --assist off`，从空台开始。可用 [原生操作说明](../apps/world_viewer/README.md#m26)了解通用工具。
- 保留可编辑作品、初态、动力及负载、修订和原始步进记录。本人改变一处连接位置或负载并说明差异，保留断能或动力不足对照，保存退出后离线重开再改。由独立验收者复算。本人确认与物理复算缺一不可。
- 窗口自动输入和预制机构不能替代 M3 本人操作。本轮 ADR-022 实窗对照授权已随本轮结束。后续桌面操作、录制与推送 `origin/main` 须另获许可，私有作品与录像留本机。
- 目前限平面刚体、理想固定连接与旋转副、有限恒转矩和粘性阻尼。M3 未通过前停在本阶段，不提前开发 M3.1 接触与摩擦，不恢复完整 A01–A10。D12、D14 保留未验，不补测或清理。

## 已验版本和复现入口

- [M2.6 冻结工单](M2_6.md)受测提交 `2cbd2aaa4d52cf685e8bbad57738e5f504d3eb54`，当时 HEAD、origin/main 与 GitHub main 三方一致。产品和测试来自 `ae1338469133`。两处 world.dll、Genesis.exe、命令行产物哈希见[独立记录](reviews/M2.6.md)。
- 首轮 `c198164c9a1a` 的 R1–R4 和实窗驱动问题已关闭。定向无窗 4 项、实窗 3 项通过，独立回放覆盖非法方向和数值、坏档保护、目标隔离、断能分段计功及结果分级。四杆保存重开后 1201 帧一致。沿用未受影响的物理、存档和旧阶段证据。命令及适用边界见[独立签署](reviews/M2.6.md)，无须例行重跑。
- 本机回执在 `build/verification/2cbd2aaa4d52/M2.6/independent-review/`。先读 `REPORT.md` 和 `verdict.json`。235 项清单 `SHA256SUMS.txt` 的 SHA-256 为 `bce1222edc01f42c73a7e4103d68a1a2ecea51af06606607f2fd4bea9aef4d2e`。移机另带 `build/verification/c198164c9a1a/M2.6/independent-review/` 的首轮 423 项原件，两份清单均已核实。GitHub 只保留签署与摘要。
- 已退役的 M2.1c/M2.2 专用脚本与纯工具自测按[验证工具索引](VERIFICATION_TOOLS.md)从 `af4b68a7a06edc0caf8c9e29ab187728ff92d684`（或对应冻结提交）用 `git archive` 取出至系统临时目录复现。

## 换机须另带的 M2.2 材料

2026-12-18 负责人[另行批准提前归档](DECISIONS.md#m22-archive-decision)。盘根历史路径按[索引与恢复说明](M2_2_ARCHIVE.md)查找。原机主仓内保留 `build/verification/M2.2/` 的历史归档、`build/verification/3a49f6a0f542/` 的冻结包与原始回执，以及[原判引用](M2_2_RELEASE.md)的其他原件。GitHub 只有文档和摘要。换机前按权限迁移并验证，不能用重建结果替代原件。不得重新建立旧盘根目录或自行清理其他材料。

<a id="update"></a>

## 下次换手怎样更新

替换上方快照，保留本节。旧版用 `git log -- docs/CURRENT_HANDOFF.md` 回查。记录日期、实际受测提交或工作区标识、阶段与工单、本人能试的操作和限制、已验与缺口、证据位置和摘要、下一责任角色、最小复现入口及停点。写明未提交或未推送的必要改动、缺失材料和仍需的授权。只引用已存在的提交，交接文档自己的提交号由 Git 提供。

给不自动读取仓库指令的 Agent，可直接发送这段话。

> 请先读根目录 AGENTS.md，按其中顺序接手 Genesis。核对 Git、放行表、当前工单和独立记录。简述项目目标、现状和缺证、曾经踩过的坑、下一个能亲手试用的成果和停点。保护未提交工作，只执行我本次授权的任务。
