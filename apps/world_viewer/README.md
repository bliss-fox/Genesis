# Genesis Native Viewer (`apps/world_viewer`)

Windows x64 原生 DX12 客户端（`Genesis.exe`），基于 **Wicked Engine 0.72.156** 渲染并动态链接 `world.dll`，只读消费后台 Chrono 线程发布的已提交物理快照。

## 构建与启动

```powershell
.\scripts\build_viewer.ps1
& .\build\world_viewer\Genesis.exe --assist off
```

- 无参数启动直接进入空白试验台；显式传入作品路径可离线重开 `genesis.work` v1–v6 存档：
  ```powershell
  & .\build\world_viewer\Genesis.exe .\build\world_viewer\works\<作品>.genesis.json --assist off
  ```
- 显式传入 `apps\world_viewer\cases\start.json` 可打开单件示例。

## 现役主要交互说明

| 功能 | 快捷键 / 操作 | 说明 |
| :--- | :--- | :--- |
| 视角控制 | 右键拖动 / 中键拖动 / 滚轮 / `1` / `Home` / `F` | 旋转 / 平移 / 缩放 / 正视 / 复原斜视 / 适配当前视野 |
| 空白台建形 | 左键落点 / `R` 矩形 / `Shift` 15° 吸附 / `E` 精确坐标 / `Enter` 闭合与生成 | 在 XY 平面绘制闭合轮廓、设厚度与密度，经 OCCT 生成实体 |
| 多零件管理 | `A` 添加零件 / `K` 或 `Ctrl+D` 复制 / 双击或 `G` 原位编辑 / `M` 设机架 / `Delete` 删除 / `B` 同版 BOM | 统一多零件世界、永久 ID 发号、加工件/标准件同版 BOM 分组 |
| 自由连接 | `J` 打开连接面板（重叠 1 击落销 / 分开 2 击自动对齐）/ 旋转副 `R` / 固定 `X` / 移动副 / 圆柱副 / 球铰 + X/Y/Z 轴向切换 | 支持五类空间运动副、局部锚点点选/输入、拓扑 DOF 实时显示与改形失效警示 |
| 动力与负载 | `T` 打开配置面板（支持 3D 视口直接点击旋转副绑轴） | 设置有限恒转矩、方向、定时断能与粘性阻尼负载 |
| 运行与回放 | `F5` 启动 / `F6` 暂停恢复 / `F7` 停止 / `F9` 复位 / 按住 `Space` 试动 | 后台固定步长 Chrono 求解，右侧实时显示转速、转矩、功率与能量残差 |
| CAD 互通 | `Ctrl+I` 导入 STEP / `Ctrl+E` 导出 STEP·glTF·STL | 支持外部 STEP 零件/装配一键导入（单次 `Z` 撤销），以及 STEP AP242、glTF 2.0（`.glb`/`.gltf`）、STL 导出 |
| 3D 特征与位姿 | `G` 键进入编辑 → `+打孔` / `+圆角` / `+倒角` / `Z高` / `RX/RY` | 在任意自创或导入零件上叠加 OCCT 通孔/盲孔、全边圆角/倒角及 6-DOF 3D 位姿 |
| 历史与存档 | `Z` 撤销 / `Y` 重做 / `Ctrl+S` 保存 / `Ctrl+Shift+S` 另存为 / `Ctrl+O` 打开 | 原子写盘 `genesis.work` v1–v6，含未保存防丢保护（`UnsavedGuard`） |

## 架构状态与后续规划

- 按 [ADR-023](../../docs/DECISIONS.md#adr-023)，本客户端当前的手写 HUD 以及旧单件 `comparison` / `assist` 接线保持冻结，将在 [开发路线图 Stage 3](../../docs/ROADMAP.md) 引入现代 CAD/CAE 工作区 UI（工具栏、大纲树、可视化属性检视器、3D Gizmo 与实时曲线）时一次性彻底替换。
- 无窗核心回归与轻量工程门禁见根目录 [AGENTS.md](../../AGENTS.md)。
