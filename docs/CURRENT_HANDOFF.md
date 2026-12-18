# Genesis 当前交接｜M2.6 动力与负载（独立退回）

2026-12-18 · [放行表](ARCHITECTURE.md#genesis-release) · [当前规划](GENESIS_ROADMAP.md#m26) · [冻结工单](M2_6.md) · [ADR-017](DECISIONS.md#adr-017) · [ADR-021](DECISIONS.md#adr-021) · [前置签署](reviews/M2.5.md) · [换机说明](PROJECT_MEMORY.md#move)

**创作和保护均未通过，下一责任角色为 M2.6 开发者。** 本次只记录独立退回，放行表保留开发交付时的「待独立验收」与空签署栏。M3 未启动。集中修复下列四组阻断与实窗测试驱动后再交独立复验。禁止提前开发 M3、M3.1 或恢复 A01–A10。

## 目前能试什么

运行 `& .\build\world_viewer\Genesis.exe --assist off`，用自己搭建的有效平面机构副本按 T 配置输入旋转副、有限转矩和输出阻尼。用 F5 启动、F6 暂停或继续、F7 停止、F9 复位，修改后可撤销重做、保存 v4、退出重开。只覆盖平面刚体、理想固定连接和旋转副、恒转矩及粘性阻尼。请用临时副本，方向损坏的存档可能替换当前作品，断能计功和部分通过结论存在错误。见[操作说明](../apps/world_viewer/README.md#m26)。

## 本轮独立证据

- 实测时本地 HEAD、origin/main 与 GitHub main 均为 `c198164c9a1ac49f388669d4a2a0f68f91886d0e`。相对 `f9035483dad9` 只改 5 份文档。Genesis.exe 与两处 world.dll 摘要符合交接，实窗已核实际加载模块。未修改产品与测试，无待交付的本地代码差异。
- 主仓本机回执 `build/verification/c198164c9a1a/M2.6/independent-review/`。先读 `REPORT.md`、`verdict.json`。清单 `SHA256SUMS.txt` 已逐项核对 423 个文件，清单 SHA-256 为 `6b9e9ee3c19f88f13dc0d924248be47ee036de477d7bc8b0839cb8a31214aa59`。原始回执、临时作品留证与窗口截图不上传。换机需另带这份回执。
- `tests/test_m26_headless.py` 13 项通过，`scripts/recheck_m26.py` 自验返回 true。另独立比对 15 个冻结工况的 90030 帧主半步，主体运动和约束通过。实窗完成同轴与异轴配置、暂停恢复、停止、复位、撤销重做、保存退出重开和迟到结果隔离。四杆重开 4001 帧逐项相同，冻结双摆 2001 帧与 CLI 一致。1 s 额外双摆正确报告超差。v1–v3 兼容、发号、保存故障和普通坏档保护有效。以上结果仅适用于已核对的路径。
- 沿用 [M2.5 独立签署](reviews/M2.5.md)及更早无关通过项。D12、D14 仍未验，不补测。下轮实窗操作须另获当次桌面授权。

## 集中修复与限定复验

1. **R1 非法数值与作品保护（P1、P6）**　`direction=18446744073709551615` 被转成 −1，CLI 实际反向施矩，历史编辑丢失重做，重算指纹的坏档在实窗替换当前作品。数值框还把 `−0.085`（U+2212）提交为正值，把 31 个 0 后接 `12e99` 截成 1。统一拒绝非法、越界和残缺输入，保留作品、修订和历史，验证合法 ±1。见 `archive/direction.json`、`live2/open/`、`live4/space_cut/`。
2. **R2 入口与只读目标（P1、P3、P5）**　CLI 漏检 `trajectory_limits.prescribed_angle_deg`。原生 View 丢弃 `target`，不可达目标与 `target.forced_output_angle_deg` 均可通过。共用校验，拒绝禁用字段，目标须正确评估或明确拒绝，复核目标不改轨迹。见 `guards/summary.json`。
3. **R3 断能计功（C4、P2）**　M1-b、M4-cutoff 在 0.25 s 后的首个零功率帧分别多计约 1.16×10⁻⁵ J、3.95×10⁻⁴ J。主半步均超 10⁻⁶ J。按事件分段，比较断能点、下一帧与末值，检查快照、窗口、汇总、收支和收敛，保留惯性续转。见 `physics/event.json`。
4. **R4 判定（P2、P5）**　M2 转矩 0.0317804 N·m 时全程反转、输入功为负却判正转通过。按冻结条件判动力不足并保留锁止对照。半步 Newton 失败应报 computation_failed，关闭必需半步且主步超差应报 not_checked 并保留超差明细，两者均为 incomplete。见 `physics/M2weak_250.in.json`、`guards/half_solver.input.json`、`guards/unchecked_out.input.json`。
5. **实窗驱动**　`tests/test_m26_window.py` 开门控后 3 项失败。按真实 LiveDriver 接口、位置参数、事件与关闭流程修复，区分延迟和扣留，补齐保存重开、新旧结果、坏档诊断与退出码断言。见 `window.log`、`live_audit.json`。另行授权后以 `GENESIS_WINDOW=1` 执行这 3 项，不接受跳过。

最小复现可从回执中的 `physics/M2weak_250.in.json` 或 `guards/half_solver.input.json` 读取原始字节送入 `build\world\world_release.exe --assembly -`。其余原题、实窗和独立参照操作见回执报告。只复验原题及共用机制的直接影响，不重复已通过的无关项目。统一推送并核实 GitHub main，停在 M2.6 等待独立签署。

## 换机须另带的 M2.2 材料

2026-12-18 负责人[另行批准提前归档](DECISIONS.md#m22-archive-decision)。盘根历史路径按[索引与恢复说明](M2_2_ARCHIVE.md)查找。原机主仓内保留 `build/verification/M2.2/` 的历史归档、`build/verification/3a49f6a0f542/` 的冻结包与原始回执，以及[原判引用](M2_2_RELEASE.md)的其他原件。GitHub 只有文档和摘要。换机前按权限迁移并验证，不能用重建结果替代原件。不得重新建立旧盘根目录或自行清理其他材料。

<a id="update"></a>

## 下次换手怎样更新

替换上方快照，保留本节。旧版用 `git log -- docs/CURRENT_HANDOFF.md` 回查。记录日期、实际受测提交或工作区标识、阶段与工单、本人能试的操作和限制、已验与缺口、证据位置和摘要、下一责任角色、最小复现入口及停点。写明未提交或未推送的必要改动、缺失材料和仍需的授权。只引用已存在的提交，交接文档自己的提交号由 Git 提供。

给不自动读取仓库指令的 Agent，可直接发送这段话。

> 请先读根目录 AGENTS.md，按其中顺序接手 Genesis。核对 Git、放行表、当前工单和独立记录。简述项目目标、现状和缺证、曾经踩过的坑、下一个能亲手试用的成果和停点。保护未提交工作，只执行我本次授权的任务。
