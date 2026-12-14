# 架构决策录（Architecture Decision Records, ADR）

> 本文件记录 `assembly-engine-client` 相对初版理想蓝图所做的全部务实架构取舍、原因、当前边界及重审触发条件。
> 规则：**禁止静默降级**——任何与初版设计不一致的实现，都必须在此登记并同步更新 `docs/ARCHITECTURE.md` 状态矩阵。

**当前决策入口**　[ADR-006](#adr-006) 规定新平台技术路线。ADR-001 至 ADR-005 继续解释现有工作台的实现与兼容义务。两条路径的交付状态分别见[架构基线](ARCHITECTURE.md)。

---

## ADR-001：C++20 `asm_kernel.pyd` 职责收敛与预编译 C++/CUDA 扩展分工

- **状态**：已采纳并已落地（2026-12-12，Slice 1 + Slice 4）
- **背景**：初版蓝图要求将 `OCCT 7.9`、`Eigen`、`OndselSolver`、`Coal (HPP-FCL)` 与 `Project Chrono (Chrono::Cascade)` 全部联编进单一自研 C++20 模块 `asm_kernel.pyd`。实际落地中，Windows MSVC 下跨五个重型 C++ 库的 ABI、Boost/Eigen 版本与 DLL 分发复杂度极高，导致实现滑向“编译了一个空壳 `.pyd`、运行态 0 业务调用”的虚假完成状态。
- **决策**：
  1. **保留并真正启用自研 C++20 `asm_kernel.pyd` 于小而美、收益明确且低依赖的热路径**：
     - `[已落地]` `ShmWriter`（零第三方依赖，生产 `SharedMemoryChannel` 直接委托 C++ 零拷贝 Seqlock 写入）；
     - `[已落地]` `Eigen3 3.4.0`（MPL-2.0 纯头文件库，零外部 DLL，`CMakeLists.txt` FetchContent 自动拉取，`has_eigen_support() == True`，`l2/jacobian_reducer.py` 生产路径已真实走 `asm_kernel_eigen_cpp`）；
     - `[按需延后]` 老库提纯的 `ondsel_extensions.hpp` + `OndselSolver`（仅在真实 50+ 件闭环机构压测证明 Python L2 非线性迭代成为瓶颈时编入）。
  2. **重型几何/碰撞/动力学底层优先通过预编译原生 C++/CUDA 绑定落地**：
     - `OCP`（原生 C++ OCCT 7.9）、`python-fcl`（原生 C++ BVH + 向量化世界 AABB 预筛，510 件实测 166 ms）、`mujoco 4.1`（原生 C++ 多体动力学，见 ADR-003）、`warp-lang` + `newton 1.9`（原生 NVIDIA GPU/CPU SDF 接触物理，见 ADR-002）。
  3. **诚实度要求**：未编入某个 C++ 特性时，`native_capabilities()` 与 `backend_name` 必须如实反映当前实际执行后端，禁止“改名字不干活”。
- **重审触发条件**：当真实多零件工业 STEP（50–200 件）端到端压测显示跨 Python-C++ 边界序列化/遍历延迟超过单帧交互预算（>50 ms），再针对具体热点算子逐个下沉至 `asm_kernel.pyd`。

---

## ADR-002：Windows 端 L4-B 紧配合接触统一走 `Warp + NVIDIA Newton 1.9`，`MIT Drake` 延后至 Linux/LAN 卸载节点

- **状态**：已采纳并已落地（2026-12-12，Slice 1 + Slice 4）
- **背景**：初版蓝图将 `MIT Drake` 列为 Windows 桌面客户端无独显时的本地 CPU 回退方案。但 `Drake` 官方主要面向 Linux/macOS 分发，Windows 原生轮子支持弱、打包脆弱；而 **`NVIDIA Newton 1.9.0`（Apache-2.0，仅依赖 `warp-lang>=1.19.0`）** 已在 PyPI 正式发布并原生支持 Windows RTX GPU（实测本机 RTX 5060 Ti `cuda:0` 正常编译并生成稀疏窄带 SDF）与多核 `cpu` 双后端，且免安装 CUDA Toolkit。
- **决策**：
  1. Windows 本地客户端 L4-B 统一采用 **`NVIDIA Newton 1.9` + `Warp`** 双路径：
     - **任意 3D OCCT B-Rep 紧配合接触**：`l4b/newton_contact.py` 使用真实 `newton.Mesh.build_sdf` + `newton.CollisionPipeline` + `newton.solvers.SolverXPBD`，支持非圆柱异形零件（卡扣、键槽、支架、轴套等）GPU/CPU 实时接触仿真；
     - **高并发轴孔公差蒙特卡洛良率**：`l4b/contact_insertion.py` + 升级后的 `l4b/roi_sdf.py`（默认 `64×64×80` 细网格 + Warp BVH 精确三角面点面距离替代质心 `cKDTree`），完整支持 Port 世界坐标系偏差投影与 LAN 远程卸载 ROI 透传；
  2. `MIT Drake` 移出 Windows 本地打包范围，仅作为可选的 **Linux / DGX 局域网重算力卸载后端**（`[明确延后]`）。
- **重审触发条件**：若特定行业需要 Drake 独有的连续水弹性表面压力分布报告，可在局域网 Linux/DGX 节点单独挂载 Drake Worker。

---

## ADR-003：L4-A 整机多体动力学采用原生 C++ `MuJoCo 4.1`（Apache-2.0）+ `ChLinkBushing` 柔性合规求解器

- **状态**：已修订并已落地（2026-12-12，Slice 4 — 替代原 `pychrono` 计划）
- **背景**：Slice 0 原计划通过 `conda-forge` 引入 `pychrono`。但在 Slice 4 实测落地中确认：PyPI 上的 `pychrono` 为无关的定时任务包（Project Chrono 仅通过 conda 通道分发，与当前纯 `uv` / PyPI Windows 绿色裁剪打包管线冲突）；而 **Google DeepMind `MuJoCo 4.1.0`（Apache-2.0）** 在 Windows PyPI 提供官方预编译 C++ 原生轮子（仅 ~15 MB，零 conda 依赖），原生支持精确 3×3 空间惯量张量、平移与旋转关节耦合、硬行程限位与非光滑动力学反解（`mj_inverse`）。
- **决策**：
  1. L4-A 生产引擎升级为 **`l4a/mujoco_multibody.py`（真实 C++ `MuJoCo 4.1` 多体动力学）+ `l4a/bushing_solver.py`（6×6 `ChLinkBushing` 静不定柔性支承载荷分配）+ 精确 `Fraction` 电机 $\tau-\omega$ 包络校核**；
  2. 同步支持 **`prismatic`（直线模组/丝杠）** 与 **`revolute`（旋转分度盘/偏心悬臂转轴）** 两类驱动副，彻底根除静默误算，同时在绿色打包脚本中原生纳入 `mujoco` 与 `mujoco_core`。
- **重审触发条件**：若未来项目引入 `Pixi / conda-forge` 作为主构建环境且强依赖 `Chrono::Cascade` 原生履带/颗粒/FEA 耦合，可按需增加可选的 Chrono 后端适配器。

---

## ADR-004：桌面渲染、控制通道与 AI Port 识别的务实基线（明确延后非关键光环项）

- **状态**：已采纳（2026-12-12）
- **背景**：初版蓝图包含 WebGPU、Binary Control RPC、0.2s 冷恢复、以及独立 AI/ML Port 语义模型。这些项在当前阶段并非阻碍真实机械工程师使用的核心瓶颈，反而容易分散精力。
- **决策**：
  1. **3D 视口保持 WebGL2 优先**：WebGL2 + `InstancedMesh` + 32-bit `ID-Buffer` 足以稳定支撑数百至上千零件；`WebGPU` 标记为 `[明确延后]`。优先落地真正影响产品体验的 **3D 视口自由拖拽靠近实时磁吸** 与 **`InstancedMesh` 紧固件拾取**。
  2. **控制通道保持本地鉴权 HTTP/JSON + 数据通道 Windows SHM**：控制指令单次仅几十字节，瓶颈在大数据网格/位姿流（已走 SHM + Seqlock）；优先优化 `shm.rs` 持久映射句柄缓存与崩溃恢复事件通知（干掉 1200ms 轮询）。`Binary Control RPC` 标记为 `[明确延后]`。
  3. **Port 识别坚持“确定性 OCCT 增强 + 视口手动提 Port 兜底”优先**：先补齐单面多孔组、沉头/倒角/螺纹特征与更多 Port 类型的确定性提取，并提供视口点选面/边一键注册为 Port 的交互；深度学习语义分类模型标记为 `[明确延后]`，保留 `PortClassifier(semantic_hook=...)` 扩展口。
- **重审触发条件**：当真实工业总装（>1,000 实例）实测出现 WebGL2 渲染瓶颈，或确定性特征提取在真实非标件上召回率不足时再启动对应延后项。

---

## ADR-005：真值门禁与真实多零件外部 STEP 黄金测试集

- **状态**：已采纳（2026-12-12）
- **背景**：现有 40 个 `pytest` 全部基于 4–8 件代码合成演示体，掩盖了 XCAF 扁平压平、外部 STEP 螺钉白名单失效、单面限 1 孔组、以及空壳 3.49MB 安装包等问题。
- **决策**：
  1. 建立 `tests/test_architecture_gates.py` 作为不可绕过的架构适应度与真值门禁；
  2. 在 Slice 2 引入真实多零件外部 STEP 黄金夹具（保留 XCAF 装配树、零件名与颜色），所有后续 L1–L3 改动必须通过真实 STEP 回归；
  3. 打包脚本在声明绿色发布前，必须执行隔离 `PATH`（屏蔽系统 Python）的 sidecar `/health` 自检。

---

## ADR-006

**物理创造平台首版选型与现有装配工作台的演进边界**

**状态**　2026-12-14 已采纳。决策涵盖产品方向、技术归属和首次集成顺序。独立试验与生产集成的证据分开记账。

**问题**　创作者需要在空白世界里造出开发者没见过的装置。移动支点、改变负载、撤走夹块或切断动力后，装置应按实际连接和受力改变行为。工作台现有的装配、给定轨迹逆动力学及工程复核仍有价值，但无法单独证明该能力。

| 采纳项 | 理由与代价 |
| --- | --- |
| 自研 C++20 世界内核，保留无窗口入口 | 作品、稳定标识、关系、时钟、控制和记录独立于画面与求解器。团队承担各版设计的编译、失效、映射和恢复 |
| OCCT 动态链接，精确量使用 `Decimal` / `Fraction` 做单位和数值核对 | 复用既有 STEP、几何和质量特性经验。碰撞体与显示网格须分别验证 |
| Project Chrono 10.0 的 C++ CPU 路径负责首版机械正向动力学 | 可直接表达刚体之间的连接和有限驱动力，适合用户不断改变机构拓扑。需验证冗余约束、接触稳定性和 Windows 原生分发 |
| MuJoCo 4.1 保留为独立对照 | 收紧约束后的闭环试验同样达到目标。选择 Chrono 主要考虑任意连接的建模工作量。对照结果不自动替代失败的主求解 |
| Wicked Engine 负责渲染与交互，首试 Windows DX12 | 独立原型已展示真实 STEP 的静态画面。世界状态通过只读快照接入。动态编辑、拾取精度和大场景帧时仍待测 |
| 自研传感器、执行器与控制时序，按需接入成熟 PLC 运行时。Python 用于工具与离线试验 | 控制器、通信和硬件分别验证。设备型号、协议和实际扫描周期待定 |

接口依据见 [Chrono 连接](https://api.projectchrono.org/10.0.0/links.html)、[施加力与转矩](https://api.projectchrono.org/10.0.0/motors.html)、[NSC 与 SMC 接触模型](https://api.projectchrono.org/10.0.0/collisions.html)和 [MuJoCo 树外闭环约束](https://mujoco.readthedocs.io/en/4.1.0/computation/index.html#equality)。静态画面采用 [Wicked Engine 0.72.156](https://github.com/turanszkij/WickedEngine/tree/v0.72.156)。试验版本用于复现，生产依赖版本由构建与分发验证后锁定。

**与旧决策的关系**

- ADR-001 的小型 C++ 扩展、ADR-002 的 Newton / Warp 局部接触、ADR-003 的 MuJoCo 逆动力学、ADR-004 的 WebGL2 客户端继续服务现有工作台。新平台采用独立的原生运行入口，避开旧 Python 发行链对主物理后端的约束。工作台运行时不随本记录切换。
- 继续执行 ADR-005 与仓库真值门禁。未确认、未执行、求解失败和过期的结果不得当作通过。商业分发继续遵守 [AGENTS.md](../AGENTS.md) 的许可和动态链接边界，逐项核对启用模块与随包依赖。
- 保留旧代码、测试与夹具，以 `2fd1712` 为文档决策前的可回溯提交。旧界面和协议通过适配边界隔离。退役某个模块须另立切片，给出消费者清单、替代或停止支持的依据、回归结果与回滚方法。本次不删除、不迁移、不重写。

**首次集成记录（2026-12-14）**　[无窗口入口](../native/world/README.md) 使用动态 OCCT 7.9.3、Chrono 10.0.0 核心与 SparseQR。仅处理单刚体与地面之间的理想转轴，无碰撞、外部驱动或预载。极低密度的数值试件曾让求解器返回成功和错误的零加速度。现逐步检查线性系统残差，并在运行后核对重力矩与平行轴定理。求解失效时保留最后有效状态，禁止按目标判为通过。后续增加接触时需重新验证求解器，当前配置没有接触互补问题的验收证据。

**M1.1 数值边界（2026-12-14）**　[平移和粗步反例](../native/world/README.md#m11)显示，起步解析式和求解器可能共用有误的惯量，准确的起步也可能伴随明显轨迹漂移。世界设计和快照保留世界坐标，OCCT 从建形起与 Chrono 共用平移后的局部系。物理步长由实验指定，观察者只索引已提交的帧。保留请求步长上的原始运动和超差诊断，另建半步世界只供校核，禁止以半步结果覆盖主记录。验收分成起步目标与显式限值下的整段校核，两者只读最新版。半步复跑增加计算成本，独立单轴方程只适用于现有重力释放模型。新增力源、耗散、接触或多体关系时必须重新定义参照与误差界。

**复审条件**　若首版不能在目标工作站独立分发，或不能在相同精度下满足机构重建、接触稳定性或控制周期预算，则按[方案中的同题试验](WORLD_ENGINE.md)复审对应组件。记录输入、误差和耗时后以新 ADR 更新决策与状态矩阵。任何单张效果图、单一误差指标或库的功能清单均不足以变更主后端。
