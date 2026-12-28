# Genesis World Kernel (`native/world`)

纯 C++20 物理世界与几何内核（`world.dll`）及无窗口命令行入口（`world_release.exe`），基于动态链接的 **OCCT 7.9.3**、**Project Chrono 10.0.0**、**Eigen 3.4.0** 与 **nlohmann/json 3.12.0**。

## 构建与无窗验证

在仓库根目录执行（首次构建自动下载并缓存依赖到 `build/world-deps/`）：

```powershell
.\scripts\build_world.ps1
.\.venv\Scripts\python.exe -m pytest tests/ -q
```

### 无窗口求解入口

- **单件理想转轴示例**：
  ```powershell
  .\build\world\world_release.exe native\world\examples\plate.json
  .\build\world\world_release.exe native\world\examples\tee.json
  ```
- **多体装配（含 3D 关节、接触、有限驱动与 PLC）**：
  ```powershell
  .\build\world\world_release.exe --assembly <assembly_request.json>
  ```
- 传入 `-` 可从标准输入（二进制 UTF-8）读取完整 JSON 请求。

<a id="handoff"></a>

### 工件交接、方案对照与外部复核

下面的命令在仓库根目录执行。所有输入为严格 UTF-8 JSON。参数可以是装配请求或离线作品。下面每个命令都独立重算，重复输入不会复用旧判定。

```powershell
$world = '.\build\world\world_release.exe'
$e = '.\native\world\examples'
& $world --study-handoff "$e\handoff-gripper.json" "$e\handoff-questions.json"
& $world --compare-handoffs "$e\handoff-release.json" --row 21
& $world --compare-handoffs "$e\handoff-catch-plan.json"
& $world --probe-handoff "$e\handoff-gate.json" "$e\handoff-beams.json"
```

- **原题与试读。** 作品的正式交接条件是 `target.handoff`，含 `part_id` 和 `rule`。试读文件使用 `part_id` 和具名的 `questions`。可直接用[夹爪问题](examples/handoff-questions.json)、[下游问题](examples/handoff-release-questions.json)或一份已导出的 `genesis.handoff.study`。在另一机构运行时，给 `--study-handoff` 追加当前工件 ID 可重新绑定。输入旧报告只取问题。输出将 `original_evaluation`、`explorations` 和 `samples` 分开。保存带交接目标的作品使用 `--save-work <输入> <输出> [--work-id <编号>]`，读取使用 `--load-work <作品>`。示例来源、已发编号和条件指纹保留在作品中。
- **条件。** 坐标是工件的世界质心，长度 mm、时间整数 µs、速度 mm/s。`x_mm`、`y_mm` 和可选 `z_mm` 是含端点的范围。`start_us` 与 `trigger_x_mm` 二选一，后者取 X 首次大于或等于阈值的采样点，可加 `delay_range_us` 三元组（起、止、间隔）。每档延迟都要在 `duration_us` 内逐点满足要求，含首尾。`min_vx_mm_s` 是严格大于，`max_speed_mm_s` 是三维速率小于等于，二选一或都省略。`arrive_by_us` 约束首次入区，`exit_at_us` 要求该时刻 X 严格大于右界。`receive` 另设一个从出口时刻开始的窗口。没有动态追踪、插值或采样间保证。
- **报告。** `completed` 指计算完成。物理校核、目标和各题的 `status` 须分别读取。未触发、超时、未越过右界或窗口越界为失败。时间不足标 `not_checked` 并给 `required_until_us`。任何缺项、物理未通过或动力不足都不能当作通过。命令行有顶层 `diagnostic` 时返回非零。按 `trigger_search.ranges_mm` 读取可行阈值，左开右闭，左端 `null` 代表无有限下界。只在 `computed` 时才可以将空集解释为没有可行阈值。
- **对照。** `genesis.handoff.plan` v1 引用同目录的机构和问题 JSON。先冻结内容，再按模型、密度比例、静摩擦、步长的输入顺序枚举。滑动摩擦为静摩擦乘 `sliding_ratio`，仅作用于 `contact_parts`。可调整现有驱动的力和断能时间、负载阻尼与弹簧刚度。各方案共用重力、求解器设置和试算时长，`observe_until_us` 只允许延长。示例的步长复核与真实工况分开汇总。`--row` 从 0 开始，输出指定行的完整试读，省略时输出整组摘要和反例。`require_all` 只合并明确列出的各题，检查 `rows[].required` 和 `summary.<方案>.required`。例如[滑块计划](examples/handoff-catch-plan.json)的 E 前送和停放各有 6 次通过，联合通过 0 次。
- **光束。** `--probe-handoff` 用 [probes](examples/handoff-beams.json) 中的 XY 和 `scan_us` 复核位置触发题，可在同一文件提供 `handoff` 替代试读条件。沿世界 Z 方向用 OCCT 对装配原始实体求交，所有零件都挡光。光路初始须畅通。对每个能在求解网格表示的扫描相位找第一次遮挡，只有指定工件单独触发才能进入计时。比较 `reference` 和各 `probes.<位置>.phases`。擦边或相切会标记未检。无光斑、延时滤波、有限光程或控制反馈。
- **外部读数。** `--review-handoff <装配> <问题或试读> <外部读数>` 重新计算当前预测，核对同一 `experiment_fingerprint` 与 `part_id`。外部 JSON 需包含 `format="genesis.handoff.observations"`、`format_version=1`、`point="world_com"`、`time_zero="trial_start"`、`step_us`、`source`（`kind` 取 `simulation`、`measurement`、`example` 之一，另有 `name`、`run_id`）和 `samples`。每帧给出 `time_us`、三分量 `com_mm` 和 `velocity_mm_s`。首尾对齐且步长互为整数倍。复核同时列出各自采样、共同采样、到达时差和各分量峰值偏差。程序不认证自报来源。

### 独立复算

以下是耗时较长的显式审计，使用全新输出目录，不覆盖旧报告。矩阵脚本从每个示例输入重建工况，再用原始刚体快照独立判读。光束脚本借助 NumPy 和 STEP 回读的完整长方体，逐相位对照 OCCT，限于 P1c 和 P7 示例。

```powershell
$audit = Join-Path $env:TEMP ("Genesis-audit-" + [guid]::NewGuid().ToString("N"))
.\.venv\Scripts\python.exe tests\verify_handoff_matrix.py --out "$audit\plans"
.\.venv\Scripts\python.exe tests\verify_handoff_solvers.py --out "$audit\solvers.csv"
.\.venv\Scripts\python.exe tests\verify_handoff_beams.py --out "$audit\beams"
```

需要第二接触模型时，可在独立的 Python 环境中安装 `pytest`、`numpy` 和 `mujoco==3.17.0`，执行 `python tests\verify_handoff_mujoco.py --mode grid --out <新目录>`。另有 `selected`、`gap`、`refine`、`catch` 四组，各用新目录。脚本通过 OCCT 重建的原始质量、惯量和 STEP 回读几何生成 MJCF。采用独立的接触响应、显式成对滑动摩擦和有限驱动。法向恢复、静滑转换与行程限位的数值模型不等价，接触时间参数未经标定。它们适合发现分歧，不构成实测验证。各组有重叠，不累加为可靠性样本。程序、常规测试和 JSON 复核均不依赖 MuJoCo。

### 独立 C++ 契约自测

```powershell
.\build\world\world_trial_contract.exe
.\build\world\world_m23_contract.exe --self-test
```

## 模块职责

| 文件 | 职责 |
| :--- | :--- |
| `src/strict_json.cpp` | RFC 8259 字节级严格 JSON 预检（非法 UTF-8、控制字符、重复键、嵌套深度、浮点上下溢、64 位整数回绕） |
| `src/design_parse.cpp` | 请求预检、参数校验与单位归一 |
| `src/geometry.cpp` | 局部系 OCCT B-Rep 拉伸/切除、精确质量/质心/惯量积分与按面三角化网格 |
| `src/connections.cpp` | 固定连接/理想旋转副几何校验、无量纲雅可比 SVD/QR 秩与冲突诊断、迭代 Tarjan 环路检测 |
| `src/drive_load.cpp` | 有限恒转矩输入（含定时断能）与粘性阻尼负载校验及绑定 |
| `src/dynamics.cpp` | 无冗余平面约束分解 + 固定步长隐式 HHT + `CheckedQRMulti` + 解析刚性阻尼加载器（`ChLoadCustom`/`ChLoadCustomMultiple`） |
| `src/trajectory.cpp` | 独立快照能量收支核算（$W_{\mathrm{in}}$、$W_{\mathrm{load}}$、$\Delta T$、$\Delta U$、$R_E$）、半步收敛校验与七态结论分列 |
| `src/bom.cpp` | 同版装配 BOM 分组（加工件/标准件、未知项“待确认”、示例单列单计） |
| `src/view.cpp` / `src/history*.cpp` / `src/experiment.cpp` | 不可变 `PreparedView` 句柄、唯一原子事务历史与运行编排 |
| `src/work_archive.cpp` | `genesis.work` v1–v9 离线可编辑存档读写、SHA-256 完整性校验与 Win32 原子替换 |
| `src/handoff.cpp` / `src/handoff_plan.cpp` | 质心交接、触发区间、冻结工况与联合判定 |
| `src/handoff_review.cpp` / `src/handoff_beam.cpp` | 独立读数核对、OCCT 光束遮挡与扫描相位 |
| `src/ai_advisor.cpp` | 目标与公差一致的隔离候选对照 |

## 当前边界与演进

- 平面 XY 与空间 3D 的求解边界分别校验。接触、三维运动副与控制按装配模式和求解器显式配置。
- STEP 导入保留实例变换并将子装配展开。关于接触模型、求解公差与存档版本，见 [能力矩阵](../../docs/ARCHITECTURE.md)。
- 详细架构与决策见 [架构基线](../../docs/ARCHITECTURE.md) 与 [决策录](../../docs/DECISIONS.md)。
