# AGENTS.md — Genesis 工程契约与开发规约

> 本文件是 Genesis 主仓的强制工程规约，适用于所有开发者与 AI Agent。修改代码前先阅读本文件、[架构基线](docs/ARCHITECTURE.md)、[开发路线图](docs/ROADMAP.md) 与 [架构决策录](docs/DECISIONS.md)。

## 1. 单一真值源（Single Source of Truth）

- **现役架构与诚实能力矩阵**：[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)
- **愿景与四阶段完成度规划**：[`docs/ROADMAP.md`](docs/ROADMAP.md)
- **架构决策录（ADR）**：[`docs/DECISIONS.md`](docs/DECISIONS.md)
- **自动化轻量工程门禁**：[`tests/test_architecture_gates.py`](tests/test_architecture_gates.py)
- **历史代码归档**：清理前的完整基线与原生 AI-01 分支完整留存于不可变 Git Tag `archive/legacy-workbench-20261225` 与 `archive/ai-01-3b21333`。
- **外部只读参考库**：`E:\project`（**严格只读，禁止写入、修改或提交任何变更**）。

---

## 2. 不可妥协的工程红线（Hard Invariants）

1. **严禁“未检即通过”的虚假真值**
   - 任何工程校核或物理试算在未执行、取消、超差、动力不足、不支持工况或求解失败时，必须显式输出对应状态与精确诊断，绝不可报告虚假通过。

2. **严禁对不支持的物理/运动工况静默误算**
   - 超出当前物理模型或求解器边界的输入必须显式报错拒绝，绝不可静默套用错误公式或伪造结果。
   - 严禁用强制运动副（如 `ChLinkMotorRotationAngle` / `ChLinkMotorRotationSpeed`）或预设轨迹冒充有限力矩/力驱动的正向动力学求解。

3. **OCCT 精确几何与 AI 分工红线**
   - 所有几何尺寸、体积、质量、质心与惯量必须由 **OCCT 确定性算法** 计算，独立数学校验使用 `Fraction`/`Decimal` 或独立积分器核对；严禁模型猜测、插值或直接写回物理尺寸与试验结论。
   - 评价目标、UI 回放或 AI 建议绝不可反向驱动物理运动；正式修改只能经世界内核的原子事务历史入口提交。

4. **商业闭源零 GPLv3 传染红线**
   - 严禁引入任何 GPL-3.0 强传染依赖（如 `SolveSpace`/`libslvs`、`Dune3D`、GPL 版 Qt）。
   - `OCCT`（LGPL-2.1）必须保持动态链接边界（`.dll`），不得静态链入主程序。

5. **装配 BOM 分组展示规范**
   - 装配视图按同版 BOM 分列 **加工件** 和 **标准件** 两组，逐项展示名称、编号、计划用量与所选装配实例数，并分别汇总种数和件数。
   - 采购总成、内部件等保留原类别；类别、编号或计划用量缺失时显式标为“待确认”（未知数量不按 0 求和）；示例/演示数据单列单计。

---

## 3. 日常开发与验证工作流

1. **主线直接开发，保持改动聚焦**
   - 直接在 `main` 上以聚焦的垂直切片迭代，同一时刻只安排一个写入者；提交前核对暂存范围，不夹带无关改动。
   - 禁止在 `E:\` 盘根目录新建任务、备份或临时目录；临时文件仅放系统临时目录并在完成后清理。
   - 未经负责人明确授权，不得向公开远端 `origin/main` 推送；严禁提交密钥、私人作品（如 `build/world_viewer/works/`）、会话日志或原始依赖二进制。

2. **轻量高频验证（极速无窗闭环）**
   - 原生 C++ 内核与客户端构建（MSVC `/W4 /permissive-`）：
     ```powershell
     .\scripts\build_world.ps1
     .\scripts\build_viewer.ps1
     ```
   - 环境自检与轻量架构门禁（`<3s`）：
     ```powershell
     .\.venv\Scripts\python.exe scripts\check_env.py
     .\.venv\Scripts\python.exe -m pytest tests/test_architecture_gates.py -q
     ```
   - 全量无窗核心回归（`~40s`，覆盖 OCCT 几何、多零件、连接、动力负载、v1–v4 存档、试算通道、严格 JSON）：
     ```powershell
     .\.venv\Scripts\python.exe -m pytest tests/ -q
     ```

3. **架构变更记录**
   - 任何涉及技术选型变更、求解器切换、存档版本升级或能力边界调整的改动，必须同步在 `docs/DECISIONS.md` 新增 ADR 并更新 `docs/ARCHITECTURE.md` 能力矩阵。
   - 每次交付须诚实列明：实际运行的构建与测试结果、当前已知局限及尚未验证的边界。
