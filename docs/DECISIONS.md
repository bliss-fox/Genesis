# 架构决策录（Architecture Decision Records, ADR）

> 本文件记录 `assembly-engine-client` 相对初版理想蓝图所做的全部务实架构取舍、原因、当前边界及重审触发条件。
> 规则：**禁止静默降级**——任何与初版设计不一致的实现，都必须在此登记并同步更新 `docs/ARCHITECTURE.md` 状态矩阵。

---

## ADR-001：C++20 `asm_kernel.pyd` 职责收敛与预编译 C++/CUDA 扩展分工

- **状态**：已采纳（2026-12-12）
- **背景**：初版蓝图要求将 `OCCT 7.9`、`Eigen`、`OndselSolver`、`Coal (HPP-FCL)` 与 `Project Chrono (Chrono::Cascade)` 全部联编进单一自研 C++20 模块 `asm_kernel.pyd`。实际落地中，Windows MSVC 下跨五个重型 C++ 库的 ABI、Boost/Eigen 版本与 DLL 分发复杂度极高，导致实现滑向“编译了一个空壳 `.pyd`、运行态 0 业务调用”的虚假完成状态。
- **决策**：
  1. **保留并真正启用自研 C++20 `asm_kernel.pyd` 于小而美、收益明确且低依赖的热路径**：
     - 立即接入：`ShmWriter`（零第三方依赖，生产 `SharedMemoryChannel` 直接委托 C++ 零拷贝 Seqlock 写入）；
     - 下一批接入：`Eigen3`（纯头文件库，零外部 DLL，直接激活 `l2/jacobian_reducer.py` 已写好的 `reduce_jacobian_eigen` 路径）；
     - 按需接入：老库提纯的 `ondsel_extensions.hpp` + `OndselSolver`（仅在真实 50+ 件工业 STEP 闭环压测证明 Python L2 求解成为瓶颈时编入）。
  2. **重型几何/碰撞/动力学底层优先通过 `Pixi / conda-forge` 复用官方预编译原生 C++/CUDA 绑定**：
     - `OCP`（原生 C++ OCCT 7.9 绑定）、`python-fcl` / `coal`（原生 C++ BVH/碰撞）、`pychrono`（原生 C++ Project Chrono）、`warp-lang` / `newton`（原生 CUDA/C++）。
  3. **诚实度要求**：未编入某个 C++ 特性时，`native_capabilities()` 与 `backend_name` 必须如实反映当前实际执行后端，禁止“改名字不干活”。
- **重审触发条件**：当真实多零件工业 STEP（50–200 件）端到端压测显示跨 Python-C++ 边界序列化/遍历延迟超过单帧交互预算（>50 ms），再针对具体热点算子逐个下沉至 `asm_kernel.pyd`。

---

## ADR-002：Windows 端 L4-B 紧配合接触统一走 `Warp / NVIDIA Newton`，`MIT Drake` 延后至 Linux/LAN 卸载节点

- **状态**：已采纳（2026-12-12）
- **背景**：初版蓝图将 `MIT Drake` 列为 Windows 桌面客户端无独显时的本地 CPU 回退方案。但 `Drake` 官方主要面向 Linux/macOS 分发，Windows 原生轮子支持弱、打包脆弱；而 `Warp`（及基于 Warp 的 `NVIDIA Newton`）天然一套核函数支持 Windows 本地 `cuda:0`（实测本机 RTX 5060 Ti 正常 JIT 运行）与多核 `cpu` 双后端，且免安装 CUDA Toolkit。
- **决策**：
  1. Windows 本地客户端 L4-B 统一采用 **`Warp`（GPU / CPU 自动切换）**，并逐步向 **`NVIDIA Newton`** 通用水弹性/连续 SDF 接触框架演进；
  2. 近期优先消除当前 L4-B 实现的四重真值缺口：按目标 Port 世界坐标系正确投影 L4-A 偏差、蒙特卡洛与 LAN 远程卸载完整透传 ROI SDF、提升 ROI SDF 分辨率与精确三角面距离计算；
  3. `MIT Drake` 移出 Windows 本地打包范围，仅作为可选的 **Linux / DGX 局域网重算力卸载后端**（`[明确延后]`）。
- **重审触发条件**：当需要非圆柱通用异形曲面/卡扣/真实螺旋螺纹旋合接触验证时，在 Slice 4 正式接入 `NVIDIA Newton` 或 Linux 局域网 `Drake` Worker。

---

## ADR-003：L4-A 整机动力学两步走——先补齐真值边界，再以 `pychrono` 替换自研单刚体平衡器

- **状态**：已采纳（2026-12-12）
- **背景**：当前 `l4a/dynamics_engine.py` 仅对单个平移移动体做准静态粘弹性平衡，且存在旋转副被静默按平移丝杠误算的严重 Bug；同时从源码在 Windows 联编 C++ `Chrono::Cascade` 成本过高。
- **决策**：
  1. **Slice 1（止血）**：立即修补真值边界——校验驱动关节类型（禁止旋转副静默套用平移公式）、恢复 `motor_envelope.py` 的 `Fraction` 精确换算；
  2. **Slice 4（升级）**：通过 `conda-forge` 接入官方预编译 **`pychrono`**，直接从 OCCT 传入精确质量与 3×3 惯量张量，落地真正的多刚体惯性耦合、`ChLinkBushing` 柔性支承与 `ChSystemNSC` 非光滑干摩擦/硬限位碰撞，覆盖平移与旋转驱动。
- **重审触发条件**：若 `pychrono` 在 `conda-forge` Python 3.12 Windows 打包体积或 ABI 存在阻碍，再评估独立子进程 worker 或轻量 C++ 绑定。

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
