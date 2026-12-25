# Genesis

**以物理规律为基础的工程探索平台 · A physics sandbox for engineering and invention**<br>
C++20 · Open CASCADE Technology 7.9.3 · Project Chrono 10.0 · Wicked Engine 0.72.156 (DX12)

**如果一台机器没能完成你给它的任务，你愿意再看它运行一次吗？**<br>
*If a machine failed the task you set it, would you watch it run one more time?*

我想让人从空白工作台出发，亲手造出引擎开发者从未预设的机器——移动一个支点、改变零件尺寸、增加约束或调整负载，都由真实几何与多体物理给出诚实反馈。

I want people to start from an empty workbench and build mechanisms the engine’s authors never anticipated—where every edit to geometry, joints, drives, or loads is governed by real physics rather than scripted templates.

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

- **世界内核 (`native/world/`)**：C++20 共享库 `world.dll` + 无窗口 CLI `world_release.exe`。管理不可变版本设计、原子事务历史、永久零件/连接编号、同版 BOM、严格 JSON 校验与 `genesis.work` v1–v4 可编辑存档。
- **几何与物性 (OCCT 7.9.3, LGPL-2.1 动态链接)**：确定性 B-Rep 拉伸/切除、精确质量/质心/惯量张量积分与按面三角化网格。
- **正向动力学 (Project Chrono 10.0, BSD-3)**：无冗余平面约束分解 + 固定步长隐式 HHT + 解析刚性粘性阻尼加载器 + 独立半步校核与能量收支核算（$r_E = W_{\mathrm{in}} - \Delta(T + V) - W_{\mathrm{load}}$）。
- **原生视口 (`apps/world_viewer/`)**：Windows x64 DX12 原生客户端 `Genesis.exe`，只读消费已提交物理快照，支持空台建形、自由连接、动力负载配置、实时遥测与离线保存重开。

当前能力边界与四阶段演进（**CAD I/O 与 3D 建形 → 接触摩擦与新关节 → 现代 UI → 传感/控制/AI**）详见 [架构基线](docs/ARCHITECTURE.md) 与 [开发路线图](docs/ROADMAP.md)。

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
& .\build\world_viewer\Genesis.exe --assist off
```

**无窗口求解示例**：

```powershell
.\build\world\world_release.exe native\world\examples\plate.json
```

**环境检查与无窗回归测试（~40s）**：

```powershell
.\.venv\Scripts\python.exe scripts\check_env.py
.\.venv\Scripts\python.exe -m pytest tests/test_architecture_gates.py -q
.\.venv\Scripts\python.exe -m pytest tests/ -q
```

---

## 参考资料 · References

- [架构基线与能力矩阵](docs/ARCHITECTURE.md) · [四阶段完成度路线图](docs/ROADMAP.md) · [架构决策录 (ADR)](docs/DECISIONS.md) · [工程契约](AGENTS.md)
- [无窗口求解器说明](native/world/README.md) · [原生客户端操作说明](apps/world_viewer/README.md)
