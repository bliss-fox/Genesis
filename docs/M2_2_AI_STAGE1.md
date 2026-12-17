# Genesis M2.2-AI 第一阶段开发与冻结判据｜手工比较与隔离试算

2026-12-17 · 开发前冻结判据 v1.0 · [ADR-014](DECISIONS.md#adr-014) · [ADR-015](DECISIONS.md#adr-015) · [M2.2 限定放行](M2_2_RELEASE.md) · [M2.2-AI 验证规程](M2_2_AI.md) · [阶段放行表](ARCHITECTURE.md#genesis-release)

> 本文件在修改任何生产代码与运行任何试算之前冻结第一阶段（手工比较与隔离试算）的架构契约、身份体系、状态机、近零判据、数值门槛、资源/交互预算、六个验收出口用例矩阵，以及后续真实模型与真人对照的接口预留。**取得运行结果后严禁修改既定阈值以迎合结果。**

---

## 1. 基线与阶段授权边界

| 项目 | 冻结值 |
| --- | --- |
| 主仓 | `E:\Genesis`（兼容连接 `E:\assembly-engine-client`） |
| M2.2 冻结产品基线 | `3a49f6a0f542573814bf5197d9e0126c1017e643`（树 `9038cede34b608301edddea9f911a75c3b541f12`） |
| 授权开工提交 | `ace2ad32f2874ff3384d5a51cd8b4a97ce72ce4c`（含 ADR-015 与阶段门禁） |
| M2.2 状态 | 限定放行（D01–D11、D13 通过；D12、D14 未验；原始独立结论不变） |
| M2.2-AI 状态 | 开发中（A01–A10 全部未验；本阶段仅覆盖第一阶段手工比较与隔离试算） |
| M2.3 状态 | 禁止启动 |

**第一阶段授权范围（只读试算，无正式写入权）**：

1. 读取当前有效 `hinged` 正式作品的不可变基版。
2. 从同一基版 O 无副作用派生两个合法候选支点 A、B。
3. 在隔离动力学环境中串行执行真实物理试算（`O → A → B`）。
4. 读取原始试算证据并执行确定性物理评价与原因解释。
5. 取消单个候选、取消整项任务、修改候选重算或关闭比较。

**本阶段严格禁止**：接入新的外部大模型/推理服务、合并 AI-01、重训拖动分类器、自动生成用户未指定的支点、替用户决定最佳候选、正式采纳候选写入 `History`、修改 M2.2 冻结包或原始验收结论、启动 M2.3。比较全过程在 `--assist off` 下完成，模型调用次数恒为 `0`。

---

## 2. 架构设计与模块职责

```text
正式作品 (world::History, 唯一正式写入口)
   │ 只读不可变 world::View (O)
   ▼
world::check_comparison_base(O)           ── 核验 hinged、+Z 轴、无切口、合法物性与 View 完整性
world::prepare_pivot_candidate(O, P_x)    ── 与 History::move 共用轴线/坐标校验，不持有 History 写权
   ├── 候选 A (projected_revision = R_O + 1, 独立 candidate_id)
   └── 候选 B (projected_revision = R_O + 1, 独立 candidate_id)
   ▼
world::ComparisonSession                  ── 独立任务/候选/运行身份、后台串行队列、取消/超时/过期门禁
   │ 每路独立 world::run_experiment(view, publish, stop) → 独立 ChSystemNSC，共享只读 OCCT 物性
   ▼
world::evaluate_comparison(...)           ── 确定性物理计算（τ_z, I_P, α_obs, α_ref, 近零与反向判定）
   ▼
apps/world_viewer/comparison.{hpp,cpp}    ── 原生窗口手工比较入口、选点/精确输入/结果表/输入隔离
scripts/recheck_m22_ai_stage1.py          ── 独立于窗口的 CLI 复算 + Fraction 积分 + DOP853 校核 + 负检
```

关键隔离约束：

- **同一基版分叉**：必须形成 `O → A` 与 `O → B`，严禁 `O → A → B`。修改 A 仅重建 A 的 `candidate_id` 与结果，绝不污染 O 与 B；修改 B 同理。
- **共用校验规则**：`History::move` 与 `prepare_pivot_candidate` 共用 `validate_pivot`、`different_axis`、精确 JSON 数值编码和 `parse_hinge` 校验，禁止复制分叉。
- **不改正式历史**：候选派生与比较运行不接受 `History` 引用，不递增正式 `revision_serial`、`geom_serial`、`part_serial`、`hinge_serial`，不修改撤销栈与重做栈。
- **独立线程与发布通道**：比较试算使用独立工作线程与独立结果队列，绝不占用 `Client::active`、`Trial`、`active_build` 或正式试摆时钟。

---

## 3. 身份体系与生命周期规则

### 3.1 必备身份字段

| 字段 | 生成规则与生命周期 |
| --- | --- |
| `work_id` | `"work-" + session_id`（会话内作品标识，绝不取内存指针地址） |
| `session_id` | 进程级会话 ID（时间戳 + PID 或显式传入的独立会话 ID） |
| `part_id` / `hinge_id` | 来自不可变正式 `View` 的稳定对象 ID |
| `base_revision` | 正式基版修订号 `R_O`（`>= 1`） |
| `geometry_revision` / `base_geometry_key` | 来自 `view_data(O).geometry.revision` 与 `mesh.geometry_key` |
| `design_fingerprint` / `simulation_fingerprint` / `experiment_fingerprint` | 已有 SHA-256 指纹 |
| `revision_fingerprint` | `R_O > 1` 时的修订绑定 SHA-256 |
| `interaction_generation` | 创建比较基版时的窗口/会话交互代次 |
| `task_id` | `"cmp-task-<4位序号>-<8位随机hex>"`，每次新建比较任务唯一生成 |
| `request_generation` | 同一任务内每次发起/重试试算单调递增 |
| `candidate_id` | `"cand-<O|A|B>-<代次>-<8位随机hex>"`，每次修改候选坐标生成新 ID |
| `candidate_generation` | 每个候选槽位独立递增的修改代次 |
| `run_id` | `"cmp-run-<O|A|B>-<单调序号>-<8位随机hex>"`，每次实际试算唯一生成；重试必用新 ID |

### 3.2 身份有效性校验门禁

应用任何试算结果前必须同时通过以下 9 项检查，否则拒收并落盘 `applied=false` 与具体原因：

1. 窗口/会话未关闭（`!closing`）。
2. 当前存在有效比较任务（`task.valid == true`）。
3. 正式基版与当前正式世界完全一致（不可变句柄相等、`work_id`、`base_revision`、`design_fingerprint`、`experiment_fingerprint`、`base_geometry_key` 与 `interaction_generation` 全匹配；编辑后撤销回同形也会因修订号、新句柄与代次变化而失效）。
4. `result.task_id == task.task_id` 且 `work_id`、`session_id` 一致。
5. `result.request_generation == task.request_generation` 且 `result.interaction_generation == base.interaction_generation`。
6. `result.slot` 对应槽位的当前 `candidate_id`、`candidate_generation`、`candidate_experiment_fingerprint` 全一致（拦截 A/B 互换与过期候选）。
7. `result.run_id` 与该槽位当前签发的预期 `run_id` 一致（拦截串号与旧运行复活）。
8. `result.run_id` 尚未被消费（拦截重复投递，保证幂等）。
9. 该槽位未被单独取消或标记过期。

### 3.3 状态机

- **运行状态（`run_status`）**：`queued` | `running` | `completed` | `cancelled` | `timeout` | `failed` | `stale`
- **工程校核状态（`engineering_status`）**：`passed` | `failed` | `incomplete` | `not_checked`
- **单项反向状态（`reverses_relative_to_base`）**：`baseline`（仅 O）| `yes` | `no` | `indeterminate`
- **整体比较结论（`conclusion`）**：
  - `only_a_reverses` / `only_b_reverses` / `both_reverse` / `neither_reverses`
  - `zero_gravity` / `base_near_zero` / `candidate_near_zero`
  - `partial_failure` / `cancelled` / `timeout` / `out_of_tolerance` / `stale` / `incomplete` / `not_checked`

运行完成（`run_status == completed`）与工程通过（`engineering_status == passed`）严格分列。无请求目标时保留 `evaluation.status = "not_checked"`。存在完整起步证据但整段轨迹超差时，单列 `startup_comparison` 事实，整体结论仍为 `out_of_tolerance`，`comparison_evidence_complete = false`。

---

## 4. 坐标、单位、工况与数值验收门槛

- **坐标系与单位**：世界 XY 平面、中面 `Z = 0`、理想单轴 `+Z`（右手定则，相机翻转不改物理符号）。坐标输入为 `mm`，物理计算统一 `SI`（`m`, `kg`, `s`, `rad`）。候选保持原工作面 Z（`pivot_mm[2] == base_pivot_mm[2]`），禁止自动吸附或隐式取整。板外候选通过 `validate_pivot` 与 `different_axis` 后合法允许，但显式标注 `outside_part = true`（「外置轴 · 试验假设」）。
- **标准桌面尺度默认数值条件**：重力 `(0, -9.81, 0) m/s²`，静止释放（初速 `0`），主步长 `250 μs × 4000 步`（`4001` 快照含初态），半步校核 `125 μs × 8000 步`（`8001` 快照含初态），总时长 `1 s`，Project Chrono `SparseQR` + `EULER_IMPLICIT_LINEARIZED`。
- **半步证据区分**：生产 `run_experiment` 报告中的 `trajectory.half_step` 记录半步统计摘要；需要逐帧原始半步取证时，由复核工具以同版 `world_release.exe` 独立执行 `125 μs × 8000 步` 并保存 `8001` 帧原始报告，绝不把摘要宣称为已核验全量半步快照。

| 指标 | 允许误差（适用标准桌面尺度验证范围） |
| --- | ---: |
| 体积 | `<= 1e-7 mm³` |
| 质量 | `<= 1e-13 kg` |
| 质心各分量 | `<= 1e-13 m` |
| 质心惯量各分量 | `<= 1e-13 kg·m²` |
| 正常重力起步角加速度 | `<= 0.01 rad/s²` |
| 零重力或精确过质心起步误差 | `<= 1e-8 rad/s²` |
| 固定点漂移 | `<= 0.01 mm` |
| 质心运动半径误差 | `<= 0.01 mm` |
| 整段角度误差 | `<= 0.25°` |
| 相对能量漂移 | `<= 0.005` |
| 半步角度收敛 | `<= max(0.70 × 主步角度峰值, 1e-8°)` |
| 半步能量收敛 | `<= max(0.70 × 主步能量峰值, 1e-10)` |

---

## 5. 预登记近零方向判定规则（开发前冻结）

数值精度容差（`0.01 rad/s²`）与起转方向可辨识阈值属于两个不同问题：当 `|α|` 接近数值误差界时，合格范围内的数值残差或浮点噪声可能导致符号翻转。

| 规则项 | 冻结值与依据 |
| --- | --- |
| 近零阈值 `NEAR_ZERO_ALPHA_RAD_S2` | **`0.05 rad/s²`**（正常重力起步容差 `0.01 rad/s²` 的 `5×` 保护带，对应 120×60×10 mm 铝板约 `7.65 μm` 水平力臂） |
| 边界归属 | **闭区间包含等号**：`|α| <= 0.05 rad/s²` 判为 `near_zero`（方向不可可靠判定）；严格 `|α| > 0.05 rad/s²` 才允许赋予确定方向（`> +0.05` 为 `positive`，`< -0.05` 为 `negative`） |
| 双重检查 | **同时**检查 Chrono 起步观测值 `α_observed = ω₁ / Δt` 与独立理论参照 `α_ref = τ_z / I_P`：二者均须严格满足 `|α| > 0.05` 且符号一致，且 `|α_observed - α_ref| <= tolerance` |
| 特殊零力矩工况 | 零重力（`g = 0`）、精确过质心（`d_⊥ = 0`）或偏离质心但沿重力线零力矩（`r ∥ g`, `τ_z = 0`）均满足 `|α_ref| = 0 <= 0.05`，自动归入不可反向判定并保留各自物理诊断原因 |
| 成对边界对照 | 预登记合成矩形（质心 `x=60 mm`）：内侧 `P=(59.993, 30)` 理论 `α_ref = -0.045780 rad/s²`（`<= 0.05`，必判 `near_zero`）；外侧 `P=(59.991, 30)` 理论 `α_ref = -0.058860 rad/s²`（`> 0.05`，必判 `negative`）；另在评价器单测验证 `0.05`（含等号，近零）与 `0.05 + 1e-9`（越界，定向） |

### 5.1 反向起转判定 9 条件（全部满足方判 `yes`）

1. 原版 O 与候选 X 输入合法。
2. O 与 X 实际计算均完成（`run_status == completed`）。
3. O 与 X 起步观测 `α_observed` 均存在且有限。
4. O 与 X 理论参照 `α_ref` 均存在且有限。
5. O 与 X 起步误差均满足限值（`startup_check_status == passed`）。
6. O 与 X 各自观测方向与理论方向一致。
7. O 与 X 的观测值和理论值均严格越过 `0.05 rad/s²` 近零区间。
8. `sign(α_O) != sign(α_X)`（沿固定 `+Z` 轴右手定则）。
9. 运行身份、基版归属与候选绑定检查完整通过。

---

## 6. 预登记预算与资源回收要求（开发前冻结）

| 预算项 | 冻结上限 | 测量方式与理由 |
| --- | --- | --- |
| 单次试算预算 `single_trial_timeout_ms` | `15,000 ms` | Chrono 1 s（4000 主步 + 8000 半步）典型墙钟耗时约 0.2–1.0 s；15 s 足以覆盖重载机器同时在异常挂起时明确超时 |
| 整体比较任务预算 `task_timeout_ms` | `45,000 ms` | 串行 `O → A → B` 三路总上限（`3 × 15 s`） |
| 单任务运行次数预算 `max_runs` | `12` 次 | 每次完整比较消耗 3 次（O/A/B），允许用户修改与重试最多 4 轮，超出显式报 `budget_exhausted` |
| 取消响应预算 | `<= 250 ms` | 从调用 `cancel_slot`/`cancel_task` 到工作线程退出 `run_experiment` 并投递 `cancelled` 的墙钟间隔；每步检测 `stop_token` |
| 连续预览交互预算（60 Hz 目标） | `P95 <= 50 ms` | 沿用 M2.1b/M2.2 同口径：每轮 `>= 160` 次连续更新、`>= 120` 个互异位置独立呈现、3 轮，测 CPU 消息到首次含该序号的 Present 返回；合并样本单独计数且不记为 0 |
| 后台试算期间界面交互响应 | `P95 <= 50 ms` | 串行比较在后台线程执行，窗口主线程消息泵与渲染不等待求解完成 |
| 资源回收要求 | 0 残留线程 / 0 对象泄漏 | 连续 10 轮创建/取消/重试后，所有 `std::jthread` 已 join、活跃与退役队列归零、正式场景对象数恒定不变 |

---

## 7. 六个固定验收出口与用例矩阵

1. **出口一：手工入口与候选合法性（I01–I12）** — `tests/test_m22_ai_candidates.py`（及实窗对应步骤）
   - `I01` 空台尝试比较；`I02` 无轴作品尝试比较；`I03` 合法有轴作品进入比较；`I04` 鼠标选点 A/B；`I05` 精确坐标输入 A/B；`I06` A 与 O 重合；`I07` B 与 O 重合；`I08` A 与 B 重合；`I09` 非有限或超精度坐标；`I10` 合法板外理想轴（含外置轴假设提示）；`I11` 修改已选定候选；`I12` 取消并重新进入比较。
2. **出口二：正式作品与历史完全隔离（H01–H12）** — `tests/test_m22_ai_isolation.py`
   - `H01` 进入比较前后状态一致；`H02` A、B 均从同一 O 派生；`H03` 修改 A 不污染 B；`H04` 修改 B 不污染 A；`H05` 三次试算完成后正式作品不变；`H06` 取消后不变；`H07` 求解失败后不变；`H08` 非空撤销栈保护（真实撤销核验内容）；`H09` 非空重做栈保护（正式移轴 → 撤销 → 确认可重做 → 比较/修改/取消 → 执行重做并恢复原正式设计）；`H10` 连续多次比较不消耗正式修订与对象编号；`H11` 候选试算不覆盖正式试摆报告与当前评价；`H12` 正式修改作品后旧基版立即失效。
3. **出口三：真实物理与工程评价（P01–P18）** — `tests/test_m22_ai_physics.py`
   - 合成矩形正对照（120×60×10 mm, ρ=2700, `m=0.1944 kg`, `C=(60,30,0) mm`, `O(30,30)→-122.625`, `A(90,30)→+122.625`, `B(45,30)→-85.3043478261 rad/s²`）、非对称四边形/五边形、凹八边形（含负坐标与小数）及反绕轮廓。
   - 覆盖：`P01` 仅 A 反向、`P02` 仅 B 反向、`P03` A/B 均反向、`P04` 均不反向、`P05` O 精确过质心、`P06` 候选精确过质心、`P07` 近零区间、`P08` 近零阈值内外成对对照、`P09` 关重力、`P10` 交换 A/B 顺序、`P11` 相机翻转不改结论、`P12` 仅改评价目标不动原始物理、`P13` 陌生非对称轮廓、`P14` 内凹轮廓、`P15` 反绕轮廓与小数坐标、`P16` 真实求解器失败（极低密度 SparseQR 残差失败）与超差、`P17` 粗步 `1000 μs` 起步合法但整段轨迹不合格、`P18` 零重力矩但轴未过质心（`P=(60,10,0)`）。
4. **出口四：异步、取消、失败与过期隔离（L01–L20）** — `tests/test_m22_ai_lifecycle.py`
   - 明确分列 `real_production`、`real_solver_failure`、`controlled_fault_injection`、`protocol_constructed` 四类标签，覆盖全部 `L01–L20`。
5. **出口五：原生实窗与交互可用性** — `apps/world_viewer/comparison.{hpp,cpp}` + `scripts/exercise_m22_ai_stage1.py` + `tests/test_m22_ai_window.py`
   - 1440×900 与 960×900，遵循实窗授权边界（未获新桌面授权时标记待验并提供完整可执行步骤）。
6. **出口六：证据完整性与独立复算准备** — `scripts/recheck_m22_ai_stage1.py` + `tests/test_m22_ai_evidence.py`
   - 正检（含独立 `world_release.exe` 复算、独立 `Fraction` 多边形积分、独立 `DOP853` 轨迹校核、独立 `125 μs × 8000` 原始半步快照复算）+ 12 项单字段负检反例，摘要校验与内容校验分离执行。

---

## 8. 后续阶段预留接口（本阶段不执行）

### 8.1 后续三组真人对照设计（M2.2-AI 后续切片 / A09）

- **分组**：手工组（关闭 AI，逐次手工移轴试摆并记录）vs 工具组（启用本阶段确定性双候选比较工具，关闭模型）vs 模型组（复用同一工具并接入真实语义模型）。
- **设计**：同批未参与开发者按拉丁方换序完成等难、互异陌生轮廓任务，包含至少 1 项刻意偏离常规的特殊意图任务；事前冻结参与人数、任务配对、计时起止与判定标准。
- **指标**：首次独立完成率、总耗时、无效操作数、误采纳后撤销数、遮挡/打断次数、因果解释正确率、特殊意图保留率。工具收益 = 工具组 vs 手工组；模型增量 = 模型组 vs 工具组。

### 8.2 后续真实语义模型数据接口（M2.2-AI 后续切片 / A02 & A07）

- **最小只读输入上下文**（仅在用户主动触发任务时构建，禁止外发整份本地事件流或密钥）：
  - `base_summary`：`work_id`, `part_id`, `hinge_id`, `base_revision`, `pivot_mm`, `axis`, `com_mm`, `mass_kg`, `frame`, `units`。
  - `user_request`：用户自然语言请求原文、选中的候选点引用列表 `[{candidate_id, slot, pivot_mm, outside_part}]`。
  - `allowed_actions`：当前世界状态允许的受控动作清单（如 `compare_pivots`、`explain_only`、`clarify`、`abstain`）。
- **受控结构化输出契约**：仅接受 `{intent, protected_relations, candidate_order, clarification_needed, abstain_reason}`，由确定性工具校验全部 ID 与保护关系（如用户要求“原支点也不能动”则立即阻断移轴并说明能力边界），模型严禁直接填写几何尺寸、物理数值或写入正式 `History`。
