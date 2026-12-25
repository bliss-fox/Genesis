# Genesis 当前交接｜M3 首台机械（任务书与工具已冻结，四项待创作者现场操作与独立复算）

2026-12-25 · [M3 冻结任务书](M3.md) · [阶段放行表](ARCHITECTURE.md#genesis-release) · [当前规划](GENESIS_ROADMAP.md#m3) · [ADR-017](DECISIONS.md#adr-017) · [ADR-021](DECISIONS.md#adr-021) · [ADR-022](DECISIONS.md#adr-022) · [验证工具索引](VERIFICATION_TOOLS.md) · [M2.6 独立签署](reviews/M2.6.md) · [换机说明](PROJECT_MEMORY.md#move)

**M2.6 创作与保护均通过，已进入 M3。** 近期目标是由创作者本人关闭 AI，从空台造出一台未经预设、能带载完成任务的机械。M3 的亲手创造、带载运行、因果对照、重开再改四项均待现场核验。

**已推送基线与本轮工程加固**：2026-12-23 完成的 ADR-022 瘦身基线（`69e4fc3`）与 2026-12-24 经负责人批准实施的审查问题清单修复与工程加固（`c0260ff`、`6cdbdd5`、`7577d6a` 及本交接提交）按授权同步至 `origin/main`（本次实窗操作许可随本轮结束，后续桌面操作或录制须另获许可）。原 M2.6 独立签署继续严格归属 `2cbd2aaa4d52`。
- **P1 缺陷与契约加固（`c0260ff`）**：修复 `apps/world_viewer/main.cpp` 中 M2.6 动力/负载面板漏接 `VK_PACKET -> TranslateMessage`、退出清理漏调 `close_power_load_panel("close")` 及 `MessageBoxA` 中文乱码（迁至 `runtime.cpp` `show_error_box` `MessageBoxW`）；修复 `apps/world_viewer/trial.hpp` 中 `primary_finished` 在写入/取消检查前提前置位的竞态及 `read_latest()` 第 0 帧跳过与下溢风险（增设无窗口 `world_trial_contract.exe` 与 `tests/test_trial_channel.py`）；在 `document.hpp` / `strict_json.cpp` / `view.cpp` 为 C++ 严格 JSON 补齐重复键拦截（含 `\uXXXX` 转义等价）、128 层嵌套深度上限与 64 MiB 字节上限，与 Python `tests/harness/strict_json.py` 对齐。
- **HUD、门禁、CI 与构建加固（`6cdbdd5`）**：补齐 `apps/world_viewer/hud.cpp` `kWarmup` 缺失的 113 个现役汉字并增加中文字体回退链；在 `tests/test_architecture_gates.py` 扩展零 GPLv3 门禁覆盖 Genesis CMake/构建脚本，并增设 HUD 字形预热、M2.6 `VK_PACKET`/退出接线、复验脚本 300 行棘轮、CMake `/W4` 与 `check_env.py` 纯 JSON 门禁；为 `native/world` 与 `apps/world_viewer` 开启 `/W4 /permissive- /external:W0`，为 `asm_kernel` Eigen FetchContent 补齐 SHA-256，支持 `build_viewer.ps1` 自动探测 Windows SDK 及 `.conda` 许可回退；静默 `scripts/check_env.py` Warp 横幅并新增 `genesis_native` 体检；新增轻量 `.github/workflows/ci-gates.yml`；修复 `apps/desktop/src-tauri/src/sidecar.rs` 开发态优先 `packages/engine/src` 避免误载过时 `resources/engine/`。
- **轻量重构与并发加固（`7577d6a`）**：`hud_frame.hpp` 匿名命名空间改 `inline`；导出 `world::work_archive_format_version` 消除 `work_io.cpp` 重复推导；`connections.cpp` 递归 Tarjan DFS 改显式栈迭代；`geometry.cpp` 多边形边对求交增设 AABB 预筛；`shm.rs` 通过 `Arc<CachedShmView>` 移出全局锁内 1ms 重试睡眠。
- **本轮实测与清理回执**：无窗口全量 `pytest` **422 passed, 116 skipped, 0 failed**（含 27/27 架构门禁）；获本轮桌面授权（不录像）跑通 `GENESIS_WINDOW=1` 定向实窗回归 **13 passed, 0 failed**（`test_m26_window.py` 3/3、`test_m25_window.py` 3/3、`test_pivot_text.py` 7/7）；Rust `cargo test` 通过，前端 `tsc` 0 错误且 `npm test` 32/32 通过。按 `AGENTS.md` 核实后移除 5 个零独有提交的 `codex/m22-r4..r8` worktree 与分支、过时 `resources/engine/`、`build/world-smoke/` 与 `.github/modernize/`（释放 C 盘 ~4.34 GB、E 盘 9 MB）；`build/verification/`、`ai-01` 及含取证原件或 NTFS 链接的其余 `build/` 历史目录完整保留。
- **2026-12-25 M3 创作者首试交互阻断修复与代码审查收口（本地未提交工作区，待授权提交并冻结）**：修复 `apps/world_viewer` 斜视连接拾取视差错位（新增 `Viewport::pick_assembly_face` 正交投中面）、`picked == other_pid` 误拒、连接编辑态吞噬 `1`/`Home`/`F` 视角键，重构自由连接为「空连接按 `J` 直达选点 + 重叠区 1 击落销 + 分开 2 击自动互换机架/已连件并勾选可见对齐」，新增动力负载 3D 视口直接点旋转副绑轴、草图 `R` 两点画矩形与 `Shift` 15°/正交吸附、从当前权威设计继承同作品材料、双击零件进 `G` 编辑及中键拖动平移视角；并完成只读代码审查全部 7 项 P1（`camera_dragging()` 统一平移守卫与 `drag_last_y` 复位、矩形模式校验失败/`E` 输入/返回草图保护、去跨作品缓存防污染、撤销离装配自动清 `conn_ui`/`power_load_ui`、面板打开期间双击防误退、悬停与点击共用 `resolve_connection_pick`、动力悬停外环前置防遮挡）及 6 项 P2 与手测会话既有连接改 A 点自动对齐修复；`world.dll` 与 `world_release.exe` 零改动。
- **现行本机构建产物哈希（已随本次审查修复全量重编更新）**：`build/world/world.dll` 与 `build/world_viewer/world.dll` 均为 `5b337b63e1e340b832015826516cbfd3e94c3ae18b8780a95b4a3cf736989b12`；`build/world_viewer/Genesis.exe` 为 `551b985087a601bb3455272eff369fc3f0633ce982844eaebd57c4212b8252dc`；`build/world/world_release.exe` 为 `b1d6920dadd11023a83d1dde1cd467a2fa0676069e921ba45330307ba2ee7843`；`build/world/world_trial_contract.exe` 为 `646e3e7eeacf0e3941adbbd836421b880e5332bb266ab130c4a0e06daadc2585`。ADR-022 重构对照证据仍保留在 `build/verification/aaad711/`。M2.6 原独立签署仍归属 `2cbd2aaa4d52`。

## 下一项本人操作与停点

下一责任角色为项目负责人和创作者本人。2026-12-25 已按负责人拍板在 [M3 冻结任务书](M3.md)中正式冻结：采用 `07b3625` 物理内核（`world.dll` / `world_release.exe` 未变）配上述最新 `Genesis.exe` 哈希、经典首题（有限转矩单向转动输入带动另一根输出轴克服粘性阻尼往复摆动，零机构预设）、空台默认 `1.0 s / 250 μs` 标准档量化判据（$c \ge 0.01\,\text{N}\cdot\text{m}\cdot\text{s/rad}$、输入单向 $\ge 360^\circ$ 无反转、输出摆幅 $\ge 30^\circ$ 且双向累计行程 $S_+, S_- \ge 30^\circ$ 完整往复、$W_{\text{load}} \ge 0.05\,\text{J}$）、通用四层独立复算及标准离线证据边界（不录屏）。本人自行决定结构、尺寸、连接、力源与负载。

- 在仓库根目录标准启动 `& .\build\world_viewer\Genesis.exe --assist off`（不加 `--out`，由程序自动把会话原件写入 `build\world_viewer\sessions\<session>\`），从空台开始。可用 [原生操作说明](../apps/world_viewer/README.md#m26)了解通用工具。
- 按 [M3 冻结任务书](M3.md)完成四项闭环（`亲手创造`、`带载运行`、`因果对照`、`重开再改`），保留可编辑作品 `genesis.work` v4、会话原件（`events.jsonl`、`design-r*.json`、`run-*.json`）与本人书面确认/差异解释至本机 `build/verification/07b3625b91bf/M3/`。由独立验收者复算。本人确认与物理复算缺一不可。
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
