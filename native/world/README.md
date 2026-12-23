# 从静止释放一个异形件

[ADR-006](../../docs/DECISIONS.md#adr-006) 的无窗口入口。Windows x64 下，`world_release.exe` 读取一份 JSON 实验，`world.dll` 用 OCCT 建形并让 Project Chrono 求解一个刚体绕固定转轴的自由响应。两个输入都是合成示例，密度仅供复现。M1.1 将起步目标和整段运动分开评价，见[复现与对照](#m11)。

## 构建与复现

在仓库根目录用 PowerShell 执行。需要 Git、支持 zstd 的 tar、curl、VS 2022 的 x64 C++ 工具链、Windows SDK、CMake 和 Ninja。首次构建联网，依赖缓存在 `build/world-deps`。构建脚本核对归档 SHA-256 和 Chrono 源码提交，只构建所需的 Chrono 核心目标。可用 `-Jobs 4` 降低并行编译的内存需求。

```powershell
.\scripts\build_world.ps1
.\build\world\world_release.exe native\world\examples\plate.json > build\plate-run.json
.\build\world\world_release.exe native\world\examples\tee.json > build\tee-run.json
$report = Get-Content -Raw build\plate-run.json | ConvertFrom-Json
$report.records | Format-Table revision, initial_alpha_rad_s2, reference_alpha_rad_s2, absolute_error_rad_s2
$report.records[1].snapshots | Select-Object -First 4
.venv\Scripts\python.exe -m pytest tests\test_world_release.py tests\test_world_translation.py tests\test_world_trajectory.py
```

关掉重力，复用同一块板与两次释放。命令行参数 `-` 从标准输入读取 UTF-8 JSON。

```powershell
$trial = Get-Content -Raw -Encoding UTF8 native\world\examples\plate.json | ConvertFrom-Json
$trial.simulation.gravity_m_s2 = @(0, 0, 0)
$trial | ConvertTo-Json -Depth 12 -Compress | .\build\world\world_release.exe - > build\zero-g.json
```

## 输入与记录

- `design.part` 给出稳定的 `id`、以 mm 为单位的 XY 轮廓 `outline_mm`、厚度 `thickness_mm`、依次贯穿切除的多边形列表 `cuts_mm`，以及均匀密度 `density_kg_m3` 与来源 `density_source`。无切除时填空数组。草图原点和世界原点重合，Z 从负半厚到正半厚。切除必须实际去除材料且只留下一个有效实体。
- `design.hinge` 用 `part_id` 引用该零件。`pivot_mm` 是轴上一点，`axis` 是世界系非零方向向量。两者均有三个分量。角速度正向遵循该轴的右手定则。
- `simulation` 必须显式指定 `solver` 为 `chrono_sparse_qr`，并给出重力向量 `gravity_m_s2`、整数步长 `step_us` 和步数 `steps`。此入口限制为 1–1,000,000 μs 和每次 1–100,000 步。示例每步 250 μs，共 80 步。时间步长需随工况复核。
- 每个 `edits` 元素是对上一版设计的 JSON Merge Patch，不能替换对象 ID。每版重新创建刚体和转轴，从静止开始。只改支点时复用同版零件属性，改动零件则重算并记录 `geometry.revision`。输出保留各版完整设计、参数、两份 SHA-256、实际后端与逐步快照。时间用整数 μs，位置和线速度指质心，姿态按 w、x、y、z 排列，旋转从刚体局部系映射到世界系。
- `records[].status` 的 `completed` 表示完成步进。可选顶层字段 `target_alpha_rad_s2` 只在步进结束后与最新版的起步角加速度比较。未给目标时 `evaluation.status` 为 `not_checked`，有目标时为 `passed` 或 `failed`。两者都可正常返回退出码 0，自动验收必须读取评价字段。无效输入、缺库或求解异常返回 1 并报告 `incomplete`，已完成的旧记录可查。求解途中失败时保留最后有效快照。
- 可选顶层字段 `trajectory_limits` 单独启用最新版的整段校核。四个正数分别给出半径、固定铰点、角度和能量变化的上限，见 `plate.json`。`trajectory.status` 为 `passed` 才表示该时间窗在所给限值内通过。超差为 `failed`，未提供限值为 `not_checked`，缺少有效状态、无法计算相对能量或对照失败为 `incomplete`。读数和超差诊断保留在报告中。起步目标、整段限值和观察频率均不参与主求解。
- 可选顶层整数 `observation_hz` 在步进结束后生成 `observations.snapshot_indices`。第 k 个观察时刻读取时间不晚于 k / Hz 的最新原始快照，多次读到同一帧是允许的。无观察请求时保留相同的物理快照。最多输出 100 万个索引。主步长按请求固定，`clock` 记录请求值、实际值和末时刻。内部按整数 ns 记时，支持半步出现 0.5 μs。输出记录另含刚体系角速度 `omega_body_rad_s`。

### M2.1a 试验预检

命令行和窗口在建形前调用同一个 [validate_request](src/design_parse.cpp)（严格词法见 [strict_json.cpp](src/strict_json.cpp)）。`target_alpha_rad_s2` 若存在必须为有限数值。零是有效目标，只有试验完成后才评判是否达到。观察频率限 1–1,000,000 Hz，每版索引数为 `1 + floor(step_ns × steps × observation_hz / 10⁹)`，首项对应 0 时刻。先把总时长与 `floor((1,000,000 × 10⁹ − 1) / observation_hz)` 比较，通过后再乘频率，避免 64 位乘法溢出。预检和生成索引共用计数函数。

这两项预检失败时没有已提交运动，报告的 `records` 为空，两项评价均为 `incomplete`。已开始的真实数值求解失败仍保留有效快照和诊断。[回归测试](../../tests/test_world_view.py)还用无效轮廓确认参数检查先于几何编译。

## 如何复核

OCCT 对闭合 B-Rep 积分，体积从 mm³ 乘 10⁻⁹ 再乘密度得到 kg，质心惯量从 mm⁵ 乘 10⁻¹⁵ 再乘密度得到 kg·m²。原生求解使用完整惯量张量。令 **r** 从轴上一点指向质心，**n** 为有向单位轴，**I** 为质心惯量。静止释放时的解析值为

```text
α₀ = m n·(r × g) / (nᵀ I n + m |n × r|²)
```

起步观测为第一步的轴向角速度除以实际步长。[独立参照](../../tests/world_reference.py) 用 Python Fraction 对互不重叠的长方体分块计算，独立于 OCCT 和 Chrono。质量、质心各分量、惯量各分量的 SI 绝对误差上限均为 10⁻¹³。两示例起步误差上限均为 0.01 rad/s²，关重力时为 10⁻⁸ rad/s²。

| 示例 | 分块与初态 | 解析起步角加速度 (rad/s²) |
| --- | --- | ---: |
| L 形板，x = 60 mm | 底部 160 × 20、右上 100 × 40 mm，厚 10 mm，重力沿 −Y，轴 +Z | −105.02189781 |
| 同一块板，x = 120 mm | 仅移动支点，质心横坐标 96⅔ mm | +87.20000000 |
| T 形板 | 立柱 20 × 40、顶板 60 × 20 mm，厚 8 mm，重力沿 −Z，轴 +X | −273.93363011 |

### 本机观测

2026-12-14 用上述输入运行 Windows x64 Release 构建。下表为四个时间点的有向角速度，单位 rad/s。每版各保存 81 个快照，零重力两版的全部快照均保持静止。

| 示例 | 0 ms | 0.25 ms | 10 ms | 20 ms |
| --- | ---: | ---: | ---: | ---: |
| L 形板，x = 60 mm | 0 | −0.02625547 | −1.05080070 | −2.10502645 |
| L 形板，x = 120 mm | 0 | +0.02180000 | +0.87263173 | +1.74901953 |
| T 形板 | 0 | −0.06848341 | −2.73928445 | −5.47702472 |
| L 形板，两支点分别关重力 | 0 | 0 | 0 | 0 |

逐步检查 SparseQR 的求解返回值和线性系统残差，要求 ‖Ax − b‖₂ ≤ 10⁻⁸ ‖b‖₂。把 L 形示例的密度降到 10⁻¹² kg/m³ 可复现求解器返回成功却错误静止的情况。这个数值压力测试应触发 `computation_failed`，仅保留 0 μs 的有效初态。它不代表真实材料。

## M1.1

### 如何复现

在同一 PowerShell 会话运行下列命令。第一行打印缩小件的起步判定和原尺寸件的独立测量。后续命令以物理步长 250 μs、观察频率 60 Hz 为例，保留 4,001 帧和 61 个观察索引。将 `$dt` 改为 125、1000、16667 或 50000 可核对其他行。

```powershell
.venv\Scripts\python.exe -m pytest -q -s tests\test_world_translation.py tests\test_world_trajectory.py
$dt = 250
$p = Get-Content -Raw -Encoding UTF8 native\world\examples\plate.json | ConvertFrom-Json
$p.edits = @()
$p.simulation.step_us = $dt
$p.simulation.steps = [int][Math]::Round(1000000 / $dt)
$p | Add-Member target_alpha_rad_s2 (-105.02189781)
$p | Add-Member observation_hz 60
$p | ConvertTo-Json -Depth 12 -Compress | .\build\world\world_release.exe - > "build\hinge-$dt.json"
$run = Get-Content -Raw "build\hinge-$dt.json" | ConvertFrom-Json
$run.evaluation
$run.trajectory | ConvertTo-Json -Depth 8
```

### 整体平移

在 `63e679a` 上先跑新增门禁，首轮 13 项失败、2 项通过。平移测试有 6 项失败，含正确目标和错误目标双向翻转。旧程序在远处直接建形和积分，惯量已失真，首步解析式和 Chrono 恰好共用了这个值。新程序用外轮廓 XY 包围盒中点、Z = 0 作计算原点，建形前从全部轮廓、切口和支点减去同一偏移。OCCT、Chrono 及轨迹校核都在局部系运算。设计和指纹保留世界输入。`geometry.origin_mm` 为偏移，`local_com_m` 为局部质心，几何和快照的 `com_m` 均已还原到世界坐标。

下表在 250 μs、80 步、首支点、无编辑下测定。缩放涵盖所有长度，包括厚度和支点。各列角加速度单位为 rad/s²。

| 示例与 XY 平移 (mm) | Fraction 分块 | M1 | M1.1 |
| --- | ---: | ---: | ---: |
| L 板 1/64，原位 | −6721.401459854 | −6721.401460152 | −6721.401460152 |
| 同板，(+100000, +100000) | −6721.401459854 | −6721.422393136 | −6721.401460152 |
| T 板 1/8，原位 | −2191.469040874 | −2191.469040873 | −2191.469040873 |
| 同板，(−70000, +30000) | −2191.469040874 | −2191.468985445 | −2191.469040873 |

两处 L 板对目标 −6721.40146 均通过，对 −6721.422 均失败。L 板远位的最大惯量分量绝对误差从 3.058 × 10⁻¹⁸ 降到 1.010 × 10⁻²⁸ kg·m²。缩放后的质量、惯量参照分别按长度比的三次方和五次方计算。预设质量相对界 10⁻¹⁰，每个惯量分量用最大主惯量的 10⁻¹⁰ 作绝对界，L 板对应 3.5204 × 10⁻²³ kg·m²。局部质心和扣除平移后的逐帧位置绝对界为 5 × 10⁻¹⁴ m，四元数、线速度及角速度各分量分别为 10⁻¹¹、10⁻¹⁰ m/s、10⁻⁹ rad/s。L 板 81 帧位置最大差由 2.122 × 10⁻⁹ 降至 1.101 × 10⁻¹⁴ m，姿态和两种速度的差均为零。

### 原尺寸 L 板约一秒的轨迹

**验收界只适用于本基准。** 固定铰轴的半径和铰点各限 0.01 mm。0.25° 的角度预算对应质心轨迹约 0.168 mm 的弧长。以重力在一个半径上做功的尺度 m|g|r（本题 0.07337999 J）为基准，允许变化 0.5%，即约 0.000367 J。采用一阶步进，步长减半预期主误差约降至 50%，允许至 70%。角度和能量峰值分别须不超过原峰值乘 0.70 与噪声下限的较大者，下限为 10⁻⁸° 和 10⁻¹⁰。原步和半步都必须满足四个绝对门槛。校核不会缩小主步长、重写轨迹或对显示帧插值。

求解后按全量物理帧检查。r₀ 是初始质心相对于轴上一点 p 的矢量，n 是轴的单位方向，R 是刚体相对初始姿态的旋转。

- 半径按 ‖n × (c − p)‖ 计算。固定铰点漂移取 ‖c − p − Rr₀‖，同时捕获轴向滑动。
- 从四元数提取连续的有向转角，独立积分 Jθ″ = m g·(n × R(θ)r₀)。原生参照采用 RK4，单步至多 100 μs，随特征频率进一步缩小。[测试](../../tests/test_world_trajectory.py)另用 Fraction 分块和 SciPy DOP853 比对每个网格上的峰值与时刻。在一个物理步内无法排除半圈歧义或每条参照超过 500 万步时，报告未完成。
- 能量变化使用真实质心速度、刚体系角速度和完整质心惯量求动能，再减去 m g·(c − c₀)。零重力或半径在[分辨界](#能量基准的分辨界)以内时，整段校核为 `incomplete`。关重力静止另有逐帧门禁。
- 另建 Chrono 系统，步长减半、步数加倍，独立运行到同一末时刻。报告的 `metrics`、`half_step` 和 `convergence` 给出峰值、时刻、限值和各自状态。模拟 30、60、144 Hz 读帧和无观察者时，250 与 50000 μs 两组的全部物理帧和校核结果分别完全一致。

旧版五组均只报告首步目标通过，未执行整段校核。旧轨迹离线复算与新版峰值在下表精度内一致。新版在保留超差原始帧的同时拒绝其整段验收。

| 步长 μs | 末时刻 μs | 半径误差 mm | 铰点漂移 mm | 角误差 ° | 能量变化 / m\|g\|r | M1.1 整段 |
| ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 250 | 1000000 | 0.000345399 | 0.000345400 | 0.121055 | 0.144302% | 通过 |
| 125 | 1000000 | 0.000086350 | 0.000086350 | 0.060610 | 0.072095% | 通过 |
| 1000 | 1000000 | 0.005525368 | 0.005525721 | 0.480304 | 0.580671% | 角度、能量超限 |
| 16667 | 1000020 | 1.446547660 | 1.470605346 | 9.795430 | 14.907031% | 四项超限 |
| 50000 | 1000000 | 9.532027664 | 10.548023254 | 64.259775 | 76.914199% | 四项超限 |

250 μs 组的半径与铰点峰值在 574250 μs，角度峰值在 191250 μs，能量峰值在 889000 μs。减半后角度和能量峰值分别降到原值的 50.07% 和 49.96%。缩小件只验证平移不变性。如果沿用原尺寸板的限值，1/64 板的 20 ms 轨迹会因角度和能量超限而失败，起步结论仍独立有效。

长期静止回归另查浮点时钟累积导致的误停。Chrono 每次实际时间增量须与请求步长相差小于 0.5 ns。快照时间按整数步号计算。

### 能量基准的分辨界

轴线穿过质心时，理论能量尺度 m|g|r 为零。世界坐标转成双精度时已经发生舍入，减去同一局部原点后，零偏心仍可能留下非零残差。仅在半径超过以下分辨界时才允许用它归一化。诊断给出未分辨的半径和分辨界，单位为 m。此时不生成 `energy_scale_j` 或归一化指标。未请求整段检查时仍返回 `not_checked`。

1. 在 mm 下，对每个轮廓点、切口点和支点的各分量，取世界输入与减去原点后的局部值各半个浮点间距之和。间距按绝对值到下一个更大双精度数的距离计算。共用原点的整体偏移会抵消。
2. 对每个多边形，取上述 X、Y 分量误差最大值 u、v。端点在误差范围内移动时，每条边扫过的面积估计上界为 u|Δy| + v|Δx| + 2uv，末项计入移动中边向量的变化。外轮廓和全部切口累加得 S。以 OCCT 体积除以板厚得剩余面积 A，R 为计入误差后外轮廓顶点到质心的最大平面距离。关于质心的一阶矩变化至多按 RS 估计，质心位置误差取 RS/(A−S)。若 S ≥ A，基准不可用。
3. 换算到 m 后，加上各支点分量误差乘以 ‖n × eᵢ‖ 的和，eᵢ 是坐标单位向量。再加原有的局部积分和浮点运算余量 64ε max(‖r₀‖, √(tr(I)/m))。这是均质贯穿切除模型的数值估计，未标定近退化布尔运算的几何误差。切口超出毛坯的边也计入 S，极长切口可能令判定偏保守。

**复现**　在仓库根目录运行以下命令。测试使用 `Fraction` 精确相加后生成 JSON。无编辑、无切口的 160.2 × 60 × 10 mm 矩形沿 X 平移 s，轴向 +Z，支点为 (s + 80.1 + e, 30, 0) mm。沿用示例密度、重力、250 μs 步长和全部限值，起步目标为零。

```powershell
.venv\Scripts\python.exe -m pytest tests/test_world_trajectory.py -k "translated or local_energy_scale" -q --tb=short
@'
import sys
sys.path.insert(0, "tests")
from test_world_trajectory import rectangle, run
for s in (0, 100000, -100000):
    for steps, e in [(80, "0"), (4000, "0"), (80, "0.001")]:
        r = run(rectangle(s, steps=steps, offset_mm=e))
        t = r["trajectory"]
        print(s, e, t["end_us"], r["evaluation"]["status"], r["records"][0]["initial_alpha_rad_s2"],
              t["status"], t.get("energy_scale_j", t.get("diagnostic")))
'@ | .venv\Scripts\python.exe -
```

在 `3fcf65c` 上新增门禁 6 项失败、6 项通过。零偏心在 ±100 m 的两个时间窗均误报通过，另两例为 Y 平移 −100 m 的 60.2 mm 高矩形及从 200 mm 宽毛坯切到 160.2 mm 的矩形。修复后 12 项均通过。下表中零偏心的 20 ms 和 1 s 结果相同，真实偏心为 20 ms。起步均为 `passed`，表中实测角加速度来自 Chrono 首步，修复前后相同。

| s (mm) | e (mm) | 实测 α₀ (rad/s²) | 实测半径 (m) | 旧整段 → 新整段 | 新能量尺度 (J) |
| ---: | ---: | ---: | ---: | --- | ---: |
| 0 | 0 | +2.18838 × 10⁻¹⁵ | 5.52496 × 10⁻¹⁹ | incomplete → incomplete | 不可用 |
| ±100000 | 0 | +2.92679 × 10⁻¹¹ | 7.27572 × 10⁻¹⁵ | passed → incomplete | 不可用 |
| 0 | 0.001 | +0.00402268449443 | 1.000000000005 × 10⁻⁶ | passed → passed | 2.545930440014 × 10⁻⁶ |
| ±100000 | 0.001 | +0.00402268448059 | 9.999999965655 × 10⁻⁷ | passed → passed | 2.545930431256 × 10⁻⁶ |

远处旧程序使用了 1.85235 × 10⁻¹⁴ J 的虚假分母。新分辨界在远处为 1.60642 × 10⁻¹⁴ m，原点为 1.04099 × 10⁻¹⁵ m。原点另设 5 × 10⁻¹⁵ m 的数值偏心，尽管小于远处残差，仍能分辨。该例只检查数值判据。对 0.001 mm 正对照，按 SI 单位独立计算 α₀ = |g|e / ((宽² + 高²)/12 + e²) 得 +0.004022684494408 rad/s²，m|g|e 为 2.54593044 × 10⁻⁶ J。二者均以 5 × 10⁻⁸ 相对误差复核，主步、半步和收敛均通过。

无窗口验证不覆盖 Wicked、摩擦、接触、闭环、多体驱动、实物标定或独立安装包分发。

## M2.1a 观察入口

[实验接口](include/experiment.hpp)保留原有 `run_experiment(input)`。窗口用 `prepare_view` 编译无编辑的单版请求，`view_data` 给出元数据与局部毫米网格，`validate_view` 核对身份和网格内容。带发布回调的重载只发主步，包括初态。帧时间为 ns，质心已经还原为世界 m，姿态为 wxyz。回调返回 false 或请求停止会将该次报告标为 `cancelled`，两项判定均为 `incomplete`。求解失败保留有效前缀与最后有效状态。

无窗口构建新增动态库 TKMesh 和可执行门禁 world_view_contract，仍可在没有 Wicked、显卡和窗口的环境中运行。构建方式见本文开头。[原生窗口](../../apps/world_viewer/README.md)有独立构建、运行和验收命令。

<a id="history"></a>

## M2.1b 单轴设计历史

`History::reset(prepare_view(input))` 建立当前设计。用 `current()` 保存起草基版。`move(base, pivot_mm)` 核查该句柄和新坐标，成功返回 true。共线无变化返回 false，过期或非法输入抛出带诊断的异常。两种情况均保留原状态与重做分支。`validate_pivot` 提供相同的数值预检，供草稿预览使用。`undo()` 与 `redo()` 每次成功都产生一个新修订。

`view_input` 以只读方式提供同题 CLI 输入。`view_data` 保留原有几何修订及内容键，编辑后增加绑定修订与整份输入的 `revision_fingerprint`。带句柄运行时，主记录与两项评价均标明当次修订。独立 CLI 从修订 1 开始。比对时仅对齐这三处设计修订号，全部物理字段与评价都要一致。旧批量 `edits` 和原始视图格式继续可用。

[world_history_contract](tests/history_contract.cpp) 覆盖原点、平移件、正交及斜轴、同轴虚移动、撤销后过期句柄、非有限值、分支与逐帧复算。构建后执行 `.venv\Scripts\python.exe -m pytest tests/test_world_view.py`，无需图形设备。

M2.1c 将原有的同轴判定提取为只读接口 `different_axis(base, from_mm, to_mm)`。两个点均须通过原坐标预检，实际轴方向由不可变设计提供。沿轴平移返回 false。该接口同时用于提交及候选的两两校验。世界库不加载模型，不识别提示、按键或推理来源。[ADR-009](../../docs/DECISIONS.md#adr-009) 规定窗口侧的权限。

<a id="m22"></a>

## M2.2 三类正式状态、简单多边形校验与全状态历史

- `DesignState` 显式区分 `empty`、`part_only` 与 `hinged`，与空指针（未初始化或加载失败）彻底隔离。`prepare_empty_view()` 建立有效空台；`prepare_part_view(part, sim, &timings)` 独立执行 OCCT 构形、体积积分与三角化并返回耗时分解。缺少转轴时 `run_experiment` 与 `world_release.exe` 均拒绝求解，绝不伪造转轴。
- `geometry_limits()` 暴露可查上限（最多 `4096` 顶点，最小边长与厚度 `1e-6 mm`）。`validate_outline()` 与 `compile_geometry()` 在局部坐标下严格校验简单多边形：支持凸凹形状、正逆绕序、负坐标、小数与同向共线中间顶点（不删点、不求凸包、不吸格），定位并拒绝自交、自触、闭合边相交、回折重叠、重复顶点、零长边与全共线零面积。`metadata()` 在 `geometry` 中直接输出 OCCT 积分体积 `volume_mm3`、`solid_count: 1` 与 `brep_valid: true`。
- `point_in_part_interior(view, x_mm, y_mm)` 用于首次放轴的严格板面内部校验（排除凹口、切口与边界）。`History` 新增 `next_part_id()`、`next_hinge_id()`、`prepare_part_commit()`、`publish_part_commit()`、`commit_part()`、`create_part()`、`place_hinge()`、`peek_undo()`、`peek_redo()`，支持空台 ↔ 无轴实体 ↔ 有轴实体全链路撤销重做；失败或中止发布不改变当前状态也不清空重做栈，撤销恢复原件保留原 `part_id` 与 `geometry.revision`，重画同形件分配全新 `part_id` 与递增 `geometry.revision`。
- 严格输入预检（[ADR-011](../../docs/DECISIONS.md#adr-011)）：`parse_strict_json(raw)` 在 `nlohmann::json::parse` 之前扫描原始 JSON 数字字面量，拒绝非零尾数下溢归零（如 `1e-999`、`-1e-400`）与上溢（`1e309`）并定位字段路径，同时保留合法零值与正常科学计数法；`text()` 解码完整 UTF-8 码点并拒绝 ASCII/C1 控制字符（含 `\0`、`\f`、`\v`）及全 Unicode 空白/不可见字符串（如 `U+3000`、`U+00A0`、`U+200B`）。`world_release.exe`（文件与标准输入）与 `Genesis.exe` 共用该边界。
- 无窗口门禁新增 [world_creation_contract](tests/creation_contract.cpp)、`tests/test_m22_world_creation.py` 与 `tests/test_m22_repair_headless.py`，通过 `.venv\Scripts\python.exe -m pytest tests/test_m22_world_creation.py tests/test_m22_repair_headless.py tests/test_world_view.py tests/test_world_release.py tests/test_world_translation.py tests/test_world_trajectory.py` 复现。

### 第二轮退回修复与可复验边界

- 与 [ADR-012](../../docs/DECISIONS.md#adr-012) 对应。文件、stdin、显式加载和世界 API 均在正式构造前验证来源。保留原有控制符与非法 UTF-8 拒绝。要求至少一个 Unicode 字母、数、标点或符号，排除修饰字母、修饰符号、默认可忽略字符和空白盲文格 U+2800。组合标记可以跟随合法基字符，保留前导空白和原文。规则按 Unicode 属性判定，无法保证每个字体都有字形。
- Windows x64 通过 SDK 的 ICU 导入库动态调用操作系统 `icu.dll`。开发机实测 ICU 72.1.0.4、Unicode 15.1.0.0。遵循 Unicode/ICU 宽松许可，产品未复制分发 ICU 二进制或数据表。部署须有相应系统导出。随系统更新，在目标系统记录版本并复跑 `tests/test_m22_source_bytes.py`、`world_creation_contract` 和显式加载实窗用例。字节层可以判定下溢前的非零字面，已解析的 C++ 值只能按实际值判断。
- 对小于显示偏差 0.01 mm 的厚度，OCCT 可能漏建侧壁三角形。仅在三角化时对同一正式实体使用 OCCT 相似变换生成放大副本，再按相同的二次幂还原双精度节点。布尔、有效性与物性积分继续使用原始实体。合同覆盖三角形和凹件的最小、常规及最大厚度。
- `History::try_publish` 校验拥有者与基版，交换已预备的完整后继状态。旧请求、跨历史或重复发布失败不会消费身份与 redo。窗口在此之前完成渲染校验，发布成功后只做无失败切换。命令行与世界合同不验证 DX12 资源，需另跑 `tests/test_m22_d05_resources.py`。

### 第三轮退回后的文档边界

- 文件与 Windows 标准输入以二进制读到实际 EOF，读取错误和模式设置错误均阻止试摆。`world::parse_strict_json` 在语法解析前检查整个字节范围。原始 NUL、SUB、非法 UTF-8 和字符串内未转义控制字节均拒绝，保留合法尾空白和转义文本。字节诊断报告从零起算的序列起点、可定位的字段路径和最多四个原始字节的十六进制值。已解析文档仍执行原有的字段和物性预检。
- `Genesis.exe <输入> --verify-view <视图>` 使用相同的文档读取和校验路径。缺少显式输入时单独给出视图文件也会报错。非法输入没有正式设计。语义校验失败时可留存已解析的 `input.json` 以便复核。
- `tests/test_world_document_bytes.py` 覆盖原始字节、Windows 路径及未确认输入。历史第三轮 79 份语料专项脚本 `check_m22_bytes.py` 已按 [ADR-022](../../docs/DECISIONS.md#adr-022) 从 `HEAD` 退役，需要复现时按[工具索引](../../docs/VERIFICATION_TOOLS.md)从 `af4b68a` 取出，以 `--client` 指向新解压的 Genesis 目录、`--inputs` 指向第三轮 79 份原始请求和索引并传全新输出目录。默认只跑文件和标准输入，独占桌面许可下的 `--windows` 追加 79 次显式装载和 12 项视图对照。直接调用世界 API 的原生探针单独记账。

<a id="m22-ai-stage1"></a>

## M2.2-AI 第一阶段：无副作用候选移轴与隔离比较

对应 [ADR-016](../../docs/DECISIONS.md#adr-016) 与 [M2_2_AI_STAGE1.md](../../docs/M2_2_AI_STAGE1.md)。

- **只读基版与纯候选派生**（[experiment.hpp](include/experiment.hpp)）：`check_comparison_base(base)` 核验有效 `hinged` 单件无切口 `+Z` 理想单轴与完整视图指纹；`prepare_pivot_candidate(base, pivot_mm)` 与 `History::move` 共用同一轴线与坐标校验（`validate_pivot`、`different_axis`、`exact_json_number`、`parse_hinge`），直接从不可变基版 O 派生独立候选 `View`（预计下一修订 `R_O + 1`，复用同一 OCCT 物性、网格与 `geometry_key`），不接收 `History` 写权、不修改撤销/重做栈、不消耗正式修订或对象编号。
- **独立比较会话与确定性评价**（[comparison.hpp](include/comparison.hpp)、[comparison.cpp](src/comparison.cpp)）：`world::comparison::ComparisonSession` 区分 `work_id`、`session_id`、`task_id`、`candidate_id`、`run_id` 与各代次，在独立后台线程串行执行 `O → A → B` 真实 Chrono 试算（每路独立 `ChSystemNSC`、单路与整任务超时看门狗、主步及半步阶段协作取消），启动新代次或部分重试时立即归档旧结果并撤下旧组结论（部分重试保留有效旧槽单项事实与来源代次），看门狗触发即无条件撤权迟到 `completed`，并在结果投递前执行 9 点身份/基版/代次/取消/超时/幂等终检。`evaluate_comparison` 依预登记近零闭区间 `|α| <= 0.05 rad/s²`（同时检验 Chrono 实测起步与理论参照 `τ_z / I_P`）给出确定性物理结论与原因说明，严格分离运行完成、目标评价、起步校核、整段轨迹校核与比较证据完整性（整段未检 `not_checked` 绝不误报工程通过）。`export_evidence` 归档全量历次/替换/取消/拒收运行（每笔自带 `input_snapshot`）并写入完整 `SHA256SUMS.txt`。
- **无窗口合同与独立复核**：新增原生合同可执行件 `world_comparison_contract.exe`（[comparison_contract.cpp](tests/comparison_contract.cpp)）与独立复核脚本 `scripts/recheck_m22_ai_stage1.py`（调用同版 `world_release.exe` 逐帧复算、独立 `Fraction` 多边形积分、SciPy `DOP853` 轨迹校核、可选 `125 μs × 8000` 原始半步快照复算，事件/磁盘/清单全量对账与当前/历史分列、完成/取消/超时/失败契约核查，以及含 E1–E3 在内的 15 项内容层负检且首差不中断其余项审计）。

```powershell
.\scripts\build_world.ps1
.\.venv\Scripts\python.exe -B -m pytest tests/test_m22_ai_candidates.py tests/test_m22_ai_isolation.py tests/test_m22_ai_physics.py tests/test_m22_ai_lifecycle.py tests/test_m22_ai_evidence.py -q -ra
.\.venv\Scripts\python.exe -B scripts\recheck_m22_ai_stage1.py "<证据目录>" --cli .\build\world\world_release.exe --out "<新复算输出目录>" --check-hashes --verify-half-step-raw
```

<a id="m23"></a>

## M2.3：零件原位编辑、平面位姿局部参考与 `genesis.work` v1 存档

对应 [ADR-018](../../docs/DECISIONS.md#adr-018) 与 [docs/M2_3.md](../../docs/M2_3.md)。

- **局部坐标与平面位姿**（[experiment.hpp](include/experiment.hpp)、[geometry.cpp](src/geometry.cpp)）：`design.part` 新增可选 `pose: {position_mm, rotation_deg}`，未提供时保持恒等位姿并向后兼容全部历史输入。`outline_mm` 位于零件局部平面坐标系，`compile_geometry` 在局部系由 OCCT 建形后施加精确 `gp_Trsf` 绕 `+Z` 旋转，直接重算 `BRepGProp::VolumeProperties` 与 `TKMesh` 三角化，输出一致的世界质心、旋转后惯量张量与显示网格。`local_to_world_mm` / `world_to_local_mm` / `view_part_pose` 供世界库与客户端共用。
- **原位编辑与试摆轴失效策略**（[history.cpp](src/history.cpp)）：`History::prepare_part_edit` / `edit_part` 强制保持稳定 `part.id`，递增 `revision` 与 `geometry.revision` 并更新 `geometry_key` 与指纹；当既有试摆轴随位姿移动时按 `local_pivot_mm` 更新世界坐标，改形使 `part_face` 轴落出轮廓时按 `HingeEditPolicy` 显式拒绝（`reject_if_invalid`）或剥离回退 `part_only` 并报告诊断（`invalidate_if_broken`）。
- **`genesis.work` v1 可编辑存档**：`serialize_work_archive` / `save_work_archive` / `load_work_archive` 仅持久化继续编辑所需的设计真值数据、显式单位与 SHA-256 `integrity` 指纹，严格拒绝缓存网格、旧试算、旧授权、未知字段、损坏字节、指纹不符及不支持版本；保存走同目录临时文件 + `FlushFileBuffers` + Win32 `ReplaceFileW` / `MoveFileExW` 原子替换；打开强制经 OCCT 从零编译。

```powershell
.\scripts\build_world.ps1
.\build\world\world_m23_contract.exe --self-test
.\.venv\Scripts\python.exe -B -m pytest tests/test_m23_headless.py -p no:cacheprovider -q
.\.venv\Scripts\python.exe -B scripts\recheck_m23.py
```

<a id="m24"></a>

## M2.4：多零件世界、独立身份、机架指定、同版 BOM 与 `genesis.work` v2 存档

对应 [ADR-019](../../docs/DECISIONS.md#adr-019) 与 [docs/M2_4.md](../../docs/M2_4.md)。

- **统一多零件设计模型与跨会话永久身份**（[experiment.hpp](include/experiment.hpp)、[view.cpp](src/view.cpp)、[history.cpp](src/history.cpp)、[work_archive.cpp](src/work_archive.cpp)）：新增 `DesignState::assembly` 及 `prepare_assembly_view`、`view_is_assembly`、`view_part_count`、`view_part_ids`、`view_issued_part_ids`、`view_has_part_id`、`view_frame_part_id`、`view_part_pose(view, part_id)`、`point_in_part_interior(view, part_id, ...)`。每件由 OCCT 独立拉伸、旋转、直接积分与三角化，未改动零件跨修订复用原不可变 `CompiledPart`、`thickness_source` 与 `geometry_key`；已发放 ID 经 `issued_part_ids` 跨删除、撤销、历史分支与跨进程重开永久保留，杜绝复用或撞号。
- **多零件可逆历史与保护边界**：`History` 新增 `prepare_add_part`/`add_part`、`prepare_duplicate_part`/`duplicate_part`、`prepare_delete_part`/`delete_part`、`prepare_set_frame`/`set_frame`、`prepare_set_bom`/`set_bom`，并扩展 `prepare_part_edit`/`edit_part` 按 `part.id` 精准修改目标件（副本仅改分类/编号/名称或改形均立即分叉 `definition_id`）；删除零件永不复用旧 ID，删除机架自动清空 `frame_part_id`；全部单件试算与比较入口（`run_experiment`、`world_release.exe`、`prepare_view`、`check_comparison_base`、`prepare_pivot_candidate`、`ComparisonSession::open`、`place_hinge`、`move`）显式拒绝多件输入。
- **同版装配 BOM 与 `genesis.work` v2 严格存档**：`view_assembly_bom(view, sample_mode)` 输出绑定当前修订与 `design_fingerprint` 的分组汇总（项目始终分列加工件/标准件，保留采购总成/内部件等原类别，缺失项标「待确认」，示例单列单计）；`serialize_work_archive` / `load_work_archive_json` 支持 `format_version: 2` 多件存档，强制 `saved_part_geometry_revisions` 与现存零件 ID 一一对应（缺表、空表、漏项、多项一律拒绝）、强制 `issued_part_ids` 与 `integrity.issued_part_ids_fingerprint` 完整匹配（缺表、删减已删号或旧开发缺历史档均在替换前明确拒绝，严禁静默回退）并保留各件 `thickness_source`，同时完整兼容 M2.3 `format_version: 1` 单件存档。

```powershell
.\scripts\build_world.ps1
.\build\world\world_m24_contract.exe
.\.venv\Scripts\python.exe -B -m pytest tests/test_m24_headless.py -p no:cacheprovider -q
.\.venv\Scripts\python.exe -B scripts\recheck_m24.py
```

<a id="m25"></a>

## M2.5：自由连接、通用平面多体动力学与 `genesis.work` v3 存档

对应 [ADR-020](../../docs/DECISIONS.md#adr-020) 与 [docs/M2_5.md](../../docs/M2_5.md)。

- **通用连接拓扑与秩/环路分析**（[connections.cpp](src/connections.cpp)、[experiment.hpp](include/experiment.hpp)）：支持固定连接（`fixed`）与理想旋转副（`revolute`）的 `prepare_add_connection` / `prepare_update_connection` / `prepare_delete_connection` 与历史提交，单调永久发放 `conn-01, conn-02...`（跨删改、撤销、分支及跨进程重开绝不复用）。`analyze_assembly_topology` 以无量纲平面约束雅可比矩阵通过 Eigen `JacobiSVD` 求 `jacobian_rank`、`redundant_constraints`、`instantaneous_dof`、`condition_number`，通过列主元 QR 定位矛盾/冗余连接，通过 Tarjan DFS 计算连通分量与独立闭环数 $\beta_1$。
- **无冗余平面约束分解与隐式 HHT 求解**（[dynamics.cpp](src/dynamics.cpp)、[trajectory.cpp](src/trajectory.cpp)）：新增 `run_assembly_experiment`（`View` 与 JSON 两重载）及 CLI 入口 `world_release.exe --assembly <file | ->`（既有单件 `world_release.exe` 无参数模式保持拒绝多件输入）。采用每可动体平面导向副 + 2 方程旋转副 / 3 方程固定副的无冗余 `ChLinkMateGeneric` 分解、固定步长 `ChTimestepperHHT`（`alpha = -0.05`，`abstol = 1e-6`，`reltol = 1e-7`）与精确 $t=0$ `StateSolveCorrection` 一致初态初始化（保持 $V(0)=0$），并由 `check_assembly_trajectory` 独立核对铰点残差、闭环残差、固定位姿误差、出面误差、机架漂移、能量收支、半步收敛与零重力/0-DOF 静止对照。
- **P2 改形失效策略与 `genesis.work` v3 存档**：零件改形/移位破坏连接几何时显式拒绝或标记 `status: "invalid"` 并阻断试算（绝不静默重绑）；删件同步移除关联连接且撤销完整恢复。含连接或连接发号记录的作品写出 `format_version: 3`（含 `issued_connection_ids` 与 SHA-256 指纹），同时 100% 兼容 M2.3 v1 与 M2.4 v2 存档。

```powershell
.\scripts\build_world.ps1
.\build\world\world_release.exe --assembly <assembly_request.json>
.\.venv\Scripts\python.exe -B -m pytest tests/test_m25_headless.py -p no:cacheprovider -q
.\.venv\Scripts\python.exe -B scripts\recheck_m25.py
```
