# Genesis M2.1a · 看见与点中

这是单个均质示例件绕理想固定轴自由响应的 Windows x64 客户端。第一次使用，请直接启动 `build\world_viewer\Genesis.exe`。从压缩包运行时先完整解压到可写目录，保留 DLL、`shaders`、`licenses` 和 `start.json` 的相对位置。

- 按住右键绕支点观察，滚轮改变相机距离。`1` 正视，`Home` 恢复初始斜视。
- 悬停查看对象，左键选择实体或转轴，点空处清除。橙色线段表示理想轴，圆点标出有向轴的正端。该标记不表示实体孔或销。
- 按住空格从静止释放。默认输入运行 1 秒，请保持按下直到显示“步进完成”，再松开回到初态。右上角分别显示最近一次的起步与整段评价。提前松开或失焦取消未结束的运行。`Esc` 退出。
- 正常启动在程序旁的 `sessions\<会话>` 保存输入、视图、事件和各次原始报告。`--out` 指定新目录，额外记录逐次 Present 并显示鼠标与点击标记。程序不会覆盖非空证据目录。

## 构建、换件与导出

在仓库根目录的 PowerShell 中执行。构建需要 [M1.1 工具链](../../native/world/README.md)、VS 2022 v143 和 Windows SDK 10.0.26100.0。默认构建先调用 `build_world.ps1`，只改显示端且世界已构建时可用 `-SkipWorld`。无窗口目标不依赖 Wicked、图形设备或 Python。

```powershell
.\scripts\build_viewer.ps1
.\build\world\world_release.exe apps\world_viewer\cases\start.json > build\baseline-start.json
.\build\world_viewer\Genesis.exe
.\build\world_viewer\Genesis.exe apps\world_viewer\cases\tee.json
.\build\world_viewer\Genesis.exe apps\world_viewer\cases\shifted.json --hz 60 --out build\shifted-01
```

[构建脚本](../../scripts/build_viewer.ps1)锁定 Wicked Engine v0.72.156，Git 提交 `accaa68f838f95ec4b381f877cc86fcee9f4b60b`。核对提交和跟踪文件，使用共享 CRT 重建静态引擎库与 OfflineShaderCompiler。在 `build/viewer-deps` 中编译 400 个 HLSL6 着色器。版本、源码树和编译器摘要与新下载的稀疏检出一致。OCCT 7.9.3、Chrono 10.0.0、Eigen 3.4.0 与 nlohmann/json 3.12.0 沿用 [world 构建脚本](../../scripts/build_world.ps1)的归档摘要及源码提交。TKMesh、其余 OCCT 模块和 Chrono 核心动态链接。

运行需要支持 AVX、FMA3、F16C 的 CPU、当前 x64 Visual C++ 运行库、DX12 硬件及驱动、Windows 媒体组件、等线、Consolas 和 Segoe UI Semibold 字体。启动检查运行库、着色器清单和大小、DX12 适配器与 HLSL6。首次构建需网络，运行使用本地文件。这里只验证了开发机。缺依赖时查看启动诊断和 `log.txt`，没有动画兜底。

[输入示例](cases/start.json)与无窗口实验共用字段。窗口一次只打开一版设计，不接受非空 `edits`。`--verify-view <旧的 view.json>` 要求外部产物与本次重新编译结果一致，错配时屏蔽实体与试摆。`--hz N` 指定显示目标，`--slow-ms N` 仅延迟活动窗口读取。不同实验请重新启动并传入相应文件。

## 复核方法

测试会短暂将新建窗口置顶。需登录桌面并保持客户区无遮挡。通过 Win32 消息输入按键和鼠标坐标，程序照常完成投影、拾取、步进、显示和报告导出。录屏器只读取可见客户区，由 Windows Media Foundation 编码，不向客户端传图像或位姿。Python 回归使用仓库虚拟环境。截图工具还需要 Pillow，录像命令用 uv 临时加载捕获及编码依赖。

```powershell
$root = 'build\m21\evidence'  # 复测时换用新目录
.venv\Scripts\python.exe scripts\exercise_viewer.py $root
uv run --no-project --with av==19.1.0 --with mss==10.2.0 --with pillow --with numpy python scripts\exercise_viewer.py $root --movie
$folders = (Get-ChildItem $root -Directory).FullName
.venv\Scripts\python.exe scripts\check_viewer.py @folders
.venv\Scripts\python.exe scripts\check_viewer_pixels.py "$root\picking"
$env:GENESIS_WINDOW = '1'
.venv\Scripts\python.exe -m pytest
Remove-Item Env:\GENESIS_WINDOW
Push-Location apps\desktop
npx tsc --noEmit
npm test
Pop-Location
```

`check_viewer.py` 比较两个运行目录的 world.dll 摘要，并对每份输入重新调用无窗口程序。逐条核对全量 JSON 数值、记录顺序和评价，取消时核对已提交前缀。另验事件代次、帧来源、单调时间、重复帧、跳过数与已显示状态。统计 Hz 使用按下后首次 Present 至首次呈现终点之间的间隔，另列首帧后固定 1 秒的提交计数。`check_viewer_pixels.py` 在指定正视和斜视截图中独立测量支点环标和近侧面右上角。沿正面向外取第一条显著边界，避免把高亮的远侧边缘计作近侧顶点。阈值为 2 个物理像素。

### 变换与所有权

[世界库](../../native/world/include/experiment.hpp)先用同一最终布尔实体积分、再三角化。每个面保留独立节点，应用 OCCT 的位置和反向面，顶点单位为局部 mm。显示在双精度下先消去世界偏移，再转 float。B 将右手世界映射到 Wicked 左手系，保留 X、Y，反射 Z。

```text
B = diag(1, 1, -1)
v_body = B (vertex_local_mm * 0.001 - local_com_m)
t = B (frame.com_m - origin_mm * 0.001)
q_Wicked_xyzw = (-x, -y, z, w)   ←   frame.rotation_wxyz
v_render = t + R(q_Wicked) v_body
```

OCCT 输出外向逆时针三角形。反射后保留索引，按 Wicked 约定用 `(v2-v0) × (v1-v0)` 得到渲染面法向。窗口按实际相机和实体矩阵投影，抖动关闭。拾取先判断投影轴标记，再将物理像素射线逆变换到实体局部系与三角形求交。标尺按支点深度计算。台面与背景放在旋转包围球外，绕到背面时隐藏阻挡视线的布景。材质、灯光和标尺只服务观察。

[ADR-007](../../docs/DECISIONS.md#adr-007)说明运行隔离。`view.json` 包含稳定对象 ID、修订、指纹和几何键，`events.jsonl` 记录会话作品 ID、运行 ID、交互代次与时间，`run-N.json` 保留原始世界报告。`present.time_us` 是已画出的主步，`published` 和 `primary_finished` 在 Present 返回后采样。`done` 表示工作线程连同报告输出已结束。`result_run` 指明终态归属，旧运行可归档，不能写入新视图。单调时钟为主步定速，半步只在后台校核。显示取最新已发布槽位，未显示的中间主步仍保留在原始报告中。

<a id="preflight"></a>

## M2.1a 输入预检修正复测 · 2026-12-14

**复验范围**　基线 `e0e54d7` 在主步发布后才检查观测总数，超限时窗口显示完整运动却没有本轮记录。字符串目标也要等到评价才报错。两项检查现已移到建形前的[世界库预检](../../native/world/src/experiment.cpp)。上限包含初态，计数方法见[无窗口说明](../../native/world/README.md)。本次没有改变渲染、动力学、容差或独立核验脚本。

独立 `gate.py` 在旧版上有 4 项失败，退出码 1。新构建的 9 项全部通过，退出码 0。两种拒绝情形均实测按空格，窗口显示“输入无效”，产生与 CLI 报告相同的 `error.json`，记录为空、两项评价均未完成。没有 `view.json`、`start`、姿态或运行文件。

| 试验参数 | 结果 |
|---|---|
| 1 s，250 μs，999999 Hz | 1000000 个索引逐个核对，4001 个快照和评价完整保留。实窗报告与修正前逐字节相同 |
| 1 s，250 μs，1000000 Hz | 1000001 个索引，CLI 和实窗拒绝，诊断为 `more than 1000000 observations` |
| 字符串目标 `"bad"` | CLI 和实窗拒绝，诊断为 `target_alpha_rad_s2 must be a finite number` |
| 1.0005 s，500 μs | 999500 Hz 产生 1000000 个索引，999501 Hz 超出 1 项。CLI、视图准备入口与实窗均拒绝超限输入 |
| 0.999999 s，999 μs | 1000000 Hz 可用，含初态正好 1000000 个索引 |
| 100000 s，1000000 Hz | CLI 与实窗在总时长乘频率前拦截 100000000001 个索引的请求 |

**实窗回归**　重新构建三个二进制。运行进程的模块表确认 CLI 和窗口均加载各自目录下同一版本的 world.dll。通过 Win32 消息复测 20 个窗口和 25 次求解。证据目录为 `build/m21-final`，旧证据保留在 `build/m21`。上面的复测命令始终使用新目录。仓库内[边界测试](../../tests/test_world_view.py)和[真实窗口测试](../../tests/test_genesis_window.py)不依赖个人验收文件。

| 项 | 结果 | 本轮实测 |
|---|---|---|
| A1 | 通过 | L、T、100 m 平移件与 CLI 全量一致，故意错配的 T 视图被拒绝 |
| A2 | 通过 | 168 DPI，两种尺寸，正视与斜视 16 次命中检查，最大测量偏差 0.9374 px |
| A3 | 通过 | 录像第一轮 149500 μs 画面对应 Present 5405.5798 ms，已发布 599 帧，主求解尚未完成。中途关窗和连续三次取消后第四次完成 |
| A4 | 通过 | 30、60、144 Hz 三档各三轮，实测 29.931–30.002、59.952–60.035、143.945–144.066 Hz，分别跳过 3969、3939、3855 个显示样本。移动相机 59.866 Hz，慢读 10.690 Hz。11 份基准及 2 份录像报告逐字节相同。仅测客户端 Present |
| A5 | 通过 | 正常、错误数值目标 0、零重力、粗步、四种非法输入、极低密度均保持原判。SparseQR 残差失败时保留 0 μs 快照和诊断。扩展边界见上表 |
| A6 | 通过 | `evidence/movie/operation.mp4` 实录 9.101 秒，1440 × 900，271 帧，时间戳递增。同目录保留截图、两轮报告和事件 |

**补充检查**　上表另开 4 个窗口核验长短时长、边界和整数溢出。用 C++ 在内存中传入正负无穷与 NaN，两条入口都拒绝。11 份原有示例输入的全部 CLI 报告与旧版逐字段一致。

**交付与停点**　新压缩包中 `version.json` 记录完整提交及各文件 SHA-256。解压后可从同一目录运行 `Genesis.exe` 及 `world_release.exe start.json`。当前仍为单体单轴，119 Hz 显示器未验证 144 Hz 扫描。转轴标签点击穿透留到 M2.1b。等待独立架构复验，未开始支点编辑或 AI。

## 2026-12-14 首次验收 · e0e54d7

Windows 11 专业版 26200，Intel Core Ultra 9 285K，RTX 5060 Ti，驱动 32.0.16.1074。桌面 3840 × 2160，系统报告 119 Hz。客户区默认 1440 × 900，DPI 168，关闭 VSync。下表路径相对于 `build/m21/evidence`。20 次开窗，25 次启动求解，包括 20 次完成、4 次取消和 1 次数值失败。另有 5 次在输入或版本检查时拦截。

| 项 | 结论 | 可复核证据 |
|---|---|---|
| A1 | 通过 | `movie`、`tee`、`shifted` 使用同版 DLL 对照无窗口。T 板绕 +X，重力沿 −Z，20 ms 共 81 帧。整体平移 (+100 m, −100 m, 0) 的 L 板保留局部运动。`mismatch` 对 L 输入故意提供 T 视图，拒绝显示。原生门禁另测相同 ID 下的异形网格及单顶点篡改 |
| A2 | 通过 | `picking` 正视、斜视各两组，含缩放和 1156 × 756 改尺寸。16 次悬停与点选，分别命中 pin-01、example-01、切口空处和背景。16 张截图估计支点最大偏差 0.0000、偏轴顶点最大偏差 0.9374 物理像素。全部实窗独立数学投影误差小于 0.001 px |
| A3 | 通过 | `movie/middle.png` 第一轮 149500 μs，`wall_ms=5454.5641`，已发布 605 帧，主步尚未结束。`closing` 中途关窗，`restart` 连续取消三次后第四次完成。旧结果到达时当前轮保持独立。无半步、回退、死锁。20 ms 的 T 板不单独作为完成前可见的证据 |
| A4 | 通过，限客户端 Present | 三档各三次，加 `orbit` 与 `slow`，共 11 份报告逐字节相同。无窗口 JSON 逐帧数值零差异。下表给出实测。屏幕 144 Hz 扫描未验 |
| A5 | 通过 | 正常、错误目标、粗步、零重力、四种非法输入和极低密度均符合下表。错误运行未继承成功结论 |
| A6 | 通过 | `movie/operation.mp4` 为 1440 × 900 连续 H.264 实录，约 9.1 秒，271 帧。含选件、选轴、清除、两次试摆、绕看和回位。同目录有 `initial.png`、`middle.png`、`restored.png`、两份报告和按次事件 |

| 显示条件 | 实测 Present 间隔折算 Hz，按轮次 | 帧间隔 P95 毫秒，按轮次 | 每轮跳过的主步 | 每轮在主求解完成前显示的中间帧数 |
|---|---|---|---:|---:|
| 30 Hz | 29.933 / 30.005 / 29.995 | 34.768 / 33.727 / 34.040 | 3969 | 29 |
| 60 Hz | 60.016 / 60.041 / 60.002 | 17.138 / 17.130 / 17.152 | 3939 | 59 |
| 144 Hz | 144.050 / 144.089 / 143.981 | 7.932 / 7.410 / 7.419 | 3855 | 143 |
| 移动相机，目标 60 Hz | 60.000 | 17.788 | 3939 | 59 |
| 读端每帧额外等待 90 ms | 10.674 | 97.653 | 3989 | 10 |

从收到试摆请求到首次提交非零物理时刻的画面，30 Hz 档为 34.861–43.246 ms，60 Hz 为 18.345–26.643 ms，144 Hz 为 8.219–16.915 ms。移动相机为 27.643 ms，慢读为 102.811 ms。起点由程序记录，终点取 Present 返回后的事件，不计键盘硬件和显示器扫描。

单次窗口为 1 秒，包含调度抖动。各档均有实测到达目标的运行，也有略低于目标的运行。以上不能证明持续保底帧率或屏幕端到端延迟。慢读的 10 次中间显示仍对应同样的 4001 个主快照。所有完整基准轮次按 `start → result → release` 返回。CLI 保存物理步序，没有界面事件。对照字段包括质心、wxyz、线速度、轴向及刚体系角速度、时钟、后端、评价与半步校核。窗口报告 SHA-256 为 `cbb8a1d36baaf3fd52b6652a46413aeaa404e2f8767cb136c1239bfdd709d772`。

| 输入 | 起步 | 整段 | 关键读数或诊断 |
|---|---|---|---|
| start / shifted | not_checked | passed | 250 μs，4001 帧，起转约 −105.02189781 rad/s²。原位铰点最大漂移 0.0003454 mm，角误差 0.121055°，相对能量变化 0.144302% |
| tee | not_checked | not_checked | −273.93363011 rad/s² |
| coarse | passed | failed | 1000 μs，保留 1001 帧，角度与能量超限 |
| zero-g | not_checked | incomplete | 全程静止，能量基准不可用 |
| wrong-target | failed | passed | 起步目标为零，主运动与 start 相同 |
| missing-density / wrong-pin / zero-axis / bad-solver | incomplete | incomplete | 分别指出密度、断链、轴向及求解器错误，退出码 1 |
| extreme-density | incomplete | incomplete | SparseQR 残差失败，computation_failed，仅 0 μs 有效 |

**回归**　构建命令及上面的完整回归通过。启用真实窗口的 pytest 143 项通过，TypeScript 类型检查退出码 0，前端 32 项测试通过。Rust 壳未改动。

**范围**　单示例件，无项目装配或 BOM。未验证跨显示器 DPI 切换、实物材质、接触、STEP 输入、多体、超长运行或其他显卡。试摆与校核彼此独立，所有显示数据只读。下一切片的入口是带版本校验的设计事务。本次停在 A 组，未实现支点移动、撤销重做或 AI。
