# Genesis

**以物理规律为基础的工程探索平台 · A physics sandbox for engineering and invention**<br>
C++20 · Open CASCADE Technology 7.9.3 · Project Chrono 10.0 · Wicked Engine 0.72.156 (DX12) · Dear ImGui + ImPlot

**如果一台机器没能完成你给它的任务，你愿意再看它运行一次吗？**<br>
*If a machine failed the task you set it, would you watch it run one more time?*

我想让人从空白工作台出发，亲手造出引擎开发者从未预设的机器——移动一个支点、改变零件尺寸、增加约束或调整负载，都由真实几何与多体物理给出诚实反馈。

A drawing starts with two clicks. The same experiment can be questioned again by another person or a local agent. The original goal stays visible when a new observation changes what you want to build.

[构建并启动 / Build and run](#run) · [第一次动手 / First drawing](docs/LINKAGE.md) · [产品方向 / Product decisions](docs/ROADMAP.md#first-user)

## 第一次打开 · First session

| 想做什么 | 在 Windows 桌面试一试 |
| --- | --- |
| 画自己的机构 | 空白画布上点一个支点，再点一个端点。按 **F5**。改变力矩或阻尼，再看同一根杆。[怎么接下一根杆](docs/LINKAGE.md#画自己的机构) |
| 找出改变结论的起点 | 选「换个起点，还摆得到 90° 吗？」。三个固定时段都满足，启动后 1722.8 ms 开始的一段只摆了 64.67°。拖动时间窗，再看「试试示例 → 改稿」。[核对条件](docs/LINKAGE.md#swing) |
| 交给别人重试 | 在「试读」底部另存所选摆幅问题。对方在连杆画布按 **Ctrl+O** 打开[小问题文件](native/world/examples/ask-swing-picked.json)即可重新求解。若要逐帧核对先前结果，另存[完整读数](docs/LINKAGE.md#revisit)。 |
| 把另一套机构装到同一个工位 | 从画布点「工位 → 02」。两套传动都摆过 90°，第二套却漏掉一次共读。看第 5、6 行，把同一张光卡右移 0.2 mm，再看第 8、9 行的步长分歧。[试用与复算](docs/STATION.md) |

**Try the timing experiment.** Click twice on the empty canvas and press F5. The second example on the right asks whether a 90° swing survives a change of start time. A saved question can be opened in the drawing canvas or passed to the [local observation tool](docs/LINKAGE_AGENT.md#swing).

这里的摆幅是离散输出角的最大值减最小值。例子中的恒力矩和理想关节尚未经过实物验证。原始驱动不足以维持三段摆幅。改稿同时改变了输入力矩与支点，不能把两者的影响混在一起。

<details>
<summary>从一段笔迹走到开孔实体 · From a pen trace to drilled parts</summary>

**能走出 30 mm 的直线吗？** 在「画笔」示例中点「直线 → 试算并找直线」。只用前半段选择笔位，后半段复查。再把支点 D 挪 0.05 mm，看看哪里最先越界。[试试这个问题](docs/LINKAGE.md#stroke)

**Can the pen travel straight for 30 mm?** Pick a pen position using the first half of the recording. Check it on later samples and replay what happens when support D moves by 0.05 mm.

**把试验交给另一个人。** 导出全部读数，对方从空白工作台点「草图 / 试验记录」。应用核对原题和每一帧，再让对方换笔、换角区、量一段你没打算量的运动。[重开一份记录](docs/LINKAGE.md#revisit)

**只给一道题，换一台机器。** 打开「试试示例 → 接力」，选择 BC。两台机器各自选笔，在同一条通道比一比。改稿用了原稿的笔位会怎样？[接手通道](docs/LINKAGE.md#route) · [生成双机对照](docs/LINKAGE_AGENT.md#notebook)

**只做一台，先试哪张图？** [六张图、同一道题](docs/LINKAGE_AGENT.md#choice)。先写下判断，揭开各位置和步长的读数。再把每次至少 45 ms 调到 55 ms，看看自己会不会改主意。

**六张都不合适，能不能再改两个点？** [摊开 360 张尝试](docs/LINKAGE_AGENT.md#layouts)，看哪些要复查，保留没算完整的和两档步长不同意的，再换回原笔试一次。

**八个方向都试过，够了吗？** [打开位移回放](docs/LINKAGE_AGENT.md#offsets)，再选一个同距离的方向。对比两档步长，看看越界发生在入口前还是行程中。

**真能装在一起吗？** 打开「清单 → 检查初始实体干涉」，逐对读出[重叠体积与间距](docs/LINKAGE.md#interference)。理想平面运动可以成立，几件实体仍可能占用同一空间。

**分层、开孔后再试。** 桌面点「看实体 → 侧视」，按 F5 看分层的板件运动。也能用[离线三维回放](docs/LINKAGE.md#bores)切换共面稿和五种孔径。再做一轮[圆周位移复查](docs/LINKAGE_AGENT.md#circle)，直接定位到两种步长出现分歧的那一次经过。

</details>

<details>
<summary>比较两站交接与测量条件 · Inspect the handoff between stations</summary>

[一次搬运失败引出的新用途 · A new use for a failed transfer](docs/ROADMAP.md#discovery)

[只够做一次样机试验，我该先试什么？ · Which prototype would you test first?](docs/ROADMAP.md#prototype)

**现在可以自己做这次试验。** 打开 `Genesis.exe`，在空白工作台右侧依次试 **C5、E、L**，切换时用“试验 → 缓冲停放 · 快速来料”。三次来料相同，看看哪一次既能完成运动观察，又能在下一站停稳。[桌面复现](apps/world_viewer/README.md#handoff) · [无窗复算](native/world/README.md#handoff) · [下一次试制](docs/ROADMAP.md#next-build)

**Try the handoff.** Open C5 on the right of the empty workbench, then use the Trial menu to try E and L with the same incoming part. Can it keep moving through inspection and still stop in the next station?

**如果只读一个数。** 在“试验 → 工件交接”的复核页载入另一套仿真，填入仪器误差，看看两份预测最容易在哪一帧区分。若只允许一次试制，还要把其他工况放回去[再核对一次](docs/ROADMAP.md#如果只允许读一个数)。

**One reading.** Compare a second simulation in the review panel and enter the instrument limits. Check whether the suggested time still distinguishes the other plausible predictions.

</details>

**给智能体一个可复查的问题。** 不接模型也可以直接运行[问题文件](docs/LINKAGE_AGENT.md)，保留原图、摘要和完整试验。可选的本机 MCP 接口能在副本中试一张改图，不能写入作品。还可以[生成离线实验手记](docs/LINKAGE_AGENT.md#notebook)，让另一位创作者拖动笔尖，带走新的问题。

[架构基线 / Architecture](docs/ARCHITECTURE.md) · [开发路线图 / Roadmap](docs/ROADMAP.md) · [架构决策 / Decisions](docs/DECISIONS.md) · [工程契约 / Contributing](AGENTS.md) · [构建与运行 / Run](#run)

---

## 核心架构 · Architecture

```mermaid
flowchart LR
    D["设计修订<br/>Design revision"] --> G["几何与物性<br/>OCCT 7.9.3"]
    G --> M["拓扑与模型编译<br/>Eigen SVD/QR"]
    M --> W["正向动力学<br/>Chrono 10.0"]
    W --> V["只读 3D 视口<br/>Wicked DX12"]
    W --> E["独立物理评价<br/>Energy & Trajectory"]
```

- **世界内核 (`native/world/`)**：C++20 共享库 `world.dll` + 无窗口 CLI `world_release.exe`。管理不可变版本设计、原子事务历史、永久零件/连接编号、同版 BOM、严格 JSON 校验、`genesis.work` v1–v10 可编辑存档、快照传感器与确定性 ZOH 软 PLC，以及独立交接判定、方案对照和外部读数复核。
- **几何与 CAD 互通 (OCCT 7.9.3, LGPL-2.1 动态链接)**：确定性 B-Rep 拉伸/解析曲线/孔·槽·盲腔/边圆角·倒角/自定义工作平面/6-DOF 位姿、精确质量/质心/惯量张量积分，以及 STEP AP242 导入导出、glTF 2.0（`.glb`/`.gltf`）与 STL 导出。
- **正向多体动力学 (Project Chrono 10.0, BSD-3)**：双精度 Bullet（`CH_USE_BULLET_DOUBLE=ON`）接触与库仑干摩擦（NSC + SMC）、五类空间运动副与行程硬限位、线性/扭转弹簧、齿轮/皮带/丝杠耦合、正向电机速度-转矩包络曲线、独立半步校核与能量收支核算。
- **原生现代客户端 (`apps/world_viewer/`)**：Windows x64 DX12 原生客户端 `Genesis.exe`（Wicked Engine DX12 + MIT Dear ImGui Docking + ImPlot），内置停靠工作区、3D 平移/旋转 Gizmo、同版 BOM、实时遥测曲线、自动化·PLC 面板与 WinHTTP/DPAPI 加密多零件 AI 辅助对照。

四阶段路线图（**Stage 1 CAD I/O 与 3D 建形 → Stage 2 接触摩擦与新关节 → Stage 3 现代 UI → Stage 4 传感/软 PLC/多零件 AI**）已全部落地，详见 [架构基线](docs/ARCHITECTURE.md)、[开发路线图](docs/ROADMAP.md) 与 [架构决策录](docs/DECISIONS.md)。

<a id="run"></a>

## 构建与运行 · Build & Run

**环境要求**：Windows x64 · PowerShell · Visual Studio 2022 Desktop C++ (v143) · Windows SDK (`10.0.26100.0`+) · CMake · Ninja · Git · curl · tar (zstd) · DX12 GPU。

首次构建自动下载并缓存依赖至 `build/world-deps/` 与 `build/viewer-deps/`：

```powershell
# 1. 构建 C++ 世界内核（world.dll / world_release.exe / 契约测试）
.\scripts\build_world.ps1

# 2. 构建原生 DX12 客户端（Genesis.exe）
.\scripts\build_viewer.ps1

# 3. 启动原生客户端
& .\build\world_viewer\Genesis.exe
```

**无窗口求解示例**：

```powershell
.\build\world\world_release.exe native\world\examples\plate.json
```

**环境检查与无窗回归测试**

```powershell
.\.venv\Scripts\python.exe scripts\check_env.py
.\.venv\Scripts\python.exe -m pytest tests/test_architecture_gates.py -q
.\.venv\Scripts\python.exe -m pytest tests/ -q
```

---

## 参考资料 · References

- [架构基线与能力矩阵](docs/ARCHITECTURE.md) · [四阶段完成度路线图](docs/ROADMAP.md) · [架构决策录 (ADR)](docs/DECISIONS.md) · [工程契约](AGENTS.md)
- [无窗口求解器说明](native/world/README.md) · [原生客户端操作说明](apps/world_viewer/README.md)
