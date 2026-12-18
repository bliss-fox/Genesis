# Genesis 当前交接｜M2.6 动力与负载（R1–R4 修复完成 · 待独立复验）

2026-12-18 · [放行表](ARCHITECTURE.md#genesis-release) · [当前规划](GENESIS_ROADMAP.md#m26) · [冻结工单](M2_6.md) · [ADR-017](DECISIONS.md#adr-017) · [ADR-021](DECISIONS.md#adr-021) · [前置签署](reviews/M2.5.md) · [换机说明](PROJECT_MEMORY.md#move)

**首轮独立退回（`c198164c9a1a` / `3a423dab7cf8`）的 R1–R4 四组阻断与实窗测试驱动已完成一次性共用机制修复、重新构建与定向自验，下一责任角色为 Codex 独立验收者。** 放行表维持 M2.6「待独立验收」与空签署栏 `—`，M3 保持「未启动」。禁止自行签署放行、提前开发 M3 / M3.1 或恢复 A01–A10。

## 目前能试什么

运行 `& .\build\world_viewer\Genesis.exe --assist off`，在自己搭建或打开的有效平面机构中按 `T` 配置输入轴有限转矩、方向（±1）、开关/定时断能与输出轴可调粘性阻尼；按 `F5` 启动、`F6` 暂停/继续、`F7` 停止、`F9` 复位（同时保留 `Space` 按住试动），实时核对角度、转速、实际转矩、输入功率、负载功率与能量收支，修改参数后支持撤销重做、保存 `genesis.work` v4 并离线重开兼容 v1–v3。仅限平面 XY 刚体（`g_z = 0`）、理想旋转副/固定连接、恒定转矩与线性粘性阻尼，无接触摩擦或 M3 签署。见[操作说明](../apps/world_viewer/README.md#m26)。

## 本轮修复与自验证据

- **产品与测试受测提交**：`ae1338469133c06be43543a4c27f5a04f68ac1eb`（基于 `3a423dab7cf8dca30f224b5a50fd5ddf02499cc9` 一次性修复 R1–R4 共用机制与实窗驱动；详情见 [ADR-021 补充](DECISIONS.md#adr-021)）。
- **重新构建产物与 DLL 一致性核对**：
  - `build\world\world.dll` 与 `build\world_viewer\world.dll` SHA-256 完全一致：`D8F5FFEFE02FEB94E1BF64FC37979D094DA5E92F9B86CC08E917C54695B13849`
  - `build\world_viewer\Genesis.exe` SHA-256：`37EB9530306E970897519D3B0D5A1395CD8E08C7EAE71D14FF6BB387EED5F53F`
- **R1–R4 与原始反例逐项自验结果**（开发自验，不可代签）：
  1. **R1（P1、P6）**：`strict_int64` 统一拒绝 `direction = 18446744073709551615` / `9223372036854775808`（覆盖 CLI、View、History 保留重做分支、v4 重算指纹坏档与实窗打开）；共用 `apps/world_viewer/numeric_edit.hpp` 归一化 `U+2212` 负号并消除 32 字节静默截断，实窗实时拒绝 `−0.085` 与 `0×31 + 12e99` 且修订号不变。原始坏档 `build/verification/c198164c9a1a/M2.6/independent-review/archive/counterexample-direction-18446744073709551615.genesis.json` 加载明确拒绝。
  2. **R2（P1、P3、P5）**：共用 `validate_trajectory_limits_json` 使 CLI 与 View 统一拒绝 `trajectory_limits.prescribed_angle_deg`（原始 `guards/hidden_field.input.json` 退出码 `1`、`incomplete`）；`normalize_sim_wrapper` 严格校验并透传 `target`，原生 View 对不可达目标正确报 `target_not_met / failed`，对 `target.forced_output_angle_deg` 明确拒绝，无目标/可达/不可达三组快照逐字节一致。
  3. **R3（C4、P2）**：共用 `world.hpp::integrate_drive_step_work_j` 在 `cutoff_time_s` 处严格分段积分；M1-b 与 M4-cutoff 主步（250 μs）与半步（125 μs）在断能后首帧与末值输入功增量为 `0.0 J`，与恒转矩角位移功及独立分段复算偏差均 $\le 10^{-6}\,\text{J}$，保留真实惯性续转及原有能量收支与半步收敛界。
  4. **R4（P2、P5）**：移除未冻结 `-0.1°` 反转门槛，原始 `physics/M2weak_250.in.json`（`0.0317804 N·m`）及短时反转对照正确报 `reversed / insufficient_power / failed` 且 `physics_status == "passed"`，M5 锁死仍报 `stalled / insufficient_power / failed`；原始 `guards/half_solver.input.json`（主步完成、半步 Newton 失败）正确报 `computation_failed / incomplete`（退出码 `1`）；原始 `guards/unchecked_out.input.json`（关闭半步且收紧能量容差）正确报 `not_checked / incomplete`（退出码 `1`）并完整保留 `violations: ["energy_fraction"]` 与 `unchecked_required_checks: ["half_step", "convergence"]`。
- **实际执行命令与结果**：
  - `.\.venv\Scripts\python.exe -B -m pytest tests/test_m26_headless.py -p no:cacheprovider -v` → **17 passed in 14.63s**（含 R1–R4 新增反例）；
  - `.\.venv\Scripts\python.exe -B scripts/recheck_m26.py` → 退出码 `0`，`"overall_passed": true`（含 `R1_R4_independent_review_blockers.passed == true`）；
  - 直接回归 `.\.venv\Scripts\python.exe -B -m pytest tests/test_m23_headless.py tests/test_m24_headless.py tests/test_m25_headless.py tests/test_architecture_gates.py -k "m23 or m24 or m25 or test_gate_genesis" -p no:cacheprovider -q` → **54 passed in 11.93s**；
  - 获当次桌面授权后实窗执行 `$env:GENESIS_WINDOW='1'; .\.venv\Scripts\python.exe -B -m pytest tests/test_m26_window.py -p no:cacheprovider -v -ra --tb=short` → **3 passed in 28.81s**（零跳过，不录屏不录音；覆盖四杆 v4 重开、`T` 面板拒绝 `U+2212` 与超长输入并提交 `0.06 N·m`、`F5/F6/F7/F9` 暂停恢复停复、`Z/Y` 撤销重做、`save_work` 保存 v4 退出后离线重开再解、`--delay-result-ms 1500` 迟到结果撤权 `applied=False` 与新结果 `applied=True`、普通坏档与 R1 超大方向坏档均进 `invalid` 写 `error.json` 且退出 `1`）。
- **沿用与未覆盖边界**：
  - 沿用首轮独立复验（`build/verification/c198164c9a1a/M2.6/independent-review/`，清单 SHA-256 `6b9e9ee3c19f88f13dc0d924248be47ee036de477d7bc8b0839cb8a31214aa59`）已通过的其他物理、创作、v1–v3 存档及 [M2.5 独立签署](reviews/M2.5.md) 有效证据；D12、D14 仍未验、不补测。
  - 后续由 Codex 独立复验时，任何新桌面实窗操作须另获当次授权。

## 下一项独立复验与停点

1. **限定复验入口（Codex 独立复验）**：
   - 无窗口复核：`.\.venv\Scripts\python.exe -B scripts\recheck_m26.py` 及 `.\.venv\Scripts\python.exe -B -m pytest tests/test_m26_headless.py -p no:cacheprovider -v`
   - 原始反例回放：将 `build/verification/c198164c9a1a/M2.6/independent-review/` 下 `guards/hidden_field.input.json`、`physics/M2weak_250.in.json`、`guards/half_solver.input.json`、`guards/unchecked_out.input.json` 送入 `build\world\world_release.exe --assembly -`，并用 `world_m26_contract.exe` / 实窗验证 `archive/counterexample-direction-18446744073709551615.genesis.json`
   - 实窗用例（另获当次授权后）：`$env:GENESIS_WINDOW='1'; .\.venv\Scripts\python.exe -B -m pytest tests/test_m26_window.py -p no:cacheprovider -v -ra`
2. **停点**：停在 **M2.6 待独立复验**，等待 Codex 对 R1–R4 与实窗驱动复核后决定放行或退回；**M2.6 独立签署前严禁启动 M3、M3.1 或恢复 M2.2-AI**。

## 换机须另带的 M2.2 材料

2026-12-18 负责人[另行批准提前归档](DECISIONS.md#m22-archive-decision)。盘根历史路径按[索引与恢复说明](M2_2_ARCHIVE.md)查找。原机主仓内保留 `build/verification/M2.2/` 的历史归档、`build/verification/3a49f6a0f542/` 的冻结包与原始回执，以及[原判引用](M2_2_RELEASE.md)的其他原件。GitHub 只有文档和摘要。换机前按权限迁移并验证，不能用重建结果替代原件。不得重新建立旧盘根目录或自行清理其他材料。

<a id="update"></a>

## 下次换手怎样更新

替换上方快照，保留本节。旧版用 `git log -- docs/CURRENT_HANDOFF.md` 回查。记录日期、实际受测提交或工作区标识、阶段与工单、本人能试的操作和限制、已验与缺口、证据位置和摘要、下一责任角色、最小复现入口及停点。写明未提交或未推送的必要改动、缺失材料和仍需的授权。只引用已存在的提交，交接文档自己的提交号由 Git 提供。

给不自动读取仓库指令的 Agent，可直接发送这段话。

> 请先读根目录 AGENTS.md，按其中顺序接手 Genesis。核对 Git、放行表、当前工单和独立记录。简述项目目标、现状和缺证、曾经踩过的坑、下一个能亲手试用的成果和停点。保护未提交工作，只执行我本次授权的任务。
