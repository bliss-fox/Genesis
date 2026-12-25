# Genesis 架构基线与诚实能力矩阵

> Genesis 是一个纯 C++20 本地优先的物理创造与工程仿真平台，基于 **Open CASCADE Technology (OCCT 7.9.3)**、**Project Chrono (10.0.0)** 与 **Wicked Engine (0.72.156, DX12)** 构建。
> 全部现役决策见 [决策录](DECISIONS.md)（特别是 [ADR-023](DECISIONS.md#adr-023)），演进规划见 [开发路线图](ROADMAP.md)。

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
| `tests/` | 极速无窗核心回归套件（11 个测试文件 + 独立 Python 解析/RK4 参照 `world_reference.py`/`physics_reference.py` + 黄金 STEP 夹具 `fixtures/festo_eadp_assembly.step`） |
| `docs/` | 3 份活文档：`ARCHITECTURE.md`、`ROADMAP.md`、`DECISIONS.md` |

本地构建与依赖缓存（均不入 Git）：
- `build/world/`：`world.dll`、`world_release.exe` 及 8 个 C++ 契约可执行文件
- `build/world_viewer/`：`Genesis.exe`、随包 DLL、400 个 HLSL6 着色器、用户作品（`works/`）与会话记录（`sessions/`）
- `build/world-deps/`：本地 OCCT 7.9.3 SDK（含尚未接线的 `TKDESTEP`/`TKXCAF`/`TKDEGLTF`/`TKDESTL`/`TKRWMesh`）、Chrono 10.0.0、Eigen 3.4.0、nlohmann/json 3.12.0
- `build/viewer-deps/`：Wicked Engine 0.72.156 源码/静态库与许可文件

---

## 3. 现役能力与诚实边界矩阵

| 模块 | 当前已验证的真实能力 | 明确限制与待补齐项（见 [ROADMAP.md](ROADMAP.md)） |
| :--- | :--- | :--- |
| **输入与严格 JSON** | RFC 8259 字节级扫描（`strict_json.cpp`），拒绝非有限/下溢数字、重复键（含 Unicode 转义）、非法 UTF-8、控制字符、过深嵌套与 64 位整数回绕 | — |
| **几何与物性（OCCT）** | 局部坐标系直边闭合多边形拉伸、通孔切除（`cuts_mm` 内核已实现）、`BRepGProp` 精确质量/质心/惯量张量积分、`TKMesh` 按面网格派生；平移与缩放通过独立 `Fraction` 参照回归 | 当前 UI 仅开放平面 XY 均质直边外轮廓，尚未开放 `cuts_mm`、圆弧/圆角/倒角、6-DOF 3D 位姿及 STEP/glTF/STL 读写（Stage 1） |
| **多零件与 BOM** | 统一多零件 `DesignState::assembly`、永久单调 `part.id` / `conn.id` 发号防复用、机架指定、同版 BOM 按加工件/标准件分组与缺项“待确认”/示例单列单计 | 尚无嵌套子装配树与可视化属性检视器（Stage 3） |
| **自由连接与拓扑** | 平面固定连接与理想 `±Z` 旋转副；无量纲雅可比 Eigen `JacobiSVD` / `ColPivHouseholderQR` 秩与冲突定位、迭代 Tarjan 环路检测；零件改形破坏约束时显式标 `invalid` 并阻断试算 | 仅限理想平面固定/旋转副；移动副、圆柱/球副、弹簧阻尼、限位与齿轮/丝杠/带传耦合待接（Stage 2） |
| **多体正向动力学（Chrono）** | 固定步长隐式 HHT + `CheckedQRMulti` + 精确 `t=0` DAE 初始化；有限恒转矩（含定时断能分段计功）与线性粘性阻尼（`ChLoadCustom`/`ChLoadCustomMultiple` 带刚性解析阻尼雅可比）；独立半步校核与能量收支残差核算，七态结论严格分列 | 仅限平面 XY 刚体（每件由 `ChLinkMateGeneric` 锁出面 3 DOF），无单边接触碰撞、库仑干摩擦、柔性体或电机速度-转矩曲线（Stage 2） |
| **可编辑作品存档** | `genesis.work` v1（单件）至 v4（多件+连接+动力负载）原子写盘，四重 SHA-256 指纹与结构/语义篡改拦截；离线重开从零 OCCT 重建并刷新会话 ID | 跨进程不恢复旧撤销栈（重开后新编辑可正常撤销重做） |
| **桌面客户端（Wicked DX12）** | 原生 Win32/DX12 窗口、中文字形预热与 IME 隔离、空台画件（含矩形/15°吸附）、双击编辑、1 击/2 击快速建连、3D 点选旋转副绑动力负载、实时遥测与回放控制（`F5`/`F6`/`F7`/`F9`/`Space`） | 当前仍使用手写 HUD 与大量快捷键；`native/world/src/comparison.cpp` 及 `apps/world_viewer` 旧单件 `comparison`/`assist` 接线按 [ADR-023](DECISIONS.md#adr-023) 冻结至 Stage 3 现代 UI 重构时一次性拆除 |
| **传感、控制与 AI** | 未进入现役多零件主路径；原生 C++ WinHTTP/DPAPI 模型配置参考归档于 `archive/ai-01-3b21333` | 传感器采样、确定性软 PLC/时序控制与多零件 AI 辅助设计归属 Stage 4 |

---

## 4. 开源许可证合规矩阵（零 GPLv3）

| 依赖 | 用途 | 许可证 | 链接与分发方式 |
| :--- | :--- | :--- | :--- |
| Open CASCADE Technology 7.9.3 | 精确 B-Rep 几何、物性积分、网格与 CAD I/O | **LGPL-2.1** | 动态链接（`.dll`），随包附带许可声明，主程序合法闭源 |
| Project Chrono 10.0.0 | 正向多体动力学与碰撞接触求解 | **BSD-3-Clause** | 动态链接 `Chrono_core.dll`（及后续碰撞模块） |
| Eigen 3.4.0 | 线性代数、雅可比 SVD/QR 秩分析 | **MPL-2.0** | 纯头文件库 |
| nlohmann/json 3.12.0 | JSON DOM 承载 | **MIT** | 纯头文件库 |
| Wicked Engine 0.72.156 | Windows DX12 实时 3D 渲染与基础 UI | **MIT** | 静态库联编 + HLSL6 预编译着色器 |

`tests/test_architecture_gates.py` 自动化门禁持续校验所有现役构建清单不包含任何 GPL-3.0 依赖。
