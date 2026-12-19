# Genesis

**以物理规律为基础的工程探索平台 · A physics sandbox for engineering and invention**<br>
C++20 · Open CASCADE Technology · Project Chrono · Wicked Engine

**如果一台机器没能完成你给它的任务，你愿意再看它运行一次吗？**<br>
*If a machine failed the task you set it, would you watch it run one more time?*

也许你想让一根轴摆得更远。它没做到。再看一遍，你却发现它去得慢、回得快。这个原本没写进任务书的现象，能不能用在另一台机器上？

我想让人从空白工作台出发，亲手造出引擎开发者从未预设的机器。更期待有一天，创作者能从自己的作品里，发现动手之前连自己也没想到的可能性。

Suppose a shaft swings through a smaller angle than you intended. Watch again. It takes its time on the outward stroke and hurries back. Could that unexpected motion be useful in another machine?

I want people to start at an empty workbench and build mechanisms the engine’s authors never anticipated. I’m even more curious about what inventors might discover in their own work that they never imagined at the outset.

> **最终，我希望自己能够创造出那些让别人也成为创造者的工具。**<br>
> **Ultimately, I want to make tools that help other people become creators too.**<br>
> [三个项目的共同愿景 / Our shared vision](docs/PROJECT_VISION.md#shared-vision)

[项目愿景 / Vision](docs/PROJECT_VISION.md) · [总体蓝图 / Blueprint](docs/WORLD_ENGINE.md) · [运行 / Run](#run) · [阶段记录 / Release status](docs/ARCHITECTURE.md#genesis-release)

**现在可以试什么？** [M2.6 已通过独立验收](docs/reviews/M2.6.md)。可以在原生窗口搭建平面刚体机构、设置有限转矩与粘性阻尼负载，试动、保存、离线重开。[M3 首台机械](docs/GENESIS_ROADMAP.md#m3)的四项现场结果仍待核验。上面的快回情景是假想例子。

**What can I try today?** M2.6 passed independent review. Build a planar mechanism, apply a finite torque and a viscous load, run it, save it and reopen it offline. All four M3 checks with the creator are still pending. The quick-return example above is illustrative.

## 产品蓝图 · Product blueprint

以下描述长期体验。已验证范围见[实现进度](#status)。<br>
The following sections describe the intended experience. See [implementation status](#status) for verified capabilities.

**从零件到机器。** 在三维空间绘制轮廓、设定材料与尺寸、选择机架。在零件的局部坐标系中定义运动副，修改连杆长度或支点后，系统指出受影响的连接。设计者可以从同一初态重跑不同版本，比较行程、峰值转矩和负载做功，保存可继续编辑的作品与试验依据。

**From parts to machines.** Sketch profiles, assign materials and dimensions, and fix a frame. Define joints in part-local coordinates. Moving a pivot or changing a link length exposes the affected connections. Replay each revision from the same initial state to compare travel, peak torque, and work delivered to the load. Save the editable design alongside its experiment history.

**从意外到发现。** 让未达标的原题留在原处，在副本里提出新假设。例如量出同一段角度内的往返时间，再改变负载或减小步长，分别检查差异是否稳定。人可以改变目标，评价目标却不能反过来驱动物体。[怎样检验一次发现](docs/WORLD_ENGINE.md#discovery)

**From an observation to an experiment.** Keep the failed trial and ask a new question in a copy. Time both strokes over the same angular interval. Vary the load and refine the time step in separate trials. Does the difference hold up? A new goal can change the verdict. It must never drive the motion. [Exploring a result](docs/WORLD_ENGINE.md#discovery)

**从机器到工厂。** 同一工件经过夹持、搬运和释放，在工位之间传递。传感器读取物理状态，PLC 按周期采样并更新执行器。移走夹块后，工件是否仍被约束、到位信号是否触发、下一工位是否启动，都可以沿时间线追查。

**From machines to factories.** Follow a workpiece through clamping, transfer, and release. Sensors observe the physical world and PLCs update actuators on their own scan cycles. Remove a clamp and trace the consequences through the workpiece motion, the arrival signal, and the next station’s start condition.

<details>
<summary>设计版本与装配清单 · Revision-aware bills of materials</summary>

装配视图使用与设计同版的 BOM。加工件与标准件分组列出名称、编号、计划用量和所选装配的实例数，分别汇总种数与件数。采购总成、内部件保留原类别。缺失的类别或数量标为“待确认”。演示数据标为“示例”，单独展示和计数。

Use the BOM for the design revision. Group machined and standard parts separately, listing names, part numbers, planned quantities, and counts in the selected assembly. Total distinct parts and units per group. Preserve categories for purchased assemblies and internal parts. Flag missing categories or counts as pending confirmation. Label and count examples separately.

</details>

## 核心架构 · Target architecture

```mermaid
flowchart LR
    D["设计修订<br/>Design revision"] --> G["几何与物性<br/>OCCT"]
    G --> M["模型编译<br/>Model compiler"]
    M --> W["世界步进<br/>C++20 · Chrono"]
    W --> S["传感器采样<br/>Sensors"]
    S --> C["控制与驱动<br/>PLC · Actuators"]
    C --> W
    W --> V["只读视图<br/>Wicked Engine"]
    W --> E["独立评价<br/>Run analysis"]
```

| 层 / Layer | 设计约束 | Engineering contract |
| --- | --- | --- |
| 世界内核 / World kernel | C++20 内核用可撤销事务提交编辑，稳定 ID 贯穿设计历史。重开作品分配新会话，旧试算失去写回权。 | Reversible transactions preserve object identity across revisions. Reopening a design starts a new session and invalidates pending writes from previous runs. |
| 模型编译 / Model compiler | OCCT 从 B-Rep 和密度计算质量、质心及惯量。统一坐标系与 SI 单位，让约束、碰撞形状和显示网格指向同一修订。 | Derive mass, center of mass, and inertia from the solid and its density. Resolve frames and SI units, then build constraints, collision proxies, and meshes from one revision. |
| 求解与控制 / Dynamics & control | 强耦合机构由同一个 Chrono 世界推进。扫描边界锁存传感器输入，控制指令按延迟生效。每个状态量只有一个写入者。 | Advance coupled bodies in one Chrono world. Latch sensor inputs at scan boundaries and apply commands after their specified delay. Each state variable has one writer. |
| 视图与记录 / View & telemetry | Wicked Engine 读取已提交的快照。记录器按仿真时钟保存实际输入、状态与诊断，改变帧率不影响控制采样。 | Wicked Engine renders committed snapshots. The recorder captures inputs, states, and diagnostics in simulation time. Display cadence cannot change controller sampling. |

**AI 辅助设计。** 设计者锁定不可改的关系，模型对合法候选排序，工具在隔离副本中试算。采纳某个方案时，内核通过手工编辑使用的事务入口提交变更，在正式修订上重新求解。人可以拒绝、撤销或全程关闭辅助。

**AI-assisted design.** The designer locks essential relationships. A model ranks admissible edits and tools test them in isolated copies. Accepting a proposal commits the selected operations through the manual editing path and triggers a fresh solve on the actual design. The designer can reject, undo, or disable assistance.

**当另一个人接手。** 我希望他能带着自己的问题打开作品，质疑我的判断，关掉 AI，再做一次实验，最后把机器改成他需要的样子。衡量辅助的价值，也要看人能否坚持自己的设计思路、在下一道陌生题上独立作判断。[四种可拒绝的帮助](docs/WORLD_ENGINE.md#creative-ai) · [与 ReplayDelta、TraceDesk 的协作设想](docs/WORLD_ENGINE.md#collaboration)

**When someone else takes over.** I want the next person to open the design with a question of their own, challenge my reasoning, turn off AI, run an experiment and adapt the machine to their needs. A useful assistant leaves people better able to defend their own design choices and tackle an unfamiliar problem. [AI roles](docs/WORLD_ENGINE.md#creative-ai) · [Optional integrations](docs/WORLD_ENGINE.md#collaboration)

### 如何验证机器在做功 · Verifying power transmission

首台机械的[验收目标](docs/GENESIS_ROADMAP.md#machine)只规定功能。让单向转动的输入轴带动另一根轴克服阻力往复摆动，结构由创作者决定。对含重力势能的机械能记账时，将负载吸收的功与其他耗散分开，检查能量残差。

The [first machine trial](docs/GENESIS_ROADMAP.md#machine) specifies a function and leaves the mechanism open. A continuously rotating input must drive an oscillating output against resistance. Include gravitational potential in mechanical energy and account for work absorbed by the load separately from other losses.

$$
r_E = W_{\mathrm{in}} - \Delta (T + V) - W_{\mathrm{load}} - E_{\mathrm{loss}}
$$

从相同初态切断驱动、改变负载、减半步长，分别核对运动、约束残差和能量收支。只改目标摆幅时，轨迹应保持不变。系统要区分动力不足、模型超出适用范围和数值求解失败。

Repeat from the same initial state with power removed, a different load, and a halved time step. Check the trajectory, constraint residuals, and energy balance. Changing only the target amplitude must leave motion unchanged. Report insufficient torque, unsupported physics, and solver failure separately.

<a id="status"></a>

## 实现进度 · Implementation status

| 阶段 / Milestone | 当前边界 | Scope |
| --- | --- | --- |
| [M2.3](docs/reviews/M2.3.md) · [M2.4](docs/reviews/M2.4.md) | 单件造形、可编辑存档、多零件世界已独立验收。 | Independent review complete for part editing, editable archives, and multi-part designs. |
| [M2.5](docs/reviews/M2.5.md) | 自由连接与重力试动的创作、保护两个出口均已独立通过。 | Independent review passed for creating planar mechanisms and protecting designs during editing and gravity trials. |
| [M2.6](docs/reviews/M2.6.md) | 有限恒转矩、可调粘性阻尼、断能计功及存档保护在指定工况下已独立通过。 | Independent review covered finite constant torque, adjustable viscous damping, work across power cutoff and archive integrity in the tested cases. |
| [M3](docs/GENESIS_ROADMAP.md#m3) | 亲手创造、带载运行、因果对照、重开再改四项均待现场核验。M3 通过后恢复完整 AI 验收。 | Pending on-site trials cover original design, work under load, a controlled change and editing after restart. Full AI evaluation resumes after M3. |
| 适用范围 / Limits | 当前限平面刚体、理想固定连接与旋转副。接触、摩擦、柔性、产线与实物性能另需验证。 | The current model covers planar rigid bodies, fixed joints and ideal revolute joints. Contact, friction, flexibility, production lines and real hardware need separate evidence. |

**内核实现 / Inside the kernel**　[连接拓扑 / Topology](native/world/src/connections.cpp) · [质量特性 / Mass properties](native/world/src/geometry.cpp) · [多体求解 / Dynamics](native/world/src/dynamics.cpp) · [连接测试 / Joint tests](tests/test_m25_headless.py) · [能量测试 / Energy tests](tests/test_m26_headless.py)

M2.5 用雅可比矩阵的秩检查约束。每个可动刚体单独限制出平面运动，旋转副只需约束两个锚点在平面内重合。求解器先计算一致的初始加速度和约束反力，再用固定步长 HHT 积分。[数值方法与复核](native/world/README.md#m25)

M2.5 checks constraint rank using the Jacobian. Each moving body is confined to the plane, so a revolute joint needs only two equations for anchor coincidence. The solver computes consistent initial accelerations and reactions before fixed-step HHT integration. [Numerical methods and checks](native/world/README.md#m25)

<a id="run"></a>

## 运行 Genesis · Run Genesis

Windows x64 · PowerShell · Visual Studio 2022 C++ · Windows SDK · CMake · Ninja · Git · curl · tar with zstd

在仓库根目录运行，首次构建联网获取依赖。原生视口还需要 DX12、v143 和 Windows SDK 10.0.26100.0。<br>
Run from the repository root. The first build downloads dependencies. The native viewer also requires DX12, v143, and Windows SDK 10.0.26100.0.

**[原生窗口 / Native viewer](apps/world_viewer/README.md#m26)**

```powershell
.\scripts\build_viewer.ps1
& .\build\world_viewer\Genesis.exe --assist off
```

画出第一件，按 `A` 添加零件、`M` 指定机架、`J` 编辑连接。按住 `Space` 试动，松开复位。选好旋转副后按 `T` 配置动力与负载，`Enter` 确认。`F5` 启动，`F6` 暂停或继续回放，`F7` 停止，`F9` 复位。`Ctrl+S` 保存作品。<br>
Draw the first part. Use `A` to add a part, `M` to set the frame, and `J` to edit joints. Hold `Space` for a quick trial and release to reset. With revolute joints in place, use `T` to configure drive and load, then confirm with `Enter`. Use `F5` to run, `F6` to pause or resume playback, `F7` to stop and `F9` to reset. Save with `Ctrl+S`.

**[无窗口求解 / Headless solver](native/world/README.md)**

```powershell
.\scripts\build_world.ps1
.\build\world\world_release.exe native\world\examples\plate.json > build\plate-run.json
(Get-Content -Raw build\plate-run.json | ConvertFrom-Json).records |
    Format-Table revision, initial_alpha_rad_s2, reference_alpha_rad_s2, absolute_error_rad_s2
```

[单件示例](native/world/examples/plate.json)对照两个支点的初始角加速度。多体请求另用 `world_release.exe --assembly`。<br>
The [single-body example](native/world/examples/plate.json) compares initial angular acceleration at two pivots. Multi-body requests use the separate `world_release.exe --assembly` mode.

<details>
<summary>上一代装配工作台 · Legacy assembly workbench</summary>

旧工作台保留 STEP 导入、装配约束、干涉复核、逆动力学、局部接触与工程导出。它有独立的里程碑。[桌面端](apps/desktop/)使用 Tauri、React 与 Three.js。[Python 服务](packages/engine/src/assembly_engine/)以 MuJoCo 做单驱动逆动力学、NumPy 求支承平衡，另有 [C++ 扩展](native/asm_kernel/)。

The earlier workbench retains STEP import, assembly constraints, interference analysis, inverse dynamics, local contact, and export. Its milestones are separate. The desktop uses Tauri, React, and Three.js. A Python service uses MuJoCo for single-drive inverse dynamics and NumPy for support reactions, with a native C++ extension.

在已装好依赖的 Python 3.12 环境运行。`dev.py` 启动前端与本地计算服务，端口分别为 1420 和 18420。<br>
With the Python 3.12 environment and frontend dependencies prepared, `dev.py` starts the web frontend and local service on ports 1420 and 18420.

```powershell
.\.venv\Scripts\python.exe scripts\check_env.py
.\.venv\Scripts\python.exe scripts\dev.py
```

回归测试、前端构建和原生打包分别运行。打包另需 vcpkg 与 Rust。<br>
Run regression tests, the frontend build, and native packaging separately. Packaging also requires vcpkg and Rust.

```powershell
.\.venv\Scripts\python.exe -m pytest
npm --prefix apps/desktop run build
.\scripts\build_native.ps1 -BuildKernel -BuildDesktop
```

可选的接触计算节点，以下仅监听本机。<br>
Optional contact computation worker, bound to loopback here.

```powershell
.\.venv\Scripts\python.exe -m assembly_engine.l4b.remote_offload --host 127.0.0.1 --port 18430 --auth-token "<shared-secret>"
```

</details>

## 设计与开发资料 · Engineering references

- [技术路线 / Stack](docs/DECISIONS.md#adr-006) · [首台机械 / First machine](docs/DECISIONS.md#adr-017) · [自由连接 / Joint model](docs/DECISIONS.md#adr-020) · [AI 验证 / AI evaluation](docs/M2_2_AI.md)
- [架构与状态 / Architecture](docs/ARCHITECTURE.md) · [规划 / Roadmap](docs/GENESIS_ROADMAP.md) · [决策背景 / Rationale](docs/PROJECT_MEMORY.md) · [当前交接 / Handoff](docs/CURRENT_HANDOFF.md) · [开发约定 / Contributing](AGENTS.md)
- 联合设计推演 / Integration study · [多速率仿真中的控制时序与回归验证](https://github.com/bliss-fox/bliss-fox/blob/main/notes/control-timing.md) · [Control timing in multirate simulation](https://github.com/bliss-fox/bliss-fox/blob/main/notes/control-timing.en.md) · [ReplayDelta](https://github.com/bliss-fox/ReplayDelta) · [TraceDesk](https://github.com/bliss-fox/TraceDesk)
