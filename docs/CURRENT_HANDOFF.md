# Genesis 当前交接｜M2.5 自由连接待独立验收

2026-12-18 · 产品与测试基线 `82c244bbecccae50e5df5511a336c6c969cb353e` · [放行表](ARCHITECTURE.md#genesis-release) · [当期工单](M2_5.md) · [换机说明](PROJECT_MEMORY.md#move)

**下一项工作是核对 M2.5 修复后的实窗证据。M2.6 未启动。** 本页记录交接时点，不授予开发、桌面或签署权限。先读[接手约定](../AGENTS.md)，用 `git log --oneline 82c244bbeccc..HEAD` 和 `git diff --stat 82c244bbeccc HEAD` 查后续变化。若放行表已有新签署，转到新工单并更新本页，勿重复执行下列旧任务。

## 创作者现在可以试什么

近期目标是 [M3 首台非预设带载机械](PROJECT_VISION.md)。[M2.3 单件编辑](reviews/M2.3.md)和 [M2.4 多件装配](reviews/M2.4.md)已独立通过。本次候选让人关掉 AI，从空台造多件、选机架、选两件的局部点，新建或拆改固定连接和旋转副。按住空格看重力试动，松开复位。保存、退出、重开，再改连接重算。详见[试用步骤](../apps/world_viewer/README.md#m25)。

已有匹配构建时，创作者在仓库根目录运行 `& .\build\world_viewer\Genesis.exe --assist off`。范围限平面理想关节和重力试动。动力、负载与功率核算留给 M2.6。重力下的运动不能证明已经带载传力。

## 接到哪一步

- **正式状态。** [ADR-020](DECISIONS.md#adr-020) 和[工单](GENESIS_ROADMAP.md#m25)规定创作 C1–C6、保护 P1–P6 两个出口。放行表尚无 M2.5 独立签署。M2.2 的 D12、D14 保留未验，不补测、不清理。完整 AI 的 A01–A10 暂缓至 M3 通过后。
- **旧证据。** `384051188b19` 首轮两个出口均未通过。本机后续工作区复验记录 R1 试动与撤权、R2 机架和半步、R3 存档与发号、R4 批量连接重验的产品反例通过。仓库双摆实窗用例当时未完成厚度编辑，隔离驱动通过不能代签。
- **已提交增量。** `b5c4c1f`、`1316d96`、`82c244b` 依次提交引擎、窗口、反例与驱动修改，已在 GitHub 的 `main` 核对。交接时没有未提交的产品改动。对照下面第二份回执的 `last.json`，15 项 Git 对象中 14 项与 `82c244b` 一致，只有[实窗测试驱动](../tests/test_m25_window.py)不同。原机 5 项产物摘要匹配该记录。文件核对没有验证新版实窗行为。

**原机证据索引**　以下目录位于 `build/verification/384051188b19/M2.5/`，各含 `REPORT.md`、`verdict.json` 和清单。第二份按未提交工作区取证，不能归作旧基线或新提交的整版验收。

| 目录 | SHA256SUMS.txt 的 SHA-256 |
| --- | --- |
| `independent-review/` | `0af27f18fae2df5cbe09eb5880fb616db1a5a1e2e743f41cbf651a218a262b73` |
| `local-repair-4fe56a879fa1/` | `23e23aab6c8f28fd8e63f52b4fedfa4463ad4aff0b53d9152637ca48f5663729` |

## 下一步与停点

1. 独立验收者核对候选、原回执和实际加载的产物。原件缺失时按[换机说明](PROJECT_MEMORY.md#move)定位，列明缺口。能沿用的结论标出版本和理由，变化部分按影响补证。
2. 若产品与旧证据仍适用，优先补双摆延迟撤权和共用助手直接影响的断言。另获当次桌面授权后，在已准备好实窗依赖和同版构建的新 PowerShell 会话执行下列定向检查。核对改厚度确实递增修订，旧结果完成但未应用，新版结果生效，试动及复位均真实可见。未执行或跳过均留作未验。

~~~powershell
$env:GENESIS_WINDOW = '1'
& .\.venv\Scripts\python.exe -B -m pytest tests/test_m25_window.py::test_m25_window_single_double_pendulum_and_delayed_result_revocation -p no:cacheprovider -v -ra
~~~

3. 依据完整工单汇总两个出口。若有阻断，集中记录原题、影响和停点。只有独立验收者签署两项并更新放行表后才可进入 M2.6。开发自验、本文和门禁不能代签。

<a id="update"></a>

## 下次换手怎样更新

替换上方快照，保留本节。旧版用 `git log -- docs/CURRENT_HANDOFF.md` 回查。记录日期、实际受测提交或工作区标识、阶段与工单、本人能试的操作和限制、已验与缺口、证据位置和摘要、下一责任角色、最小复现入口及停点。写明未提交或未推送的必要改动、缺失材料和仍需的授权。只引用已存在的提交，交接文档自己的提交号由 Git 提供。

给不自动读取仓库指令的 Agent，可直接发送这段话。

> 请先读根目录 AGENTS.md，按其中顺序接手 Genesis。核对 Git、放行表、当前工单和独立记录。简述项目目标、现状和缺证、曾经踩过的坑、下一个能亲手试用的成果和停点。保护未提交工作，只执行我本次授权的任务。
