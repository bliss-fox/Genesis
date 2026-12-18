# Genesis 当前交接｜M2.6 动力与负载（待独立验收）

2026-12-18 · [放行表](ARCHITECTURE.md#genesis-release) · [当前规划](GENESIS_ROADMAP.md#m26) · [冻结工单](M2_6.md) · [ADR-021](DECISIONS.md#adr-021) · [前置签署](reviews/M2.5.md) · [换机说明](PROJECT_MEMORY.md#move)

**M2.6 动力与负载已完成开发自验并登记为「待独立验收」，M3 保持未启动。** 下一责任角色为 **Codex 独立验收者**。严禁开发自签、提前开发 M3 / M3.1（接触与摩擦）或恢复 M2.2-AI（A01–A10）。本轮严格沿用 [M2.5](reviews/M2.5.md) 及此前全部有效证据。

## 创作者现在可以试什么

在匹配构建的仓库根目录运行 `& .\build\world_viewer\Genesis.exe --assist off`（操作说明见 [apps/world_viewer/README.md#m26](../apps/world_viewer/README.md#m26)）：

1. 从空台画多件、设机架（`M`）并用 `J` 建立有效旋转副与固定连接，或按 `Ctrl+O` 打开既有 v1/v2/v3/v4 作品；
2. 按 **`T`** 打开右侧动力与负载面板，任选有效旋转副配置有限转矩、方向（`+1`/`-1`）、通断/定时断能（`cutoff_time_s`）及输出轴可调粘性阻尼，按 `Enter` 单笔原子提交（`Esc` 取消零污染，`Z`/`Y` 撤销重做）；
3. 按 **`F5` 启动、`F6` 暂停/继续、`F7` 停止、`F9` 复位**（亦保留 M2.5 按住 `Space` 试动），实时查看右侧输入/输出轴角度、转速（rad/s & rpm）、实际转矩、输入功率、负载功率与能量收支残差；复位后同初态改转矩、断能或阻尼即可重新求解对比；
4. 按 `Ctrl+S` 保存为 `genesis.work` v4（不含动力/负载继续写 v1–v3），彻底退出后离线重开继续编辑与重算。

**当前限制**：仅限平面 XY 刚体（`g_z = 0`）、理想 `±Z` 旋转副/固定连接、恒定有限转矩（含可选定时断能）与线性粘性阻尼；不含接触碰撞、干摩擦（M3.1）、柔性体或电机特性曲线。开发自验与试用体验均不替代独立放行。

## 已确认的版本与证据

- **产品与测试受测提交**：`f9035483dad901286537e1503ff4850e41a60c4f`（基于 M2.5 独立通过基线 `aeab5ae27269` / 文档签署 `516bcf580e8a`；内核与冻结工单提交 `b011a06`）。
- **本机构建产物与二进制一致校验**：
  - `build\world\world.dll` 与 `build\world_viewer\world.dll` SHA-256 完全一致：`61E12FA05E786CBA057FC5AF513BD34C8E1FA288A21783B01E4C5379947EFF79`
  - `build\world_viewer\Genesis.exe` SHA-256：`27B271C747E251C36D57FD04034DE2E44B2BA87921234535276CF8B6E89D6C0E`
- **已验证项（无窗口独立自验与直接受影响回归）**：
  - `.\.venv\Scripts\python.exe -B -m pytest tests/test_m26_headless.py -p no:cacheprovider -v` → **13 passed**（完整覆盖 C1–C5 与 P1–P6：M1-a 精确解析、M1-b 断能惯性续转、M2 五组同初态对照、M3 2-DOF 双摆浮动阻尼、M4 1-DOF 闭环四杆六组对照及目标不变性逐字节一致、M5 0-DOF 锁死停滞、24+ 非法参数/错轴拒绝、七态 P5 结论、v4 篡改矩阵与 v1–v3 兼容）；
  - `.\.venv\Scripts\python.exe -B scripts/recheck_m26.py` → **`"overall_passed": true`**（纯 Python `Fraction` + 解析/10 μs RK4 参照，M4 闭环四杆最大转角误差 `0.0068°` ≤ `0.35°`、质心误差 `0.0033 mm` ≤ `0.35 mm`、能量相对误差 `< 6e-6` ≤ `0.5%`、主半步能量残差收敛比 `~0.25` ≤ `0.70`、源码审计零 `ChLinkMotorRotationAngle`/`ChLinkMotorRotationSpeed` 或硬编码机构）；
  - 直接受影响回归 `.\.venv\Scripts\python.exe -B -m pytest tests/test_m23_headless.py tests/test_m24_headless.py tests/test_m25_headless.py tests/test_m26_window.py -p no:cacheprovider -q` → **50 passed, 3 skipped**（`test_m26_window.py` 3 项按 `GENESIS_WINDOW=1` 门控跳过）；
  - 架构门禁 `.\.venv\Scripts\python.exe -B -m pytest tests/test_architecture_gates.py -k test_gate_genesis -p no:cacheprovider -q` → **4 passed**。
- **未验证缺口与授权边界**：
  - **实窗自动化测试（`tests/test_m26_window.py`）尚未执行**：需另获当次桌面授权后以 `$env:GENESIS_WINDOW='1'` 运行；
  - **Codex 独立复验尚未执行**：独立放行记录栏保持 `—`，M2.6 尚未通过；
  - 沿用证据：[M2.5 独立签署](reviews/M2.5.md)（`aeab5ae27269`）及更早 M2.4/M2.3/M2.2-AI-S1 签署原件位置与摘要不变；M2.2 的 D12、D14 仍保留未验、不补测。

## 下一项独立复验与停点

1. **最小复现入口（Codex 独立复验）**：
   - 无窗口独立复算与存档核验：`.\.venv\Scripts\python.exe -B scripts\recheck_m26.py` 与 `.\.venv\Scripts\python.exe -B -m pytest tests/test_m26_headless.py -p no:cacheprovider -v`
   - 单个存档独立检查：`.\.venv\Scripts\python.exe -B scripts\recheck_m26.py --inspect-archive "<路径>.genesis.json"`
   - 实窗复验（另获当次桌面授权后）：`$env:GENESIS_WINDOW='1'; .\.venv\Scripts\python.exe -B -m pytest tests/test_m26_window.py -p no:cacheprovider -v`
2. **停点**：等待 Codex 对 M2.6 创作（C1–C5）与保护（P1–P6）两出口独立复验并出具 `docs/reviews/M2.6.md`。**M2.6 独立签署通过前严禁启动 M3，禁止提前开发 M3.1 接触碰撞/摩擦或恢复 M2.2-AI。**

## 换机须另带的 M2.2 材料

2026-12-18 负责人[另行批准提前归档](DECISIONS.md#m22-archive-decision)。盘根历史路径按[索引与恢复说明](M2_2_ARCHIVE.md)查找。原机主仓内保留 `build/verification/M2.2/` 的历史归档、`build/verification/3a49f6a0f542/` 的冻结包与原始回执，以及[原判引用](M2_2_RELEASE.md)的其他原件。GitHub 只有文档和摘要。换机前按权限迁移并验证，不能用重建结果替代原件。不得重新建立旧盘根目录或自行清理其他材料。

<a id="update"></a>

## 下次换手怎样更新

替换上方快照，保留本节。旧版用 `git log -- docs/CURRENT_HANDOFF.md` 回查。记录日期、实际受测提交或工作区标识、阶段与工单、本人能试的操作和限制、已验与缺口、证据位置和摘要、下一责任角色、最小复现入口及停点。写明未提交或未推送的必要改动、缺失材料和仍需的授权。只引用已存在的提交，交接文档自己的提交号由 Git 提供。

给不自动读取仓库指令的 Agent，可直接发送这段话。

> 请先读根目录 AGENTS.md，按其中顺序接手 Genesis。核对 Git、放行表、当前工单和独立记录。简述项目目标、现状和缺证、曾经踩过的坑、下一个能亲手试用的成果和停点。保护未提交工作，只执行我本次授权的任务。
