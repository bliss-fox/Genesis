# Genesis World Kernel (`native/world`)

纯 C++20 物理世界与几何内核（`world.dll`）及无窗口命令行入口（`world_release.exe`），基于动态链接的 **OCCT 7.9.3**、**Project Chrono 10.0.0**、**Eigen 3.4.0** 与 **nlohmann/json 3.12.0**。

## 构建与无窗验证

在仓库根目录执行（首次构建自动下载并缓存依赖到 `build/world-deps/`）：

```powershell
.\scripts\build_world.ps1
.\.venv\Scripts\python.exe -m pytest tests/ -q
```

### 无窗口求解入口

- **单件理想转轴示例**：
  ```powershell
  .\build\world\world_release.exe native\world\examples\plate.json
  .\build\world\world_release.exe native\world\examples\tee.json
  ```
- **多体装配（固定连接 / 理想旋转副 / 有限转矩 / 粘性阻尼）**：
  ```powershell
  .\build\world\world_release.exe --assembly <assembly_request.json>
  ```
- 传入 `-` 可从标准输入（二进制 UTF-8）读取完整 JSON 请求。

### 独立 C++ 契约自测

```powershell
.\build\world\world_trial_contract.exe
.\build\world\world_m23_contract.exe --self-test
```

## 模块职责

| 文件 | 职责 |
| :--- | :--- |
| `src/strict_json.cpp` | RFC 8259 字节级严格 JSON 预检（非法 UTF-8、控制字符、重复键、嵌套深度、浮点上下溢、64 位整数回绕） |
| `src/design_parse.cpp` | 请求预检、参数校验与单位归一 |
| `src/geometry.cpp` | 局部系 OCCT B-Rep 拉伸/切除、精确质量/质心/惯量积分与按面三角化网格 |
| `src/connections.cpp` | 固定连接/理想旋转副几何校验、无量纲雅可比 SVD/QR 秩与冲突诊断、迭代 Tarjan 环路检测 |
| `src/drive_load.cpp` | 有限恒转矩输入（含定时断能）与粘性阻尼负载校验及绑定 |
| `src/dynamics.cpp` | 无冗余平面约束分解 + 固定步长隐式 HHT + `CheckedQRMulti` + 解析刚性阻尼加载器（`ChLoadCustom`/`ChLoadCustomMultiple`） |
| `src/trajectory.cpp` | 独立快照能量收支核算（$W_{\mathrm{in}}$、$W_{\mathrm{load}}$、$\Delta T$、$\Delta U$、$R_E$）、半步收敛校验与七态结论分列 |
| `src/bom.cpp` | 同版装配 BOM 分组（加工件/标准件、未知项“待确认”、示例单列单计） |
| `src/view.cpp` / `src/history*.cpp` / `src/experiment.cpp` | 不可变 `PreparedView` 句柄、唯一原子事务历史与运行编排 |
| `src/work_archive.cpp` | `genesis.work` v1–v4 离线可编辑存档读写、SHA-256 完整性校验与 Win32 原子替换 |
| `src/comparison.cpp` | 冻结的旧单件隔离比较模块（按 [ADR-023](../../docs/DECISIONS.md#adr-023) 待 Stage 3 现代 UI 重构时统一移除） |

## 当前边界与演进

- 现役求解覆盖平面 XY 刚体（`g_z = 0`）、固定连接、理想 `±Z` 旋转副、有限恒转矩与线性粘性阻尼。
- STEP/glTF/STL 互通、3D 建形、Chrono 单边接触摩擦与更多运动副按 [开发路线图](../../docs/ROADMAP.md) 依次接入。
- 详细架构与决策见 [架构基线](../../docs/ARCHITECTURE.md) 与 [决策录](../../docs/DECISIONS.md)。
