# Assembly Engine Client · 物理创造平台与装配工作台

**2026-12-14 技术路线已采纳，见 [ADR-006](docs/DECISIONS.md#adr-006)。** 新平台要让创作者从一个零件开始，自由组合机构、接入控制并扩展到工厂。首版采用自研 C++20 世界内核、OCCT、Project Chrono 和 Wicked Engine。MuJoCo 用于独立对照。

开始开发前先看 [Genesis 总体蓝图](docs/WORLD_ENGINE.md)、[开发规划](docs/GENESIS_ROADMAP.md)、[架构与真实状态矩阵](docs/ARCHITECTURE.md)和[开发契约](AGENTS.md)。[ADR-017](docs/DECISIONS.md#adr-017) 把本人从空台造出第一台带载运转的机械列为近期最高目标。手工比较第一阶段交接后进入基础造形与存档，M3 通过后恢复[完整 AI 验证](docs/M2_2_AI.md)。开工依据见[阶段放行表](docs/ARCHITECTURE.md#genesis-release)。

## 新平台首个实验 · 造异形件、移支点、松手

在 Windows x64 的 PowerShell 中运行。首次构建需要联网获取原生依赖及本机 VS 2022 C++ 工具链。[输入说明、逐步记录和解析对照](native/world/README.md)包含关重力、换轮廓和运行验收的方法。以下为无窗口入口，Wicked 交互另见 [Genesis 原生窗口](apps/world_viewer/README.md)。

```powershell
.\scripts\build_world.ps1
.\build\world\world_release.exe native\world\examples\plate.json > build\plate-run.json
(Get-Content -Raw build\plate-run.json | ConvertFrom-Json).records |
    Format-Table revision, initial_alpha_rad_s2, reference_alpha_rad_s2, absolute_error_rad_s2
```

**下文描述现有装配工作台。** 启动脚本仍运行 Tauri、Three.js 与 Python 计算服务。保留 L0–L4 工程能力、接口和测试作为迁移基线。已有装配流程与面板布局不约束新平台的创作入口。

---

## 仓库目录结构

```text
e:\assembly-engine-client\
├── native/world/                 # C++20 世界库和无窗口实验入口，独立于工作台
├── apps/desktop/                 # 前台桌面进程：Tauri v2 原生壳 (src-tauri/) + React 19/TS + Three.js 视口
│   ├── src-tauri/                # Rust 原生壳：Seqlock 共享内存读 (shm.rs) + JobObject/退避自愈 & 随机 Token (sidecar.rs)
│   └── src/                      # WebGL2 工业 PBR 视口、32-bit GLSL3 flat ID-Buffer 拾取、L0-L4 模块化面板、时间轴与 τ-ω / F(z) 图表
├── native/asm_kernel/            # 后台 C++20 原生扩展源码 (CMake + nanobind -> asm_kernel.pyd)：
│                                 # 默认提供 Seqlock ShmWriter；通过 vcpkg 开关可选启用 OCCT 7.9 / Eigen / Ondsel / Coal / Chrono
├── packages/engine/src/assembly_engine/
│   ├── domain/                   # L0/L1 纯机械模型：Decimal 强类型 Port + K_6x6 刚度、ISO/GB 紧固件表、5 类在位修饰栈、L2/L3 契约
│   ├── kernel/                   # OCCT 7.9 (OCP) 精确 B-Rep 内核：STEP AP214/AP242 I/O、确定性特征提取、无 TNP Modified/Generated 继承
│   ├── l0/                       # STM 原子事务状态机（文档+几何缓存联合回滚/Undo/Redo/崩溃恢复）与 AssemblyWorkspace 编排
│   ├── l1/                       # 遵守红线的机械拓扑规则 Port 分类器（支持注入外部 ML hook）与 SE(3) 磁吸对齐求解器
│   ├── l2/                       # 刚体簇预降阶 + 列主元 QR/SVD 虚约束消解与冲突定位 + SE(3) 联动/拖拽/扫掠求解器
│   ├── l3/                       # 两级核验：原生 C++ FCL BVH 宽相/多帧代表扫掠/走廊 + OCCT 精确 mm³ 干涉与螺纹/压配白名单
│   ├── l4a/                      # OCCT 精确质量惯量 + 粘弹性 ChLinkBushing 静不定支承反力（含驱动力偏置力矩与 C_6x6 阻尼）+ 电机 τ-ω 校核
│   ├── l4b/                      # 严格惰性 Port ROI 3D 体素 SDF + NVIDIA Warp GPU / CPU 水弹性插装仿真 + 鉴权局域网算力卸载
│   ├── export/                   # 双向标准交付：Pixar OpenUSD (.usda，原型实例化) 导出 + 结构化 L0-L4 工程验真账单 (JSON)
│   └── ipc/                      # 双通道安全本地 IPC：Origin 白名单 + X-Asmk-Token RPC 控制通道 + Seqlock ASMK v1 共享内存流
├── scripts/                      # dev.py (一键启动)、check_env.py (环境体检)、build_native.ps1 (C++/Tauri 发布构建)
├── docs/ARCHITECTURE.md          # 工程架构与技术选型设计基线（唯一架构真值文档）
└── tests/                        # L0-L4 全链路自动化回归、物理验真与跨语言二进制协议基准测试
```

---

## 当前运行时后端说明（实际实现口径）

- **3D 视口**：当前使用 Three.js **WebGL2 PBR** 渲染管线 + **WebGL2 GLSL3 `flat` 32-bit RGBA ID-Buffer**（支持最多 4,095 实例 × 262,143 拓扑面/边，零平滑插值漂移）。
- **计算运行时**由 Python 3.12 编排。几何与干涉使用 OCP / OCCT 和 python-fcl，L2 可使用 Eigen 加速，L4-A 用 MuJoCo 单驱动逆动力学和 NumPy 支承平衡，L4-B 提供 Warp / Newton 局部接触计算。`ASM_KERNEL_WITH_CHRONO` 默认关闭。编译特性和求解器实际调用分别核对。
- **L1 语义分类**：内置确定性机械拓扑规则基线（`rule_heuristic`），预留 `PortClassifier(semantic_hook=...)` 扩展点接入外部 ML 语义模型，严格遵守零尺寸猜测红线。
- **本地与局域网安全**：本地 RPC 实施严格 `Origin` 白名单（无 `*` 通配）、每会话随机 `X-Asmk-Token` 鉴权、导出路径后缀与目录校验以及 `--allow-debug-crash` 调试开关；LAN 算力节点默认绑定 `127.0.0.1` 并支持 `--auth-token` 鉴权与并发 GPU 信号量限流。

---

## 现有装配工作台里程碑（M1 → M4）

- [x] **M1 — 双进程底座 + L0/L1 磁吸快装与在位编辑**：Tauri v2 原生壳 + Windows `mmap` Seqlock `ASMK v1` 协议 + 32-bit GLSL3 `flat` GPU `ID-Buffer` 面/边/Port 拾取；外部 STEP 导入与热重载、强类型 `Port` 磁吸快装（`F`/`R`）、5 类白名单在位编辑（含一键反推打孔配硬件实例化紧固件）、`STM` 文档+缓存联合原子回滚与 `OCCT Modified/Generated` 无 TNP 继承、标准 `STEP AP242` 导出。
- [x] **M2 — L2 虚约束容错机构求解 + L3 精确干涉与可装性**：列主元 QR/SVD 雅可比降阶（如双导轨四滑块 15 虚约束→1 DOF 零奇异矩阵，歪轨精准定位冲突零件对）、丝杠/同步带多圈相位耦合、3 标记居中副、硬限位与视口实时拖拽；原生 C++ FCL BVH 多帧代表扫掠包络与 OCCT 复核轴向插装走廊 + OCCT 精确 `mm³` 干涉体积 + 公称螺纹环形/过盈压配白名单。
- [x] **M3 — L4-A 整机机电多体动力学与电机扭矩实时校核**：OCCT 7.9 精确质量与任意轴 $3\times 3$ 惯量投影提取、粘弹性 `ChLinkBushing`（含 $\mathbf{C}_{6\times 6}$ 阻尼与驱动推力偏置倾覆力矩）静不定支承 3D 反力与悬臂末端弹性下垂 $(\Delta \mathbf{x}, \Delta \boldsymbol{\theta})$ 解算、底部仿真时间轴（零网格重传 `<5KB` 位姿流）、3D 视口动态反力矢量与实时联动电机 $\tau(t)-\omega(t)$ 工作点包络校核面板。
- [x] **M4 — L4-B 局部紧配合插装 + 局域网算力卸载 + 标准交付**：严格惰性 `Port ROI` 3D 体素 SDF 提取并直连 Warp 核函数采样、L4-A 悬臂弹性偏差边界注入、NVIDIA Warp GPU（`cuda:0` 延迟 JIT，无独显自动回退 CPU）水弹性接触插装与卡阻诊断、批量公差蒙特卡洛良率压测、带鉴权的局域网算力节点透明卸载，以及 Pixar `OpenUSD (.usda)` 原型实例化导出与全链路 L0–L4 结构化 JSON 验真账单交付。

---

## 快速开始

### 1. 环境体检
```powershell
.venv\Scripts\python.exe scripts\check_env.py
```

### 2. 启动本地工作台（含看门狗自愈微内核 + 3D 前端）
```powershell
.venv\Scripts\python.exe scripts\dev.py
```
启动后访问 `http://127.0.0.1:1420`（本地微内核监听 `http://127.0.0.1:18420`）。

### 3. （可选）启动局域网 GPU 重算力卸载节点（如本地工作站 / DGX）
```powershell
.venv\Scripts\python.exe -m assembly_engine.l4b.remote_offload --host 0.0.0.0 --port 18430 --auth-token "<shared-secret>"
```

### 4. 运行全量自动化测试与前端构建
```powershell
.\scripts\build_world.ps1
.venv\Scripts\python.exe -m pytest
cd apps\desktop && npm run build
```

### 5. 原生 C++20 内核与 Tauri v2 Windows 安装包构建（需安装 MSVC 2022 + CMake/vcpkg + Rust）
```powershell
.\scripts\build_native.ps1 -BuildKernel -BuildDesktop
```

完整架构规范见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。
