# Genesis

**[⬇ 下载试玩包 · Download for Windows x64](https://github.com/bliss-fox/Genesis/releases/download/playtest-2026.12.30/Genesis-Maker-Candy.zip)** · ZIP 75.4 MB · [发行说明 / Release notes](https://github.com/bliss-fox/Genesis/releases/tag/playtest-2026.12.30)

Genesis is a mechanical sandbox. Build a candy dispenser or draw with gears.<br>
Genesis 是一款机械沙盒。你可以搭一台糖果机，也可以用齿轮画花。

<table>
<tr>
<td width="50%" align="center" valign="bottom"><strong><a href="docs/screenshots/candy-dispenser.png">糖果机 · Candy dispenser</a></strong><br>
<a href="docs/recordings/candy-dispenser.gif"><picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/screenshots/candy-dispenser.png">
  <img src="docs/recordings/candy-dispenser.gif" alt="偏心轮转动，弹簧推头把糖推入接糖杯 / A cam turns and a spring-loaded pusher sends the candy into the cup">
</picture></a></td>
<td width="50%" align="center" valign="bottom"><strong><a href="docs/screenshots/torque-comparison.png">力矩对照 · 100% vs. 75% torque</a></strong><br>
<a href="docs/recordings/torque-comparison.gif"><picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/screenshots/torque-comparison.png">
  <img src="docs/recordings/torque-comparison.gif" alt="左侧原动力在第四下放糖，右侧 75% 动力在第三下放糖 / The candy releases on press four at full torque (left) and press three at 75% (right)">
</picture></a></td>
</tr>
<tr>
<td width="50%" align="center" valign="bottom"><strong><a href="docs/screenshots/drawing-wheel.png">行星绘图机 · Draw with gears</a></strong><br>
<a href="docs/recordings/drawing-wheel.gif"><picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/screenshots/drawing-wheel.png">
  <img src="docs/recordings/drawing-wheel.gif" alt="齿轮沿内齿圈滚动，三支笔逐瓣画出彩色花纹 / A gear rolls inside a ring as three pens trace a flower petal by petal">
</picture></a></td>
<td width="50%" align="center" valign="bottom"><strong><a href="docs/screenshots/mechanical-swallow.png">机械燕 · Mechanical swallow</a></strong><br>
<a href="docs/recordings/mechanical-swallow.gif"><picture>
  <source media="(prefers-reduced-motion: reduce)" srcset="docs/screenshots/mechanical-swallow.png">
  <img src="docs/recordings/mechanical-swallow.gif" alt="两只齿轮带动连杆，机械燕上下振翅 / Two gears drive the connecting rods that flap the swallow’s wings">
</picture></a></td>
</tr>
</table>

<sub>实机慢放。点动图放大，点标题看完整截图。<br>Slow-motion replays. Click a GIF to enlarge it or click its title for the full screenshot.</sub>

Extract the ZIP to a writable folder, open `Genesis.exe` and press **F5**.<br>
完整解压到可写目录，双击 `Genesis.exe`，点橙色的「发一颗」或按 **F5**。

**运行环境 · Requirements**　Windows x64 · AVX · DirectX 12 · Visual C++ x64 Runtime · 简体中文界面 / Chinese UI

[自由造物台 / Maker](docs/MAKER.md) · [构建并启动 / Build and run](#run) · [创作画布 / Creative canvas](docs/STUDIO.md) · [画自己的机构 / Draw a mechanism](docs/LINKAGE.md) · [产品方向 / Product decisions](docs/ROADMAP.md#first-user)

## 第一次打开 · First session

**Will the machine dispense candy with the motor off?** Drag the timeline to compare both runs. Move a spring anchor and press **F5** to try again.<br>
**电机断电，糖还会跑出来吗？** 拖动时间轴，对照通电和断电的两次回放。挪动弹簧挂点，按 **F5** 再试一次。

**Can it wait for the fourth press?** Open **新建 → 数到几才发糖**, press **F5**, then try **过程 → 75%**. Does each press still advance the rack by one tooth?<br>
**能等到第四下才发糖吗？** 选「新建 → 数到几才发糖」，按 **F5**，再点「过程 → 75%」。每按一下，棘条还会刚好走一齿吗？

**What would you change next?** Save a version with **留一版** or set a challenge with **我的规矩**. Open **新建** to try **最后一颗糖** or start from a blank board. Press **M** to reuse a mechanism.<br>
**机器已经照你的意思做到了。你还想改哪里？** 点「留一版」保存作品，或在「我的规矩」里给别人留个挑战。打开「新建」试试「最后一颗糖」，也可以从空白底板开始，按 **M** 复用自己的组件。

### Drawing workshop · 原创作工坊

Press **F9** or launch with `--studio` to draw with gears. In the workshop, press **8** to try the mechanical swallow.<br>
按 **F9** 或用 `--studio` 启动，进入行星绘图机。在工坊里按 **8**，试试让机械燕振翅。<br>
Press **F3** for [小齿, your workshop companion](docs/STUDIO.md#companion). Select the ten-gear example or press **9**, **0** or **Shift+9** to compare six sliders driven by one motor.<br>
按 **F3** 叫出创作伙伴小齿。点「十轮双分流」或按 **9**、**0**、**Shift+9** 试试[四种六联机](docs/STUDIO.md#multicrank)，比较同一台电机带动的六路滑块。<br>
Use **F1** to reverse the drag axes, or press **F2** to look around without dragging. Click or press **Esc** to release the mouse.<br>
按 **F1** 设置拖拽反转，或按 **F2** 直接移动鼠标转头。单击或按 **Esc** 释放鼠标。<br>
Drag the pen inward, press **G** to see the full drawing and **E** to lift the paper.<br>
把笔尖向轮心拖动，按 **G** 看完整图案，按 **E** 取下画纸。<br>
Click the small gold pendant on the left, then take the wingtip example out of its case and drag the pen toward the hinge.<br>
点左手边的金边饰章，从[珐琅匣](docs/STUDIO.md#enamel)取出「翠羽」示例，把笔从羽尖拖向翼轴。<br>
Click the spare gears under the lamp or press **Y**. Put a wheel on the board and press **G** to see the first full cycle.<br>
点灯下的备用轮或按 [**Y** 借笔换轮](docs/STUDIO.md#paper-gear)。将一只轮拖到底板上，按 **G** 看两轴的首个周期。<br>
Press **F6** on the gear bench. Hold the red button for one beat, then release to try a different torque. Press **Enter** to keep an improvement.<br>
在齿轮台按 [**F6** 拿起秒表](docs/STUDIO.md#chronograph)。按住红钮定一拍，松手试算。更接近目标时按 **Enter** 采用。<br>
Or press **Shift+P**, draw one stroke and try the three machines below the paper. Press **R** to see the actual direction and **Enter** to adopt a design.<br>
也可以按 **Shift+P** 画一笔，点纸下的三张样稿试机器。按 **R** 看实际落笔方向，按 **Enter** 采用。<br>
Move a probe, then open **Shift+P** again to compare your new trace against the pencil original.<br>
移动探针，再按 **Shift+P**，对照原稿看看自己改出的线。<br>
Press **F10** to keep a version. Change the drawing, save again and compare the two with **O** and **C**.<br>
按 **F10** 留一版。改完再留一版，按 **O** 打开「我的作品」，按 **C** 对照。<br>
Turn the measured line into an enamel pendant with **F8**. Drag to tilt, double-click for detail and press **F10** to keep it.<br>
按 [**F8** 打开珐琅匣](docs/STUDIO.md#enamel)，让实测笔迹成为饰章。拖动翻看，双击凑近，按 **F10** 收藏。<br>
Press **Ctrl+D** to save an unfinished idea locally, then **U** to pick it up again.<br>
按 **Ctrl+D** 把还没做完的想法存到本机，按 **U** 继续创作。<br>
Press **H** to spin the [turntable](docs/STUDIO.md#turntable), then click the machine in front to try it.<br>
按 **H** 转动陈列台，点面前的模型，取出机器试一试。


| 想做什么 | 试一试 |
| --- | --- |
| 降低力矩 | **1** 进入雨刷摇杆，按 **E** 搜索预设，再按 **E** 试中间值。0.042 N·m 是最低达标预设，0.041 N·m 也能通过两种步长的采样检查。[摆幅的反例](docs/STUDIO.md#wiper) |
| 画出另一条曲线 | **2** 回到双摆画笔，按 **Enter** 输入 `125%`，看同一次运动在杆的延长线上留下什么。 |
| 比较长短 | **3** 进入重力摆，按 **E** 比较三种杆长，点击过线时间定位到对应样本。也可拖动杆端或输入 `杆长 240 mm`。 |
| 自己画 | **4** 进入我的草图。点两下连出一根杆，右键收笔试算。也可按 **Enter** 输入 `画个三连摆`。[继续画](docs/LINKAGE.md#画自己的机构) |
| 试单缸发动机 | **5** 回到[单缸机试验](docs/STUDIO.md#engine)。**G** 定位峰值，**M** 开关阀门拟音。在 **Q** 中可以将装配复制到工程工作台。 |
| 改飞轮，接输出轮 | 在单缸机按 **T** 拖动减重孔，**Shift+G** 装一只输出轮，拖左轮中心调制动。**C** 看首次换阀分歧，**Y** 带这只轮去齿轮台。试试[两台能从同一零件继续生长的机器](docs/STUDIO.md#flywheel)。 |
| 用齿轮画画 | **6** 回到[行星绘图机](docs/STUDIO.md#rose)。**C** 换墨色，**N** 换笔数。F10 同时保存图片、输入配方和已画出的 SVG 墨迹。 |
| 自己搭传动 | **7** 打开[齿轮工作台](docs/STUDIO.md#train)。N 新底板，G 接轮，拖轮轴、换齿数，E 试算，C 比较起转。 |
| 把转动变成往复 | 在齿轮台点一只轮，按 **Shift+G** [摆放滑块](docs/STUDIO.md#shuttle)。拖红销改变偏心，拖滑块改变杆长，按 **E** 试转，**P** 让滑块画画。 |
| 让自己装的轮挥动翅膀 | 从滑块上拖玉色提钮，或在齿轮台按 **X** [装单翼](docs/STUDIO.md#hinge)。拖金轴移支点，拉红宝石改翼长，点一下让翼尖执笔。 |
| 让滑块够到一盏灯 | 在「曲柄滑块」按 **Shift + .** [把灯夹到最远刻度](docs/STUDIO.md#rail-lamp)，看差距，按 **E** 试算建议的改动。灯位不动，**Ctrl+Z** 回到原设计。 |
| 给齿轮装上双翼 | **8** 进入[机械燕](docs/STUDIO.md#swallow)，拖翼尖或红销，**C** 看起转，**K** 拆开看。用 **Y** 往返齿轮台与燕翼支架。 |
| 用运动件画画 | 在 **5、7、8** 试算完成后按 [**P** 装观察笔](docs/STUDIO.md#imprint)，拖笔和纸夹，按 **T** 套印，**E** 展开，Shift 拖动时间轴截取，**F10** 保存原笔迹与画稿。 |
| 不想打字 | 按住 **V** 说“画九瓣花”，松开后查看预览。确认后执行。需要 Windows 本机中文语音引擎。 |
| 请 AI 帮忙 | 按 **Enter** 选「接入 AI」，可选 OpenAI、Claude、Gemini、DeepSeek 或自定义网关。模型建议先预览。按 **Q** 继续写待探索的想法。[连接与隐私](docs/STUDIO.md#models) |
| 查看依据与复算 | **B** 查看本次试算和同版零件清单。**Ctrl+S** 保存行星绘图、轮系或机械燕配方、单缸机输入、连杆示例问题或个人草图，**Ctrl+O** 重开。要逐帧核对先前结果，从「更多 → 完整连杆工具」导出[完整读数](docs/LINKAGE.md#revisit)。 |
| 专注看运动 | **F11** 全屏，**Tab** 隐藏操作和量测辅助线，**F** 镜头归位。右上角「…」可进入[我的工位](docs/STATION.md)和三维工作台。 |

The workshop renders the local geometry and recorded poses. The engine is a spatial closed loop. The three linkage exercises use planar mechanisms with ideal joints. The HDR panorama, fixtures, fasteners and tracer lights are visual aids. [Try the wiper experiment](docs/LINKAGE_AGENT.md#swing) to see why a passing sample check cannot establish real-world wiping performance.


<details>
<summary>从一段笔迹走到开孔实体 · From a pen trace to drilled parts</summary>

**能走出 30 mm 的直线吗？** 在「画笔」示例中点「直线 → 试算并找直线」。只用前半段选择笔位，后半段复查。再把支点 D 挪 0.05 mm，看看哪里最先越界。[试试这个问题](docs/LINKAGE.md#stroke)

**Can the pen travel straight for 30 mm?** Pick a pen position using the first half of the recording. Check it on later samples and replay what happens when support D moves by 0.05 mm.

**把试验交给另一个人。** 导出全部读数，对方按 Ctrl+O 打开记录。应用核对原题和每一帧，再让对方换笔、换角区、量一段你没打算量的运动。[重开一份记录](docs/LINKAGE.md#revisit)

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

**现在可以自己做这次试验。** 打开 `Genesis.exe`，按 **F9** 进入原工坊，选「更多 → 更多示例与工具」，依次试 **C5、E、L**，切换时用“试验 → 缓冲停放 · 快速来料”。三次来料相同，看看哪一次既能完成运动观察，又能在下一站停稳。[桌面复现](apps/world_viewer/README.md#handoff) · [无窗复算](native/world/README.md#handoff) · [下一次试制](docs/ROADMAP.md#next-build)

**Try the handoff.** Open C5 on the right of the empty workbench, then use the Trial menu to try E and L with the same incoming part. Can it keep moving through inspection and still stop in the next station?

**如果只读一个数。** 在“试验 → 工件交接”的复核页载入另一套仿真，填入仪器误差，看看两份预测最容易在哪一帧区分。若只允许一次试制，还要把其他工况放回去[再核对一次](docs/ROADMAP.md#如果只允许读一个数)。

**One reading.** Compare a second simulation in the review panel and enter the instrument limits. Check whether the suggested time still distinguishes the other plausible predictions.

</details>

**给智能体一个可复查的问题。** 不接模型也可以直接运行[问题文件](docs/LINKAGE_AGENT.md)，保留原图、摘要和完整试验。可选的本机 MCP 接口能在副本中试一张改图，不能写入作品。还可以[生成离线实验手记](docs/LINKAGE_AGENT.md#notebook)，让另一位创作者拖动笔尖，带走新的问题。

[架构基线 / Architecture](docs/ARCHITECTURE.md) · [开发路线图 / Roadmap](docs/ROADMAP.md) · [架构决策 / Decisions](docs/DECISIONS.md) · [工程契约 / Contributing](AGENTS.md) · [构建与运行 / Run](#run)

---

## 核心架构 · Architecture

C++20 · Open CASCADE Technology 7.9.3 · Project Chrono 10.0 · Wicked Engine 0.72.156 (DX12) · Dear ImGui + ImPlot

```mermaid
flowchart LR
    D["设计修订<br/>Design revision"] --> G["几何与物性<br/>OCCT 7.9.3"]
    G --> M["拓扑与模型编译<br/>Eigen SVD/QR"]
    M --> W["正向动力学<br/>Chrono 10.0"]
    W --> V["只读 3D 视口<br/>Wicked DX12"]
    W --> E["独立物理评价<br/>Energy & Trajectory"]
```

- **世界内核 (`native/world/`)**：C++20 共享库 `world.dll` + 无窗口 CLI `world_release.exe`。管理不可变版本设计、原子事务历史、永久零件/连接编号、同版 BOM、严格 JSON 校验、`genesis.work` v1–v11 可编辑存档、快照传感器与确定性 ZOH 软 PLC，以及独立交接判定、方案对照和外部读数复核。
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
