# Genesis 架构基线与诚实能力矩阵

> Genesis 是一个纯 C++20 本地优先的物理创造与工程仿真平台，基于 **Open CASCADE Technology (OCCT 7.9.3)**、**Project Chrono (10.0.0)**、**Wicked Engine (0.72.156, DX12)** 与 **Dear ImGui (Docking) + ImPlot** 构建。
> 全部现役决策见 [决策录](DECISIONS.md)（包括 [ADR-028 工程可信度与验收](DECISIONS.md#adr-028)），四阶段演进均已落地的完整路线图见 [开发路线图](ROADMAP.md)。

---

## 1. 系统分层与数据流

```mermaid
flowchart LR
    D["版本化设计<br/>Design Revision"] --> G["确定性几何与物性<br/>OCCT 7.9.3 (DLL)"]
    G --> T["拓扑秩与环路诊断<br/>Eigen SVD / QR / Tarjan"]
    T --> P["正向多体动力学<br/>Project Chrono 10.0"]
    P --> S["不可变快照与遥测<br/>Committed Snapshots"]
    S --> V["只读 3D 视口与交互<br/>Wicked Engine DX12"]
    S --> E["独立物理与能量评价<br/>Trajectory & Energy Audit"]
    E -->|物理校核通过| H["工件质心轨迹"]
    H --> T1["正式交接目标"]
    H --> T2["同轨迹探索与读数导出"]
    Q["可迁移问题"] --> T2
    Q --> C["冻结的多机构对照计划"]
    C -->|逐行独立求解| D
    T2 --> R["只读复核与反例定位"]
    X["外部质心与速度读数"] --> R
```

**核心数据流原则**：
- **单一写入者**：正式设计由 `world::History` 经不可变 `PreparedView` 原子提交，编辑草稿与试算结果绝不直接污染正式历史。
- **渲染与物理严格解耦**：Chrono 在独立后台线程按整数微秒/纳秒固定步长推进；Wicked 仅通过无锁/原子发布槽读取已提交快照，帧率变化绝不影响物理步进。
- **目标不驱动运动**：评价目标与限值仅在运行完成后对照快照判定，物理求解入口不接收评价目标。

---

## 2. 仓库目录结构

| 路径 | 职责 |
| :--- | :--- |
| `native/world/` | C++20 核心世界库（`world.dll`）、无窗口 CLI（`world_release.exe`）与 C++ 契约自测程序（`world_*_contract.exe`） |
| `apps/world_viewer/` | Windows x64 原生 DX12 客户端（`Genesis.exe`），消费 `world.dll` 并管理交互、视口、存档与试算通道 |
| `scripts/` | 原生依赖拉取与构建脚本（`build_world.ps1`、`build_viewer.ps1`）与纯 JSON 工具链自检（`check_env.py`） |
| `tests/` | 极速无窗核心回归套件（含 CAD I/O、3D 解析特征、Stage 2 多体物理/接触摩擦/传动解析基准、Stage 3 原子物理历史/遥测契约与现代 UI 架构门禁、Stage 4 快照传感器/确定性软 PLC 多工位搬运基准/多零件隔离 AI 对照与 DPAPI 加密契约 + 独立 Python 解析/RK4 参照 `world_reference.py`/`physics_reference.py` + 黄金 STEP 夹具 `fixtures/festo_eadp_assembly.step`） |
| `docs/` | 3 份活文档：`ARCHITECTURE.md`、`ROADMAP.md`、`DECISIONS.md` |

本地构建与依赖缓存（均不入 Git）：
- `build/world/`：`world.dll`、`world_release.exe` 及 9 个 C++ 契约可执行文件
- `build/world_viewer/`：`Genesis.exe`、随包 DLL、400 个 Wicked HLSL6 着色器 + 2 个 ImGui HLSL6 着色器（`imgui_{vs,ps}.cso`）、MIT/LGPL/BSD 许可文件、用户作品（`works/`）与会话记录（`sessions/`）
- `build/world-deps/`：本地 OCCT 7.9.3 SDK（含已接线的 `TKDESTEP`/`TKXCAF`/`TKDEGLTF`/`TKDESTL`/`TKRWMesh`/`TKFillet` 及零 GPLv3 传递运行时 DLL）、Chrono 10.0.0（`CH_USE_BULLET_DOUBLE=ON`）、Eigen 3.4.0、nlohmann/json 3.12.0
- `build/viewer-deps/`：Wicked Engine 0.72.156、Dear ImGui v1.91.9-docking（MIT）与 ImPlot v0.16（MIT）源码/静态库与许可文件

---

## 3. 现役能力与诚实边界矩阵

| 模块 | 当前已验证的真实能力 | 明确限制与待补齐项（见 [ROADMAP.md](ROADMAP.md)） |
| :--- | :--- | :--- |
| **输入与严格 JSON** | RFC 8259 字节级扫描（`strict_json.cpp`），拒绝非有限/下溢数字、重复键（含 Unicode 转义）、非法 UTF-8、控制字符、过深嵌套与 64 位整数回绕 | — |
| **几何、特征与 CAD 互通（OCCT）** | 局部/自定义工作平面（`xy`/`xz`/`yz`/任意正交基）上的多边形、解析圆、腰形槽及混合直线+圆弧草图拉伸；多边形通切（`cuts_mm`）、通孔/盲孔（`hole`）、槽切（`slot_cut`）、盲腔（`pocket`）、边圆角（`fillet`）与边倒角（`chamfer`）；6-DOF 3D 位姿（$R_z R_y R_x$）；真实工业 STEP 装配导入（保留零件名、实例变换与无损 B-Rep，子装配展开为零件列表）与 STEP AP242 / glTF 2.0（`.glb`/`.gltf`）/ STL（二进制与 ASCII）导出；`BRepGProp` 精确质量/质心/惯量积分与平滑曲面网格派生 | 客户端提供一键方块/圆柱/腰槽参数建形、2D 折线/矩形草图及右侧 3D 特征管线编辑；交互式曲线/圆弧草图约束求解留待后续按需深化 |
| **多零件与 BOM** | 统一多零件 `DesignState::assembly`、永久单调 `part.id` / `conn.id` 发号防复用、批量原子导入（`History::add_parts`）、机架指定、左侧装配大纲树与同版 BOM 表格（严格按加工件/标准件分组、分列种数/件数、缺项“待确认”、示例单列单计） | 当前为扁平装配，STEP 导出使用统一根节点。材料待确认的 STEP 导入件用标记清楚的临时钢密度估算质量与惯量 |
| **自由连接与拓扑** | 五类运动副：平面与 3D `fixed`、`revolute`、`prismatic`、`cylindrical`、`spherical`（含任意 3D 轴向与 `limits_mm`/`limits_deg` 行程硬限位）；2D 平面与 3D 6-DOF 空间无量纲雅可比 Eigen `JacobiSVD`/`ColPivHouseholderQR` 秩与冲突定位、迭代 Tarjan 环路检测；改形破坏约束时显式标 `invalid` 并阻断试算；客户端右侧检视器支持全部五类连接与限位可视化创建及 `History` 原子提交 | — |
| **多体正向动力学（Chrono）** | 双轨求解器：纯平面装配沿用 `SparseQR + HHT` + 精确 `t=0` 初始化；Stage 2 三维引擎（`dynamics_3d.cpp`）解除平面锁，支持双精度 Bullet（`CH_USE_BULLET_DOUBLE=ON`）碰撞与库仑静/动干摩擦、NSC（`chrono_sparse_qr`/`chrono_bb`/`chrono_psor`）与 SMC（`chrono_smc`）双接触模型、OCCT 派生碰撞体（精确 Box/Cylinder/ConvexHull/TriangleMesh）及共副窄相过滤、线性（`ChLinkTSDA`）与无跳变扭转弹簧阻尼、齿轮/同步带/丝杠传动耦合（`ChShaft` + `ChShaftsGear`）、线性推力/阻尼、直流与分段速度-转矩包络电机曲线；支持通过 `History::set_assembly_physics` 原子配置全部物理参数并在无连接开启碰撞时直接试算；光滑 3D 执行半步收敛和能量审计。接触/限位路径检查穿透、限位和约束残差，使用显式公差。SMC 使用内部子步并检查无法解释的能量增长；显式 `mode="planar"` 仍严格拦截 3D 倾角与 Z 向重力 | 双系数摩擦使用相对切向速度区分低速静摩擦区与滑动区。SMC 低速保持可能有微量蠕动。当前为刚体模型 |
| **装配目标** | [ADR-039](DECISIONS.md#adr-039) · 物理、动力、目标分开判定。动力不足时保留物理读数，目标一律未检，避免把重力导致的倒转计入成功 | 角度跨度只描述所选时间段的极差，无法单独保证输入持续正转或发生往复 |
| **[连杆草图](LINKAGE.md)** | [ADR-040](DECISIONS.md#adr-040) · 桌面自由画杆、拖点、撤销重做、保存半成品、后台试算、换笔、逐次计时、两种阻尼与时长的移点对照。可带入独立平面装配与同版 BOM，也能从命令行复算 | 矩形杆、理想转轴。共面 v1 无孔，v2 可分层开孔。没有接触求解。时长与速度的结论限于样本。对照不推荐整机，不写回作品 |
| **直线试验** | [ADR-041](DECISIONS.md#adr-041) · 前段寻找虚拟笔位，固定世界通道，用后续样本逐次检查。可在两个步长下对单点位移做独立对照，回到首个越界帧 | 离散笔位网格，夹住入口和出口的采样帧。反向、截断、采样不足单列。没有连续精度、安装或加工公差保证 |
| **重开连杆记录** | [ADR-042](DECISIONS.md#adr-042) · 从完整记录重算原实验、逐帧读数、观察和移点复核。成功后可换问题。取消或差异保留原稿 | 只接受本机严格复现的完整记录。无跨求解器容差比对或来源认证。不能把复现状态当成原任务通过 |
| **只换笔位** | [ADR-043](DECISIONS.md#adr-043) · 固定世界通道，原稿前段按两种规则试移虚拟笔。后段逐次对照多个位置和两种步长，核对包围帧与行程内读数。可独立回放并将笔位带回原稿 | 离散候选。分歧、截断、反向和未检不计作带内。移笔不改变草图、运动或原任务判断 |
| **外部观察者** | [ADR-044](DECISIONS.md#adr-044) · [同一份问题](LINKAGE_AGENT.md)可本地执行或通过 MCP stdio 调用。查看输入、复量、移点对照、试移虚拟笔、查实体干涉。选中旧记录会先复算 | 无内置模型、无远程服务或自动登记。仅人工命令可另存完整记录。摘要不替代逐帧证据，工具不能写入作品 |
| **离线实验手记** | [ADR-045](DECISIONS.md#adr-045) · [逐帧查看、拖动笔尖、导出 CSV 与新问题](LINKAGE_AGENT.md#notebook)。原生示例可延长时间。[ADR-047](DECISIONS.md#adr-047) · 双机同刻或分别定位峰值，交换笔位复核，同版清单与原始文件可离线取用 | 浏览器不解动力学。手动打开的记录只读并标明尚未复算。没有帧间、公差或实物结论 |
| **跨草图接力** | [ADR-046](DECISIONS.md#adr-046) · [同一条通道](LINKAGE.md#route) 固定世界位置、动力参数和时间条件。另一张图可指定笔位或只用前段选笔，再逐次核对后段和支点位移 | 有限网格和三级局部细化。每张图单独求解，笔位不通用。不同几何、质量或速度下不可推断单一因素的因果效应或连续精度 |
| **行程节拍** | [ADR-048](DECISIONS.md#adr-048) · [在锁定通道内看前几次经过](LINKAGE.md#window)。按原位与明确选择的附加位移、两档步长逐段报告最短用时和截止时刻。桌面、原生复验和本地观察工具共用同一读数。桌面可[定位分歧并逐档复算](DECISIONS.md#adr-057) | 只用原笔位和分界后的采样包围帧。反向、未完成、门槛不清、步长分歧和缺位移不可判为满足。未包含相机延迟、实体安装与帧间状态 |
| **桌面补测** | [ADR-050](DECISIONS.md#adr-050) · [打开独立问题、保留未测位置并另做双步长试验](LINKAGE.md#supplement)。可恢复原对照或另存新读数 | 需含原笔位和双步长移点试验的可复算记录。沿用该记录的通道与移动点，每题最多八个附加位移。只在当前会话保留一份原对照 |
| **节拍对照手记** | [ADR-049](DECISIONS.md#adr-049) · [先选图再看读数](LINKAGE_AGENT.md#choice)，同通道、同工况、同步长的 2–6 份记录逐份复验。个人判断与可复算问题独立另存 | 本地页面含选定的完整数据。改条件只是重读原始区间，不能补出缺失运动。独立 RK4 核对只覆盖所附六图的理想平面分支 |
| **改图与复查** | [ADR-051](DECISIONS.md#adr-051) · [只改坐标，沿用或重选笔](LINKAGE_AGENT.md#layouts)。观察工具每次在已复验的副本上检验一个提议。本地命令可对有限组点位初筛，再给入选图逐位置、双步长求解与复验 | 只改已有铰点。单次初筛不能判为满足。只在给定样本内比较，保留未检、分歧和原目标。没有全局最优、连续公差或制造结论 |
| **位移回放** | [ADR-052](DECISIONS.md#adr-052) · [同一稿的多个方向](LINKAGE_AGENT.md#offsets)，按位置和步长复验相同笔位。分别定位包围帧峰值、行程内峰值与首次越界，保留副本的同版清单 | 只截取完整行程的实际帧。圆圈只表示所选距离，点与点之间未测。重提问题须经原生求解 |
| **初始实体干涉** | [ADR-053](DECISIONS.md#adr-053) · [桌面清单与命令行](LINKAGE.md#interference)逐对检查原位实体。OCCT 闭合交集体积、形状间距、接触或待定、未检分列，附同版 BOM | 使用导出时的世界坐标实体。没有动态扫掠、加工留量、接触反力或可制造性结论。理想转轴不豁免实体交集 |
| **分层通孔与几何包络** | [ADR-054](DECISIONS.md#adr-054) · [草图 v2](LINKAGE.md#bores)切出真实通孔，重算几何与物理量。桌面可撤销分层，命令行、桌面与只读观察工具可逐对复查。理想平面约束下由 Z 区间或定轴外包圆给出保守下界 | 仅成对同径完整通孔和指定的平面旋转副。未决包络不能推断碰撞。未加销轴、孔壁反力、弹性、制造误差或承载校核 |
| **实体回放与圆周复查** | [ADR-055](DECISIONS.md#adr-055) · [离线实体](LINKAGE.md#bores)按质心和四元数回放世界坐标网格，逐件回读 STEP。[孔径与圆周对照](LINKAGE_AGENT.md#circle)固定前段所选笔位，按方向定位成对记录 | GLB 为显示网格。每个方向使用独立原生解，不从邻点推断，额外读数不改变原目标 |
| **桌面板件视图** | [ADR-056](DECISIONS.md#adr-056) · [在草图中检查初始板件、单件或一对板件，回放已求得的姿态](LINKAGE.md#bores)。清单保留全部实例，试读采用原生质心和四元数 | 投影只读，初始干涉限原位。隐藏不改变动力学或工程结论，屏幕像素不可用于量测。无销轴或接触动画 |
| **分段与滑动窗口摆幅** | [ADR-058](DECISIONS.md#adr-058)、[ADR-059](DECISIONS.md#adr-059) · [连续记录逐段核对](LINKAGE.md#swing)，报告每段极值、首达帧和逐帧平移的最小窗口。可独立选一个完整区间、带走问题并在复算后重开。支持桌面定位、MCP 与[双步长离线对照](LINKAGE_AGENT.md#swing) | 仅比较离散样本与最低摆幅。固定分段有残段时全组未检，滑窗只看完整区间。无稳态、完整往返、帧间或实物结论 |
| **桌面直接打开观察问题** | [ADR-060](DECISIONS.md#adr-060) · [接手另一个人的问题](LINKAGE.md#question)，从内嵌草图独立求解，按指定采样时刻定位。桌面、离线手记可导出所选摆幅的本地观察请求 | 只接受自带草图的 `genesis_observe`，至多 8 个有效时刻。不读取请求指定的外部来源，不运行其他工具。新算出的答案不能证明先前读数一致 |
| **工件交接** | [ADR-031](DECISIONS.md#adr-031) · [ADR-033](DECISIONS.md#adr-033) · 按固定时刻或首次达到 X 阈值，检查世界质心 XY、可选 Z、持续时间、速度、到达期限、出口与后续接收窗口。支持逐档延迟、首个异常、同轨迹试读、逐帧导出、独立修改目标与延长试算 | 只对离散样本负责。交接规则不检查姿态、前缘、实体包络或实际传感器响应。窗口本身不施力 |
| **两站同算与联合判定** | [ADR-035](DECISIONS.md#adr-035) · 同一装配中工件与被动接收滑块双向作用。对照计划按 `require_all` 检查同一行的不同时间段，分别保留失败项和未检项 | 仅示例验证单件单周期。无自动复位、连续来料或整线排队结论。联合判定只在对照报告中成立 |
| **被动光束试读** | [ADR-036](DECISIONS.md#adr-036) · OCCT 对已提交位姿逐帧求交，按世界 Z 方向对射，记录各离散扫描相位第一次遮挡的零件及其时刻，再核对交接要求 | 仅限不透明实体、无限细直线、固定 XY。支持最多 32 个安装点和总共 1024 个离散相位。无传感器标定和控制反馈 |
| **多方案对照** | [ADR-032](DECISIONS.md#adr-032) · 冻结输入，逐行求解，按物理工况与数值步长分组。求离散采样条件下的共同触发区间，定位最小余量与分歧行。桌面支持暂停回看、点击曲线、单行复算、取消整组与导出 | 单计划至多 32 个方案、4096 次试算、16384 项读数。参数变化限于已有直线驱动、阻尼、弹簧、工件密度和指定接触材料。不能推断现场成功率 |
| **外部复核** | [ADR-034](DECISIONS.md#adr-034) · [ADR-038](DECISIONS.md#adr-038) · 采集表绑定原试读，独立脚本将整段六通道 CSV 转为外部读数。内核区分原采样判定和重合时刻判定。桌面端叠加两条读数并定位峰值偏差 | 只支持同起止、等间隔且步长互为整倍数的读数。来源未经认证，无自动标定、插值、速度推导或实体测量。外部结论不进入物理验收 |
| **单次测量选点** | [ADR-037](DECISIONS.md#adr-037) · 对同题的两份相反预测，在时钟及读数误差下寻找最能分辨的采样时刻。桌面和 CLI 共用算法。独立脚本核对冻结报告与单行读数 | 仅 X 或 Vx，误差为假设的确定上界。结论限于选中预测对及其离散样本。单点无法确认模型、通过整段交接或证明设备可靠 |
| **可编辑作品存档** | `genesis.work` v1–v10。v5 支持无损 B-Rep 和三维特征，v6 支持接触、关节和传动，v7 支持传感器与软 PLC，v8 保存既有目标，v9 增加工件交接要求，v10 只用于显式引用成对通孔转轴的作品。原子写盘，校验设计、仿真参数、发号表和 v8–v10 验收条件的 SHA-256 指纹。离线重开从零 OCCT 重建并刷新会话 ID | 跨进程不恢复旧撤销栈或旧试算结论 |
| **桌面客户端（Wicked DX12 + Dear ImGui + ImPlot）** | 现代 CAD/CAE 停靠工作区（`ImGuiWickedBackend` 原生基于 Wicked `GraphicsDevice` DX12 + HLSL6 渲染，零魔改 Wicked）；完整原生 Win32 中文 IME 与高 DPI 中文字体，优先使用系统候选，回退到随包的 Noto Sans CJK SC（[ADR-029](DECISIONS.md#adr-029)）；顶部菜单与工具栏（STEP/glTF/STL 互通、一键方块/圆柱/腰槽/+草图、Gizmo 切换、运行/暂停/停止/复位、3D/平面与碰撞一键切换）；左侧装配大纲树与同版 BOM 表格；右侧五合一属性检视器（零件属性与 OCCT 只读物性/特征树/碰撞材料、五类连接与限位、驱动/负载/弹簧/传动/求解器、自动化·PLC 传感器与状态机、AI 辅助与隔离对照）；3D 视口交互式平移/旋转 Gizmo（Shift 吸附）；底部 `ImPlot` 实时曲线、实时 PLC 状态/传感器 LED 与诚实诊断栏；旧手写 HUD 与旧单件 `comparison`/`assist` 代码已 100% 清除 | 尚无多视口/剖切视图与 3D 约束可视化拾取向导 |
| **传感、确定性软 PLC 与多零件 AI 辅助** | 四类物理快照传感器（`joint_position`、`limit_switch` 含滞回、`proximity`、`force_torque` 含 Bullet 实测接触法向力）；固定扫描周期 ZOH 确定性软 PLC（严禁强制位置/速度输出，实测跑通 3D 摩擦“检测→夹持→移栽→制动→释放→完成”工位及低摩擦阴性对照）；多零件工程诊断与隔离 `History` 沙盒 Chrono 对照，复用基线目标、公差、时长和重力，按照目标或已验证的物理指标推荐；原生 WinHTTP TLS + Windows Credential Manager / DPAPI 加密外部 LLM 接入（零明文密钥落盘、人工确认后经 `History` 原子提交） | 当前软 PLC 为顺序状态机/SFC 模型（尚无梯形图图形编辑器与 IEC 61131-3 ST 编译器）；外部 LLM 语义建议依赖用户自行配置端点与网络连通 |

---

装配大纲、同版 BOM 和装配视口共用零件选择。长名称按实际字体和可用宽度换行。运动副标注可直接选中并联动两侧栏。中央视口放不下全部标注时，完整名称仍可从侧栏查看。[ADR-030](DECISIONS.md#adr-030) · [实窗验收](ROADMAP.md#dx12-part-labels)

装配编辑由完整当前状态生成事务，控制依赖未解除时阻止删除，并列出受影响的传感器、运动副和 PLC 步序。自动验收使用工件实际质心判断到位。远端 CI 运行 Ubuntu 架构门禁、Windows 两项原生构建和无窗回归。DX12 实窗验证在有图形设备的 Windows 环境运行。

## 4. 开源许可证合规矩阵（零 GPLv3）

| 依赖 | 用途 | 许可证 | 链接与分发方式 |
| :--- | :--- | :--- | :--- |
| Open CASCADE Technology 7.9.3 | 精确 B-Rep 几何、物性积分、圆角/倒角、网格与 STEP/glTF/STL 互通 | **LGPL-2.1** | 动态链接（`.dll`），随包附带许可声明，主程序合法闭源 |
| OCCT `TKService` 传递运行时库（FreeImage / FreeType / LibRaw 等） | `TKService.dll` 运行时图像/字体动态依赖 | **FIPL-1.0 / FTL / LGPL-2.1（动态）/ BSD / MIT / Apache-2.0 / Zlib** | 全部动态链接（`.dll`），SHA-256 固化于 `scripts/build_world.ps1`，零 GPLv3 |
| Project Chrono 10.0.0 | 正向多体动力学与碰撞接触求解 | **BSD-3-Clause** | 动态链接 `Chrono_core.dll`（及后续碰撞模块） |
| Eigen 3.4.0 | 线性代数、雅可比 SVD/QR 秩分析 | **MPL-2.0** | 纯头文件库 |
| nlohmann/json 3.12.0 | JSON DOM 承载 | **MIT** | 纯头文件库 |
| Wicked Engine 0.72.156 | Windows DX12 实时 3D 渲染底座 | **MIT** | 静态库联编 + HLSL6 预编译着色器（零源码修改） |
| Dear ImGui v1.91.9-docking | 现代 CAD/CAE Docking 停靠工作区与 3D 视口 Gizmo 绘制 | **MIT** | 静态库联编（`genesis_imgui`）+ 随包附带 `licenses/ImGui.txt` |
| ImPlot v0.16 | 实时转速、转矩/推力、能量收支与接触穿透曲线绘制 | **MIT** | 静态库联编（`genesis_imgui`）+ 随包附带 `licenses/ImPlot.txt` |
| Noto Sans CJK SC Regular 2.004 | 系统中文字体缺失或无法使用时的桌面字体 | **SIL OFL 1.1** | 按上游提交及 SHA-256 校验，随桌面端分发原版 OTF 和 `licenses/NotoSansCJK-OFL.txt` |

`tests/test_architecture_gates.py` 自动化门禁持续校验所有现役构建清单不包含任何 GPL-3.0 依赖。
