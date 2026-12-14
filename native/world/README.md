# 从静止释放一个异形件

[ADR-006](../../docs/DECISIONS.md#adr-006) 的第一个切片。Windows x64 下，`world_release.exe` 读取一份 JSON 实验，`world.dll` 用 OCCT 建形并让 Project Chrono 求解一个刚体绕固定转轴的自由响应。两个输入都是合成示例，密度仅供复现。

## 构建与复现

在仓库根目录用 PowerShell 执行。需要 Git、支持 zstd 的 tar、curl、VS 2022 的 x64 C++ 工具链、Windows SDK、CMake 和 Ninja。首次构建联网，依赖缓存在 `build/world-deps`。构建脚本核对归档 SHA-256 和 Chrono 源码提交，只构建所需的 Chrono 核心目标。可用 `-Jobs 4` 降低并行编译的内存需求。

```powershell
.\scripts\build_world.ps1
.\build\world\world_release.exe native\world\examples\plate.json > build\plate-run.json
.\build\world\world_release.exe native\world\examples\tee.json > build\tee-run.json
$report = Get-Content -Raw build\plate-run.json | ConvertFrom-Json
$report.records | Format-Table revision, initial_alpha_rad_s2, reference_alpha_rad_s2, absolute_error_rad_s2
$report.records[1].snapshots | Select-Object -First 4
.venv\Scripts\python.exe -m pytest tests\test_world_release.py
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

本切片只核对起步响应和零重力静止。逐步数据供观察，长时误差、摩擦、接触、闭环、多体驱动、渲染和实物标定仍需单独验收。构建目录是开发产物，未做独立安装包分发验证。
