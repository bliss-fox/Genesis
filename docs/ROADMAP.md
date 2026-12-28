# Genesis 愿景与四阶段完成度路线图

## 愿景

让创作者从一块空白工作台出发，亲手构建、装配、驱动并验证引擎开发者从未预设过的机械与自动化设备——移动一个支点、替换一块零件、改变负载或增加约束，系统都基于真实几何与物理定律给出诚实反馈，而不是依赖预写动画或硬编码设备模板。

<a id="discovery"></a>

### 一台机器的失败，能不能成为另一台机器的起点？

我想造一台能把工件送到下一站、停下来等人夹取的机器。它没能停住。准备丢掉这个方案时，我注意到工件从观察区穿过，速度相当平稳。要是另一位创作者恰好想在工件运动时观察它，这段失败的经历，对他有没有用？

**探索示例 · 停在这里，还是恰好经过？** 在[搬运试验](../tests/test_stage4_automation_ai.py#L204-L423)的基础上另做了一组仿真。两种方案的控制器都报了完成。第 550 ms，两个工件的质心都在 B 区，沿运动方向的范围是 40–65 mm。多看一会儿，区别就出来了。

| 方案 | 550 ms 时的位置 X | 当时的水平速度 | 700 ms 时的位置 X |
| --- | ---: | ---: | ---: |
| A | 40.22 mm | 181.63 mm/s | 66.97 mm |
| B | 49.60 mm | 约 0 mm/s | 49.60 mm |

要等下一站夹取，我会留下 B 继续试。对 A，我会保留原来的失败，再问一道新题。假如观察需要连续 100 ms，工件在这段时间里能一直向右穿过观察区吗？

在选定的工况下，A 恰好赶上 550–650 ms 的固定观察窗口。把接触摩擦参数分别调低、调高 5%，一次进入太晚，一次离开太早。若从工件进入时开始计时，三个工况都满足示例中的运动要求。**改变计时起点，发现了另一种可能的用途。原来的停放要求依然没有满足。** 下游能否按来料触发，还要由接手的人确认。

<details>
<summary>这组探索仿真能说明什么？</summary>

本例另选工况，保留夹持力达到阈值才开始搬运的条件，滑台驱动力设为 15 N，A、B 的单侧夹持力分别设为 18 N、36 N。上表采用 1 ms 步长，夹爪与工件的静摩擦参数均为 0.005，滑动摩擦参数随之调整。仓库原有的正、负回归用例及判据保持原样。

观察用途是在看过轨迹后提出的假设。要求窗口内各采样点的质心都在 B 区（X 40–65 mm、Y 19–21.5 mm），向右速度大于 100 mm/s，且 800 ms 时已越过右边界。另以 0.5 ms 和 0.25 ms 步长复核，具体时刻有变化，上述判断一致。只改变读数的起点，沿用同一条轨迹。尚未模拟相机响应、触发延迟或下一站夹取，也没有实物测量。

</details>

**我希望下一位创作者可以连原设计都不用，单独带走这道实验。** 他可以换一套机构，沿用同样的工况和反例，亲手检验自己的办法。从机器到工位再到产线，每次组合都会带来新问题。上游送到的时刻、位置和速度，能否满足下游接手的条件？两台机器各自成功，仍要一起试过才知道。

这是长期愿景。即使 Genesis 的 AI 能独立设计和分析整台机器，创作者也应该能把问题带到 Genesis 之外，用另一套模型或实物测量质疑它的预测。另见 [ReplayDelta 如何检验 Genesis](https://github.com/bliss-fox/ReplayDelta/blob/main/docs/PROJECT_VISION.md) 和 [TraceDesk 怎样保留改主意的理由](https://github.com/bliss-fox/TraceDesk/blob/main/docs/PROJECT_VISION.md#reconsider)。

---

## 当前起跑线（2026-12-25 精简完成后）

经过 [ADR-023](DECISIONS.md#adr-023) 仓内瘦身与流程解绑，Genesis 已收敛为纯 C++20 单栈工程（`OCCT 7.9.3` + `Project Chrono 10.0` + `Wicked Engine 0.72.156`），核心无窗回归套件可在约 40 秒内跑完，轻量架构门禁不到 3 秒。

当前已具备的底座能力：
- 平面多零件拉伸造形、精确 OCCT 质量/惯量积分、永久身份发号与同版 BOM 分组；
- 固定连接与理想旋转副、雅可比 SVD/QR 秩诊断与 Tarjan 环路检测；
- 有限恒转矩、定时断能、粘性阻尼、隐式 HHT 求解、半步校核与能量收支核算；
- `genesis.work` v1–v4 离线可编辑存档与原子写盘保护。

**本机已就绪但尚未接线的重型能力**（零额外下载即可推进 Stage 1–3）：
- `build/world-deps/Library/` 已包含完整 OCCT 7.9.3 `TKDESTEP`、`TKXCAF`、`TKDEGLTF`、`TKDESTL`、`TKRWMesh` 动态库与头文件；
- `build/world-deps/chrono-src/` 已包含 Chrono Bullet 碰撞与全套运动副源码；
- `build/viewer-deps/wicked/` 已编入 Wicked Engine `wi::gui` 组件。

---

## 四阶段完成度规划

```mermaid
flowchart LR
    S1["Stage 1<br/>CAD 互通与 3D 建形"] --> S2["Stage 2<br/>Chrono 接触摩擦与新关节"]
    S2 --> S3["Stage 3<br/>现代 CAD/CAE UI + 拆旧 HUD"]
    S3 --> S4["Stage 4<br/>传感器 + 虚拟控制 + 多零件 AI"]
```

### Stage 1：真实 CAD 互通与 3D 建形（已完成 · [ADR-024](DECISIONS.md#adr-024)）

**目标**：打破“只能画平面 XY 直边拉伸件”的瓶颈，打通外部工业 CAD 资产互通与基本 3D 零件建形。

- **STEP / glTF / STL 读写闭环**（已完成）
  - 已在 `native/world/CMakeLists.txt` 与 `apps/world_viewer/CMakeLists.txt` 链接 `TKDESTEP`、`TKXCAF`、`TKDEGLTF`、`TKDESTL`、`TKRWMesh`、`TKFillet` 并固化零 GPLv3 传递运行时 DLL；
  - 已支持导入真实外部 STEP 单件与多件装配（保留零件名、实例变换和无损 B-Rep，并归一化单位。Genesis 装配采用扁平零件列表，`tests/test_cad_io.py` 对 `festo_eadp_assembly.step` 12 件装配导入与 STEP AP242 往返体积/质心精度回归全绿）；
  - 已支持导出精确 STEP AP242、米制标准 glTF 2.0（`.glb` / `.gltf`）与二进制/ASCII STL，并接入 `Genesis.exe`（`Ctrl+I` 导入 STEP、`Ctrl+E` 导出 CAD）。
- **3D 建形与特征补全**（已完成）
  - 已实现解析圆（`circle`）、腰形槽（`slot`）、混合直线+三点圆弧草图（`sketch`）、通孔/盲孔（`hole`）、槽切（`slot_cut`）、多边形盲腔（`pocket`）、边圆角（`fillet`）与边倒角（`chamfer`）；
  - 已支持自定义工作平面（`xy`/`xz`/`yz` 与任意正交基）、完整 6-DOF 3D 位姿（$R_z R_y R_x$）、`genesis.work` v5 离线重开存档以及 `Genesis.exe` 零件编辑模式内的 3D 姿态与打孔/圆角/倒角交互入口（`tests/test_3d_features.py` 解析体积/质心/惯量张量回归全绿，且平面动力学对 3D 倾角显式拦截）。

---

### Stage 2：真实多体物理——接触、摩擦与完整机械运动副（已完成 · [ADR-025](DECISIONS.md#adr-025)）

**目标**：从“无碰撞平面理想连杆”跃迁为能处理真实撞击、限位、推料、摩擦夹持与常见传动的通用多体物理引擎。

- **Chrono 双精度接触与干摩擦求解路径**（已完成）
  - 已在 `scripts/build_world.ps1` 中以 `-DCH_USE_BULLET_DOUBLE=ON` 构建 `Chrono_core.dll`，在 `native/world/src/dynamics_3d.cpp` 中落地 `ChSystemNSC`（`chrono_sparse_qr`/`chrono_bb`/`chrono_psor` + `EULER_IMPLICIT_LINEARIZED`）与 `ChSystemSMC`（`chrono_smc`）双接触求解路径；
  - 已实现从 OCCT 几何确定性派生精确 Box/Cylinder/ConvexHull/TriangleMesh 碰撞体、强制 `contact_material.source` 溯源与共副窄相自碰过滤；
  - 无窗解析基准套件 `tests/test_stage2_physics.py` 全绿验证：斜面静摩擦自锁与动摩擦加速解析解、硬挡块碰撞（测量接触穿透、终点、反弹和能量变化）、推杆摩擦推料断能减速，以及高/低摩擦双爪夹持工件抗重力举升与滑落对照。
- **核心运动副、弹簧、传动耦合、电机曲线与 3D 自由动力学**（已完成）
  - 已接入移动副（`ChLinkLockPrismatic`）、圆柱副（`ChLinkLockCylindrical`）、球副（`ChLinkLockSpherical`）、`limits_mm`/`limits_deg` 行程硬限位、线性/扭转弹簧阻尼（`ChLinkTSDA` + 无跳变 `TorsionalSpringLoad3D`）、齿轮/同步带/丝杠耦合（`ChShaft` + `ChShaftsGear`）、线性推力/阻尼与直流/分段速度-转矩包络曲线；
  - 已在 3D 模式下解除 XY 平面锁，升级 `genesis.work` v6 存档，并在 `Genesis.exe` 连接面板接入移动/圆柱/球副与 X/Y/Z 轴向切换（全量 186 条回归零失败）。

---

### Stage 3：现代 CAD/CAE 工作区 UI（已完成 · [ADR-026](DECISIONS.md#adr-026)）

**目标**：以直观、可发现的现代工程界面取代手写文本 HUD 与 15+ 快捷键盲记，同时彻底清理遗留单件子系统。

- **架构选型与零侵入 DX12 集成**（已完成）
  - 对比 Wicked `wi::gui` 与 **MIT `Dear ImGui v1.91.9-docking` + MIT `ImPlot v0.16`** 后选定后者；
  - 通过 `apps/world_viewer/imgui_backend.{hpp,cpp}` 直接消费 Wicked 公开 `GraphicsDevice` API 与 2 个 DXC 编译的 HLSL6 着色器（`imgui_{vs,ps}.cso`），实现零 Wicked 源码改动、高 DPI 锐利全中文 TrueType 字体、原生 Win32 中文 IME、全局透明中心 DockSpace 与硬件加速实时曲线图。
- **产品化工程工作区**（已完成）
  - 顶部菜单与工具栏：新建/打开/保存/导入 STEP/导出 CAD、一键生成方块/圆柱/腰槽参数件、2D 草图、撤销/重做、3D Gizmo（平移/旋转/关）、仿真启停复位与 3D/平面、碰撞一键切换；
  - 左侧停靠窗：装配大纲树 + 同版 BOM 表格（严格守住加工件/标准件分组、名称/编号/计划用量/实例数、种数/件数汇总、未知项“待确认”与示例单列单计）；
  - 右侧属性检视器：三选项卡可视化实时编辑零件属性/OCCT 物性/3D 特征/碰撞材质、五类 3D 连接副与行程限位、Stage 2 驱动/负载/弹簧/齿轮·皮带·丝杠耦合与 Chrono 求解器配置（全部经 `world::History` 原子提交）；
  - 3D 视口交互式平移/旋转 Gizmo（`Shift` 1 mm / 5° 吸附）+ 底部 `ImPlot` 实时转速/转矩·推力/功率与能量收支/接触穿透曲线及诚实诊断栏。
- **彻底清除旧手写 HUD 与遗留单件子系统**（已完成）
  - 永久删除 `native/world/include/comparison.hpp`、`native/world/src/comparison.cpp` 与 `apps/world_viewer/` 下全部 17 个旧手写 HUD、`comparison`、`assist` 与 `pivot_layout` 文件，更新 `tests/test_architecture_gates.py` 永久锁死旧残留回流。

---

### Stage 4：传感器、虚拟控制与多零件 AI 辅助设计（已完成 · [ADR-027](DECISIONS.md#adr-027)）

**目标**：从单台机械扩展到带感知与时序控制的自动化工位，并接入面向真实多零件装配的现代 AI 辅助。

- **快照传感器与确定性软 PLC 控制闭环**（已完成）
  - 已在 `native/world/src/automation.cpp`、`dynamics_3d.cpp` 与 `trajectory.cpp` 落地四类物理快照传感器（`joint_position`、`limit_switch` 含滞回、`proximity` 3D 距离感应、`force_torque` 关节力/力矩与 Bullet 实测接触法向力），严格在每步 Chrono 求解后采样；
  - 已实现固定扫描周期（`scan_period_us` 须为 `step_us` 正整数倍）零阶保持（ZOH）确定性软 PLC，严格仅控制有限物理力/转矩驱动（拒绝强制速度/位置字段），并在 `tests/test_stage4_automation_ai.py` 实测跑通 3D Bullet 摩擦“检测 → 夹持 → 移栽 → 制动 → 释放 → 完成”多工位联动及低摩擦阴性对照；
  - 已升级 `genesis.work` v7 存档向后兼容支持传感器与控制器保存/重开。
- **多零件 AI 辅助设计、隔离对照与安全加密接入**（已完成）
  - 已在 `native/world/include/ai_advisor.hpp`、`src/ai_advisor.cpp` 实现多零件工程诊断（`analyze_assembly_diagnostics`）与严格隔离的 `world::History` 沙盒 Chrono 对照试算（`evaluate_assembly_candidates_isolated`，CLI `--analyze-assembly` / `--compare-candidates`），严守“AI/规则只给语义与补丁、OCCT/Chrono 实算全部指标、人确认后原子提交”红线；
  - 已选择性复用 `archive/ai-01-3b21333` 原生 C++ WinHTTP TLS + Windows Credential Manager / DPAPI 加密存储（零明文密钥、端点绑定、日志脱敏），在 `Genesis.exe` 右侧停靠窗提供 `自动化·PLC` 与 `AI 辅助·对照` 现代 ImGui 选项卡，并通过 `world_ai_security_contract.exe` 自动化回归验证。


### 工程可信度与验收（[ADR-028](DECISIONS.md#adr-028)）

- 用搬运工位与双传感器滑台核对编辑、撤销、重做及存档后的控制逻辑。删除时报告仍在使用的传感器、运动副和 PLC 步序。
- NSC 和 SMC 分别验证静止保持、起滑和独立动摩擦系数。SMC 硬挡块基准核对不同步长下的终点、反弹和能量变化，记录实际内部步长。
- 按输入公差和既有目标独立判定三维试算。候选对照与直接试算使用相同目标和公差，结果绑定实验版本。
- 搬运验收按工件实际结尾位置区分到位与未到位，两个对照都可以进入 `DONE`。桌面端构建和无窗回归分别验收。

<a id="acceptance-2026-12-26"></a>

#### 2026-12-26 分模块验收记录

- 工程修复提交 `2bf8c8021b13969aa720f9ff6cb9892319dc83ef`，Windows 冷构建与缓存修复 `0481b6ca914387a06c373028cb5c0ed3d02462ee`，OCCT 许可证打包修复及验收基线 `ab6ab87d070557fae7b652a624537a3b5a9851ef`。
- 远端 Ubuntu 架构与策略门禁、Windows 内核与桌面端构建均通过。Windows 全量无窗回归 197 项通过，用时 89.12 s。[GitHub Actions #10](https://github.com/bliss-fox/Genesis/actions/runs/51962564359) · [Windows 任务](https://github.com/bliss-fox/Genesis/actions/runs/51962564359/job/160658942443)
- 本地环境自检及两项原生构建通过，全量回归 197 项通过，用时 66.48 s。验收汇总时定向复跑 8 项，用时 5.29 s。以下数值取自同一验收基线的本地回归夹具，表中数值按显示精度舍入。

##### 1. 删除依赖拦截

- **通过依据**　尝试删除工件 `part-wp` 时，诊断列出传感器 `prox-a`、`force-jaw` 以及 PLC 转移 `DETECT → CLAMP`、`CLAMP → TRANSFER`。尝试删除左夹爪移动副 `conn-jaw-l` 时，诊断包含该运动副、限位传感器 `lim-open` 以及相关步序 `RELEASE`、`DONE`。两次拦截均保持当前设计和撤销、重做状态。[内核验收断言](../native/world/tests/m26_contract.cpp#L775-L787) · [无窗回归入口](../tests/test_stage4_automation_ai.py#L426-L434)
- **本地复测**　内核契约报告 2 次删除拦截。显式解除工件的 2 个传感器和 2 条 PLC 转移条件后，删除成功，撤销恢复解除依赖后的设计，v7 存档可重开。[解除引用与撤销断言](../native/world/tests/m26_contract.cpp#L810-L823)
- **未验证边界**　后续实窗补验覆盖了提示显示、重绑及删除，见本记录第 6 项。附加驱动、负载、弹簧和传动耦合各自单独触发拦截的工况仍未验证。

##### 2. NSC、SMC 静摩擦与动摩擦

**通过依据**　20° 斜坡以 1 ms 步长运行 300 ms。静摩擦系数 0.50、动摩擦系数 0.05 的保持组要求有真实接触、最大位移小于 0.10 mm、末速小于 1 mm/s。静摩擦系数降至 0.20 的两组均起滑，分别将动摩擦系数设为 0.05 和 0.20，核对沿斜面位移及末速相对解析解的误差均在 5% 以内。[斜面摩擦回归](../tests/test_stage2_physics.py#L436-L497)

| 求解器 | 保持组最大位移 / 末速（mm / mm/s） | 动摩擦 0.05 位移 / 末速（mm / m/s） | 动摩擦 0.20 位移 / 末速（mm / m/s） |
| --- | ---: | ---: | ---: |
| NSC `chrono_bb` | 0.000 / 0.000 | 129.011 / 0.862706 | 68.228 / 0.453402 |
| NSC `chrono_psor` | 0.005 / 0.000 | 129.438 / 0.863994 | 68.270 / 0.452958 |
| SMC `chrono_smc` | 0.018 / 0.060 | 129.972 / 0.867378 | 68.020 / 0.453462 |

**未验证边界**　数值稳定性结论限于上述斜坡、材料和时长。SMC 的保持结果允许验收公差内的低速蠕动。其他接触几何、载荷及长期保持均未由此基准验证。[ADR-028](DECISIONS.md#adr-028)

##### 3. NSC、SMC 硬挡块

**通过依据**　15 N 推力驱动滑块撞击间隙为 20 mm 的固定挡块，恢复系数为 0。NSC PSOR 要求发生接触且滑块峰值位置落在 19–21 mm。SMC 在三档请求步长下各运行 150 ms，要求使用更小的内部步长，发生接触，峰值穿透小于 0.20 mm，峰值动能小于 0.34 J，无法解释的能量增长检查通过，并满足最低 X 不小于 −0.10 mm、末帧 X 在 20 ± 0.10 mm、末帧 `|vx|` 小于 5 mm/s。[硬挡块回归](../tests/test_stage2_physics.py#L500-L569)

| 求解器 | 请求 / 内部步长（µs） | 峰值 X（mm） | 最终 X（mm） | 峰值穿透（mm） | 峰值动能（J） |
| --- | ---: | ---: | ---: | ---: | ---: |
| NSC `chrono_psor` | 1000 / — | 20.833 | 20.000 | 0.833 | 0.293 |
| SMC `chrono_smc` | 250 / 4.237 | 20.051 | 20.001 | 0.051 | 0.293 |
| SMC `chrono_smc` | 25 / 4.167 | 20.053 | 20.001 | 0.054 | 0.300 |
| SMC `chrono_smc` | 10 / 3.333 | 20.056 | 20.001 | 0.056 | 0.300 |

**未验证边界**　NSC 硬挡块基准仅覆盖 PSOR，表中的 NSC 穿透和动能是本地观测值。SMC 多步长结果覆盖此撞击工况，其他撞击质量、速度、刚度、几何和一般接触收敛性仍未验证。

##### 4. PLC 搬运工件实际到位

**通过依据**　基准使用 NSC BB，步长 1 ms，运行 550 ms，PLC 扫描周期 2 ms。按末帧工件质心 X 40–65 mm 且 Y 19–21.5 mm 判定到达 B 工位。正常组按 `DETECT → CLAMP → TRANSFER → BRAKE → RELEASE → DONE` 顺序运行。负对照降低摩擦与夹持力，并解除夹持力转移条件以让空滑台完成步序。两组物理试算均返回 `passed`，PLC 均进入 `DONE`，工件到位结果如下。[搬运回归及对照条件](../tests/test_stage4_automation_ai.py#L390-L423)

| 工况 | 夹爪静摩擦系数 | 单侧夹持力配置（N） | 末帧工件质心 X / Y（mm） | 到位结果 |
| --- | ---: | ---: | ---: | --- |
| 正常搬运 | 0.90 | 18 | 50.87578 / 20.00000 | 到达 B 工位 |
| 低摩擦、轻夹持负对照 | 0.01 | 1 | −49.19176 / 20.00000 | 未到位，留在 A 工位附近 |

**未验证边界**　到位是固定夹具的回归条件，负对照同时改变夹持参数和转移条件。本次未覆盖可配置到位目标、Z 向和姿态容差、持续稳定性、SMC 搬运或实体设备。

##### 5. 既有目标判定与候选对照

**通过依据**　隔离试算共用 45° 最小输入转角目标、0.001 mm 关节残差限值及相同的时长和重力条件。推荐仅来自通过目标及物理检查的实算候选。缩短时长和强制速度的补丁均在试算前拒绝。v8 存档重开保留目标和限值，被篡改的目标触发指纹校验失败。搬运夹具另验证关节残差超限返回 `tolerance_exceeded`，要求无法完成的能量检查时返回 `not_checked`。[候选对照与存档回归](../tests/test_stage4_automation_ai.py#L510-L569) · [公差与未检状态回归](../tests/test_stage4_automation_ai.py#L437-L449)

| 本地复测方案 | 有限驱动力矩（N·m） | 实算输入转角（°） | 判定 |
| --- | ---: | ---: | --- |
| 基线 | 0.05 | −16.736 | 动力不足，未达标 |
| 弱驱动候选 | 0.06 | −13.816 | 动力不足，未达标 |
| 强驱动候选 | 0.30 | 60.055 | 目标与物理检查均通过，获推荐 |

**未验证边界**　数值结果来自此单轴有限转矩基准。桌面侧目标编辑和候选应用未做实窗验收，工件到位仍按第 4 项的固定回归条件验收。

##### 6. 2026-12-27 DX12 桌面端实窗补验

使用 `cef26dbdd03e07a2c0b802d4080536955afb393c` 对应工作树的 `Genesis.exe`，在 Windows、NVIDIA GeForce RTX 5060 Ti、Wicked Engine 0.72.156 / DX12 下操作。编辑、正例和负对照分别使用独立 v7 临时夹具。以下数值来自桌面端启动的求解及其实际显示帧。[该工作树对应的 GitHub Actions #11](https://github.com/bliss-fox/Genesis/actions/runs/51969306630)

**删除依赖拦截通过。** 从装配大纲删除 `part-wp`，底部诊断提示先解除或重绑依赖，并显示传感器 `prox-a`、`force-jaw` 和转移 `DETECT → CLAMP`、`CLAMP → TRANSFER`。从连接面板删除 `conn-jaw-l`，诊断显示运动副、传感器 `lim-open` 和关联 PLC 输出。帧日志还核对到 `RELEASE → DONE` 转移、附加驱动和负载。两次拦截后均保持修订 r1、5 个零件、3 个运动副，撤销和重做均不可用。[依赖诊断与帧日志字段](../apps/world_viewer/main.cpp#L554-L585)

**重新绑定并解除引用后删除通过。** 在 `自动化·PLC` 的 JSON 编辑器中，将 `prox-a` 的目标改绑到 `part-shuttle`、`force-jaw` 的接触对端改绑到 `part-jaw-r`、`lim-open` 改绑到 `conn-jaw-r`，同时移除指向 `conn-jaw-l` 的 PLC 输出、附加驱动和负载。提交配置后修订变为 r2。再次删除工件和运动副，依次产生 r3、r4，最终为 4 个零件和 2 个运动副。通过 UI 保存后，检查 v7 文件确认三个新绑定均已保留，并确认生效设计中已移除相应对象及旧运动副引用。此项验收配置编辑和删除事务，重绑后夹具的工艺行为未试算。[配置编辑器](../apps/world_viewer/ui_stage4.cpp#L460-L493)

**PLC 搬运正负对照通过。** 两个独立夹具分别点击 `运行 (F5)`，界面均显示 `completed`、`passed`、`PLC: DONE`，并回放到 550 ms，各有 551 个样本。读取 `run-1.json` 末帧工件质心，与 `events.jsonl` 中回放完成帧的 `assembly_bodies` 对照，两组的三轴坐标差均为 0 mm。沿用第 4 项的 X/Y 到位窗口。[求解报告输出](../apps/world_viewer/trial.hpp#L148-L192) · [显示帧质心记录](../apps/world_viewer/main.cpp#L603-L609)

| 实窗工况 | 滑台最终 X（mm） | 工件最终 X / Y（mm） | 到位判定 |
| --- | ---: | ---: | --- |
| 正常搬运 | 50.88016 | 50.87578 / 20.00000 | 到达 B 工位 |
| 低摩擦、轻夹持负对照 | 48.97143 | −49.19176 / 20.00000 | 未到位，留在 A 工位附近 |

**PLC 转移箭头修复复验通过。** 首次实窗验收发现部分转移箭头显示为 `?`。本机中文字体包含 `→`，原 ImGui 中文字形范围漏收了它。补入 U+2192 后重建客户端，再用原 v7 夹具执行两次删除拦截。实窗正确显示 `DETECT → CLAMP`、`CLAMP → TRANSFER` 和 `RELEASE → DONE`，传感器、运动副和 PLC 依赖仍列在诊断中。帧日志确认两次拒绝均保持 r1、5 个零件、3 个运动副，未提交编辑。本地内核与桌面端构建、环境自检和 197 项全量回归通过，回归用时 67.95 s。[DX12 字形配置](../apps/world_viewer/imgui_backend.cpp#L72-L86)

**剩余边界**　属性检视器的位姿仍显示设计值，实际到位由末帧求解报告及显示帧坐标交叉核对。此处实窗验收覆盖本机单一显卡及上述夹具和操作路径。其他 GPU、实窗独立拦截组合、重绑后再运行的工艺行为，以及第 4 项列出的工件姿态、持续稳定性和实体设备仍未验收。中文字体回退与 150% 缩放复验见第 7、8 项。

##### 7. 2026-12-28 DX12 中文字体回退复验

**通过依据**　以 `9d1665aa482ead26f145e029796faecf488de69d` 为修复基线，在 Windows 和 NVIDIA GeForce RTX 5060 Ti 上重建并打开第 6 项的 v7 搬运夹具。启动时使用 `--test-no-system-cjk-font` 和 `--out`，模拟候选系统中文字体全部缺失。DX12 日志的 `ready.font_source` 为 `bundled_cjk`。正常启动的对照记录为 `system_cjk`，工件删除提示同样可读。[ADR-029](DECISIONS.md#adr-029)

**实窗结果**　随包字体下，删除 `part-wp` 和 `conn-jaw-l` 均被拦截。底部诊断的中文提示、传感器和运动副编号、PLC 步序以及 `DETECT → CLAMP`、`CLAMP → TRANSFER`、`RELEASE → DONE` 均可读。两次操作后仍为 r1、5 个零件、3 个运动副，撤销和重做状态保持不变。

**构建与未验证边界**　本地环境自检、内核与桌面端构建通过，全量无窗回归 197 项通过，用时 58.18 s。桌面包中的原版 OTF 和 OFL 许可证均通过 SHA-256 核对。缺失路径通过单次启动模拟，实际卸载系统字体及其他 GPU 未纳入实窗验收。150% 缩放下的两条字体路径见第 8 项。

##### 8. 2026-12-28 DX12 高 DPI 实窗复验

**环境与取证**　以 `e0953fca0d3980cbe6f6c962e615fc1d21d77df1` 为验收基线，在 Windows 和 NVIDIA GeForce RTX 5060 Ti 上沿用第 6 项的 v7 搬运夹具。沿用当前 Windows 显示缩放，两个独立进程的 DX12 帧日志均为 **144 DPI（150%）**，默认客户端区为 **1560 × 975 物理像素**。正常启动记录 `system_cjk`，跳过系统字体查找的对照启动记录 `bundled_cjk`。[验收基线 CI](https://github.com/bliss-fox/Genesis/actions/runs/52205711918) · [帧日志字段](../apps/world_viewer/main.cpp#L552-L585)

| 字体来源 | 工件删除提示 | 左夹爪运动副删除提示 |
| --- | --- | --- |
| Windows 系统中文字体 | 5 行首屏完整可读，包含 `DETECT → CLAMP`、`CLAMP → TRANSFER` | 12 行可通过纵向滚动读全，首屏未容纳尾部，滚动后 `RELEASE → DONE`、附加驱动和负载可读 |
| 随包 Noto Sans CJK SC | 5 行首屏完整可读，上述两处箭头清晰 | 同样需要纵向滚动，12 行可读全，尾部箭头和附加依赖均清晰 |

**验收结果**　两条字体路径共触发 4 次拦截，均保持 r1、5 个零件、3 个运动副，以及原有撤销、重做状态。诊断文字及箭头在各行进入可视区后未见遮挡或横向截断。运动副长提示在默认布局下需要滚动。此次发现侧栏连接副长标签有右侧截断，修复及窄窗口复验见第 9 项。

**本地回归**　内核与桌面端构建、环境自检均通过。全量无窗回归 197 项通过，用时 53.72 s。

**剩余边界**　本次验证单一显卡和 150% 缩放下的默认窗口布局。更小窗口、其他缩放档位、跨屏或运行中切换 DPI、比夹具更长的自定义名称，以及实际卸载系统字体均未纳入实窗验收。

##### 9. 2026-12-28 DX12 窄窗口运动副长标签复验

**环境与取证**　以 `f55e2c134a9d9c31ae1fa66781f94822a25a7994` 为修复前基线，在 Windows 和 NVIDIA GeForce RTX 5060 Ti 上重建客户端。v7 搬运夹具的左夹爪运动副和滑台端点采用 32、37 字符的中英混合无空格编号，并保留原依赖关系。分别以系统中文字体和随包回退字体打开夹具。从默认 **1560 × 975** 缩窄到 **938 × 975 物理像素** 后完成实窗操作，帧日志均为 **144 DPI（150%）**，字体来源分别为 `system_cjk`、`bundled_cjk`。[修复前 CI](https://github.com/bliss-fox/Genesis/actions/runs/52208278353)

**标签验收通过。** 两种字体下，左侧装配大纲和右侧连接副检视器均按栏宽自动换行，显示完整运动副编号、类型和 A/B 端点编号，可读到 `DX12JAWLEND` 和 `TRANSFERBASEEND` 后缀。点击换行后的标签行可选中同一个运动副，两侧选中状态一致。[运动副行绘制](../apps/world_viewer/ui_workspace.cpp#L52-L72)

**诊断验收通过。** 两种字体各尝试删除工件及长编号运动副，共 4 次均被拦截。诊断在窄窗内自动换行，纵向滚动可读到中文提示、长编号、传感器和附加驱动/负载，以及 `DETECT → CLAMP`、`CLAMP → TRANSFER`、`RELEASE → DONE`。部分转移的目标步序另起一行，箭头仍可辨认。帧日志确认始终为 r1、5 个零件和 3 个运动副，未提交编辑。[删除诊断绘制](../apps/world_viewer/ui_plots.cpp#L129-L133)

**本地回归与剩余边界**　内核与桌面端构建、环境自检均通过，全量无窗回归 197 项通过，用时 58.02 s。修复范围覆盖两侧运动副列表及错误诊断。零件大纲的长零件名称、3D 视口标注和其他窄栏标题仍可能截断。其他显卡、缩放档位、运行中 DPI 切换及更长名称仍未验收。
