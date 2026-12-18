# 物理创造平台与装配工作台 · 架构基线

> [!IMPORTANT]
> **2026-12-14 采纳 [ADR-006](DECISIONS.md#adr-006)。** 新平台从空白世界出发。用户能创造零件、连接未知机构、施加动力、观察成败，再把作品组合成产线和工厂。新机构若只用已有物理规律，应当能通过组合构建，无需开发者编写专用设备脚本。
>
> 本文件是唯一架构和状态基线。[实施方案](WORLD_ENGINE.md)说明接口边界、证据与验收顺序。[决策录](DECISIONS.md)记录取舍和重审条件。继续遵守 [开发契约](../AGENTS.md) 和 [架构门禁](../tests/test_architecture_gates.py)。

---

## 0. 当前真实达成状态矩阵（Reality Status Matrix）

> 每个切片按实际调用和验证证据更新。技术选型、仓库外的独立试验、仓库内的生产调用和实物标定分别记录。

### 0.1 新平台首版基线

**近期最高目标**　按 [ADR-017](DECISIONS.md#adr-017)，优先让创作者亲手造出第一台未经预设、能带载运转的机械。下表区分现有生产能力和[通往 M3 的计划](GENESIS_ROADMAP.md#machine)。

| 职责 | 已采纳的路线 | 当前证据 | 仍需完成 |
| --- | --- | --- | --- |
| 世界内核 | 自研 C++20 库，支持无窗口运行。拥有作品身份、关系、单位、版本、仿真时钟、状态和实验记录 | [M1.1 无窗口入口](../native/world/README.md#m11)与[原生窗口](../native/world/include/experiment.hpp)共用 world.dll。主步用整数 ns。M2.1 (`1560d69`) 已于 2026-12-15 10:10 经独立架构审核按 G1–G10 正式结项冻结（核对 92 份报告、342,008 主步快照、94 次模型复算）。M2.2（ADR-010 / ADR-011）在三类正式状态（`empty`/`part_only`/`hinged`）、严格简单多边形与全状态历史之上，补齐 `parse_strict_json`、`UTF-8` 文本边界与两阶段原子提交。[同版独立判定](M2_2_RELEASE.md)已覆盖输入、实体、历史和迟到隔离。M2.2-AI 第一阶段（[ADR-016](DECISIONS.md#adr-016)）新增无副作用候选移轴 `prepare_pivot_candidate`、基版准入 `check_comparison_base` 与独立串行比较引擎 `world::comparison::ComparisonSession` | 单件单轴。作品身份和历史栈限当前会话。可复算导出的各版输入，尚无跨进程完整历史重开 |
| 试验输入 | [共享预检](../native/world/src/experiment.cpp)在 OCCT 建形和 Chrono 求解前检查观测总数与有限目标值 | [M2.1a 修正](../apps/world_viewer/README.md#preflight)在 `4847649` 通过独立复验。B 版原门禁 9/9。1 秒内含初态的 100 万个索引和 4001 个物理快照完整保留。超限一项及字符串目标在 CLI 与实窗均拒绝，无实体或运行。求解失败仍保留最后有效帧 | 每版最多 100 万个观察索引，主步上限仍为 10 万 |
| 几何 | 动态链接 OCCT。几何、质量特性、碰撞和显示由同版设计派生 | [OCCT 7.9.3](../native/world/src/geometry.cpp) 在局部系拉伸、切除及积分，同一最终实体由 TKMesh 派生按面分离的局部网格。[缩放和平移回归](../tests/test_world_translation.py)用 Fraction 分块复核，[观察门禁](../tests/test_world_view.py)核对体积、绕序、错版拒绝与主轨迹 | 仅均匀密度、单实体。新入口未接 STEP 或碰撞。超过输入浮点分辨率的细节无法恢复 |
| 动力学 | Project Chrono 10.0，首版走 C++ CPU 正向动力学。MuJoCo 4.1 用于同题独立对照 | [单轴起步](../tests/test_world_release.py)和[整段校核](../tests/test_world_trajectory.py)分开。原尺寸 L 板约 1 秒的铰点、半径、转角、机械能、半步收敛在 250、125 μs 达标。1000、16667、50000 μs 首步合格但整段超限。[能量基准](../native/world/README.md#能量基准的分辨界)计入坐标舍入。矩形在原位及 X 平移 ±100 m 时，零偏心在 20 ms 和 1 s 均为 `incomplete`，0.001 mm 偏心在 20 ms 均通过 | 限上述示例、窗口和限值。未标定近退化几何、更长运行、接触、闭环、摩擦或限力驱动。MuJoCo 对照仍属独立试验 |
| 画面与交互 | Wicked Engine 0.72.156，Windows DX12。只读消费试摆状态，在本地预览支点草稿 | [M2.1b 输入修正复测](../apps/world_viewer/README.md#pivot)及 [ADR-008](DECISIONS.md#adr-008)。实测偏心拖动、标签优先、绝对毫米输入、撤销重做、改版与同坐标撤回后的迟到结果隔离。144 DPI 两尺寸 16 次拾取，最大截图偏差 0.9374 px。三轮拖动 CPU 消息到 Present 的 P95 为 2.220、2.621、2.120 ms | M2.1b 修正版在 e6bb1b2 通过独立验收。Win32 自动输入，未测真人体验和屏幕端到端延迟。119 Hz 显示器未验证 144 Hz 扫描。本行限 M2.1b，无多体、接触或大场景动态性能结论 |
| 支点输入 | [窗口内的键盘分派](../apps/world_viewer/main.cpp)隔离命令与坐标，[两字段完整校验](../apps/world_viewer/pivot.cpp)后方可改版 | `353f9f4` 因坐标丢字符和快捷键失效退回。修正后 [前台键盘专项](../scripts/exercise_keyboard.py) 在 0x0804 布局三窗拒绝溢出指数，Unicode 与直接字符保留分隔语义。虚拟键和扫描码均验证 E、Z、Y 与 Ctrl 撤销重做。含录像共 6 窗，14 份原始报告 56014 个主快照与 CLI 同刻一致。另有 [7 个消息用例](../tests/test_pivot_text.py) | 限数值输入，不支持自由文本。组合状态用消息注入复核，未遍历第三方输入法、其他键盘布局或真人硬件。修正版已通过架构复验 |
| 支点意图建议 | [ADR-009](DECISIONS.md#adr-009) 与 [M2.1c 客户端](../apps/world_viewer/README.md#assist)。单轴 XY 手势，本地 4 → 8 → 3 分类器异步选择自由、同高或放弃。世界库校验候选，用户按 Tab 后才进入原历史入口 | M2.1c 修正版（`1560d69`）已于 2026-12-15 10:10 经独立架构审核结项冻结（C1–C6、V1–V12 及真人单次可见忽略与 Tab 采纳均获认可；核对 94 次真实模型回复复算一致）。M2.2 将建议限定在自造件的已有支点拖动上生效，空白落点、闭合、厚度、密度与首次放轴零模型调用，且保留可见忽略与 Tab 采纳。[D10 独立通过](M2_2_RELEASE.md)，同点 4,001 帧一致 | 部署权重 `PivotIntent-MLP-4x8x3-v1-0a97a8d3aca3` 未变。模型仅识别现有支点拖动意图，尚未证明相对规则的真人效率优势 |
| 空白试验台创作 (M2.2) | [ADR-010](DECISIONS.md#adr-010)、[ADR-011](DECISIONS.md#adr-011)、[ADR-012](DECISIONS.md#adr-012)、[ADR-013](DECISIONS.md#adr-013) 与 [M2.2 原生窗口](../apps/world_viewer/README.md#m22)。空台 → 无轴单件 → 有轴试摆。仅竖直 XY 简单直边外轮廓、均质等厚对称拉伸与理想 +Z 轴 | 首轮 `a862402` 5 项通过，D03/04/05/06/08/10/14 失败，D12/13 未验。第二轮 `a556708` 独立通过 D01/02/06/07/09/10/11/13，失败 D03/04/08/14，未验 D05/12。第三轮 `96b358b` 通过 D02/05/06/07/08/09/10，失败 D01/03/04/11/13/14，D12 未验 | [最新冻结版](M2_2_RELEASE.md) D01–D11、D13 通过，D12、D14 未验。ADR-015 仅授权 M2.2-AI。受控资源异常未覆盖真实设备丢失，Present 延迟未包含硬件输入和扫描显示，跨屏 DPI 迁移尚无结论 |
| AI 辅助工程试验 | [ADR-014](DECISIONS.md#adr-014)、[ADR-016](DECISIONS.md#adr-016)、[第一阶段冻结判据](M2_2_AI_STAGE1.md) | 手工比较、不可变候选派生、后台隔离试算及证据复核已完成[第一阶段独立交接](reviews/M2.2-AI-S1.md)。`de5f9a021b81` 已关闭 R4 部分重试来源代次漏检 | 限单件单轴，试算只读。完整 [M2.2-AI 验收](M2_2_AI.md)暂缓，A01–A10 全部未验。真实语义、撤权、确认采纳、正式复算、真人对照和独立复现仍需取证 |
| 首台机械 M3 | [ADR-017](DECISIONS.md#adr-017)、[ADR-018](DECISIONS.md#adr-018) 与 [ADR-019](DECISIONS.md#adr-019) 规定手工主线与独立验收边界 | [M2.3 创作与保护独立通过](reviews/M2.3.md)。[M2.4 多零件世界](M2_4.md)二轮独立复验（`e42f0a75503a`）已通过创作出口、R2、R3、R4 与 R1 正常存取，仅剩 v2 发号记录缺失/删减漏检；现已完成 `issued_part_ids` 必需性与 `integrity.issued_part_ids_fingerprint` 修复、定向自验与原生产物重建（`build\world_viewer\Genesis.exe`），保持待独立复验（实窗自动化须另获当次授权） | 等待 Codex 最终限定复验 M2.4 发号记录完整性 → M2.5 固定连接和旋转副（未启动） → M2.6 有限转矩带载 → M3 亲手创造、改版和重开 |
| 候选可见性 P2-01 | [局部布局](../apps/world_viewer/pivot_layout.hpp)先保自由点，读数和提示避让标记、固定面板和边界。当前请求、草稿、序号与修订对应的布局通过校验并完成 Present 才允许采纳。窗口变化撤销旧资格 | [V1–V12](../scripts/exercise_visibility.py) 10 个窗口，27 次真实回复，13 次可见、14 次安全隐藏。初版 A/B 轮廓采样均为 0 且能提交，修正后为 377/379，保持可见时长按 Tab 再松手仅提交一次。隐藏时 Tab 无提交，直接松手保留自由点 | 实窗 168 DPI，1440×900 与 960×900。另以[离线布局测试](../tests/test_pivot_layout.py)覆盖 4 种分辨率和 6 种 DPI。跨屏与主观可辨识度未由此验证 |
| 体验对照 C6 | [计量](../scripts/assist_metrics.py)先保存预设意图与实际动作，再核对建议、采纳、编辑结果和双向遮挡。另设故意误采纳再撤销的阳性对照 | 关闭、规则、模型各 6 个自动化任务。规则 2 次、模型 1 次误建议均被忽略，主组无误采纳。单独对照正确计入 1 次误采纳 | 数据限本轮脚本。G5 须另以[真人记录](../scripts/record_pivot_session.py)、实际落点复算、画面及本人确认验收。未证明模型优于规则或真人效率提升 |
| 交互延迟 | 60 Hz 目标。按预览序号匹配 CPU 消息至首次 Present，分列窗口与新位置频率、布局计时、推理和稳定等待 | 修正版关闭、规则、模型、慢响应、断连各三轮，最高 P95 依次为 1.556、1.729、1.611、1.775、1.642 ms。每轮独立呈现 121–161 个更新，模型组末次输入至建议可见中位 151.287 ms | 五组各收 483 次，合并 40、35、0、0、0 次。初版前三组分别合并 0、40、78 次。合并项没有独立呈现延迟。最低连续新位置频率 44.907 Hz，保留跟踪。未归因到模型，未测硬件到屏幕延迟 |
| 控制 | 自研传感器、执行器、时间与 I/O 语义，按需接成熟 PLC 运行时 | 未集成 | 先测虚拟控制器，再分别验证软 PLC 和外部 PLC |
| 工厂规模 | 相互传力的物体统一求解，独立工位按耦合关系调度 | 设计阶段 | 扩展工位数，验证工件交接、时钟漂移和计算预算 |

**数据流**　编辑事务 → 版本化设计 → 几何与物理模型 → 控制及动力学步进 → 状态快照与运行记录。Wicked 读取快照，评价器读取记录。验收目标、回放数据和渲染插值不能写回自由物体的运动。

<a id="genesis-release"></a>

#### Genesis 阶段放行

M2.1 已在 `1560d69` 冻结。自 2026-12-18 起按 [ADR-017](DECISIONS.md#adr-017) 和[开发规划](GENESIS_ROADMAP.md)执行。M2.2-AI-S1 是已经立项的手工比较第一阶段。末行 M2.2-AI 的前置只约束恢复后续工作与完整签署，不追溯变更首次立项。

| 阶段 | 前置阶段 | 状态 | 独立放行记录 |
| --- | --- | --- | --- |
| M2.2 | M2.1 | 限定放行 | — |
| M2.2-AI-S1 | M2.2 | 通过 | [de5f9a021b816b3cd464a8d680b41bfcfe6788dc](reviews/M2.2-AI-S1.md) |
| M2.3 | M2.2-AI-S1 | 通过 | [b5665e30df15ab1bfe3ee6cb48cb7d9984959be4](reviews/M2.3.md) |
| M2.4 | M2.3 | 待独立验收 | — |
| M2.5 | M2.4 | 未启动 | — |
| M2.6 | M2.5 | 未启动 | — |
| M3 | M2.6 | 未启动 | — |
| M2.2-AI | M3 | 暂缓 | — |

**当前阶段为 [M2.4 多零件世界](GENESIS_ROADMAP.md#m24)（待独立验收）。** 2026-12-18 依据 [ADR-017](DECISIONS.md#adr-017)、[ADR-018](DECISIONS.md#adr-018)、[ADR-019](DECISIONS.md#adr-019) 和 [M2.4 冻结判据](M2_4.md)，二轮独立复验（`e42f0a75503a`，`build/verification/e42f0a75503a/M2.4/independent-review/REPORT.md`）确认创作出口及 R2、R3、R4、R1 正常存取全部通过，仅退回 v2 `issued_part_ids` 缺失/删减完整性漏检（P1、P3）。现已完成 v2 `issued_part_ids` 必需性与 `integrity.issued_part_ids_fingerprint` SHA-256 校验（禁止缺失或删减已删最高号时静默回退，保持 M2.3 v1 兼容且坏档拒绝零破坏原作与撤销/重做历史）、原生产物重建及无窗口定向自验，继续保持 M2.4「待独立验收」、M2.5「未启动」，等待 Codex 最终限定复验（实窗自动化须另获当次授权）。完整 A01–A10 未验，M3 通过后恢复。[M2.2 冻结版](M2_2_RELEASE.md) `3a49f6a0f542` 的 D01–D11、D13 通过，D12、D14 未验。[ADR-015](DECISIONS.md#adr-015) 只授权原 AI 验证，不补测、不清理。

- `build/verification/b7ddc53e85f2/M2.2-AI/independent-07226d2/REPORT.md` 保留出口一、二的原结论。修复开发自验见 `build/verification/596fb5027878/M2.2-AI/Stage1-Repair/`。
- `build/verification/596fb5027878/M2.2-AI/independent-review/REPORT.md` 确认 R1 工程评价、R2 撤权与超时、R3 两种实窗布局通过。R4 原 3/6/7 笔与 E1–E3 已核对，当时仍误收改写来源代次的副本。
- `build/verification/de5f9a021b81/M2.2-AI/independent-review/REPORT.md` 记录 [R4 三项对照](GENESIS_ROADMAP.md#handoff)。七笔正本通过，原副本因错误来源代次被拒，旧格式可还原沿用关系。

**更新规则**　常规状态为“未启动、开发中、待独立验收、退回、通过”。“限定放行”只适用 M2.2，“暂缓”只适用完整 AI 验收。除 ADR-015 允许的第一阶段外，开工须有表中直接前置的独立通过记录。可操作版本尽早交给本人体验，开发自验、体验反馈、AI-01 连通和文档检查均不能代签。未通过的记录栏填“—”。

**独立摘要**　签署后用冻结源码完整 40 位提交号作链接文字，目标为 `reviews/<阶段>.md`。首行写 `# <阶段> 独立通过 · <完整提交号>`，注明产物和证据摘要、复现入口、签署人和日期。使用表头 `| 编号 | 结论 | 证据 |` 和分隔行 `| --- | --- | --- |`，每个编号一行，列“通过”和可核查证据。沿用项注明受测版本及适用理由，保留原判。[门禁](../tests/test_architecture_gates.py)核对结构和逐项声明，独立验收者判断证据是否真实充分。

| 适用范围 | 必备编号 | 签署边界 |
| --- | --- | --- |
| M2.2 | D01–D14 | 原同版全项要求不变 |
| M2.2-AI-S1 | 出口一、出口二、R1、R2、R3、R4 | R1–R4 对应出口三至六。只签手工比较与隔离 |
| M2.3 至 M2.6 各阶段 | 创作、保护 | 对应[该阶段](GENESIS_ROADMAP.md#machine)的可操作结果和直接反例，同一交付内核对 |
| M3 | 亲手创造、带载运行、因果对照、重开再改 | 本人操作和物理复算分别留证，缺一不可 |
| M2.2-AI | A01–A10 | 恢复后按原规程完成工程回归和全部独立验收 |

**2026-12-17 · M2.2 独立复验记录**　下列各轮保留当时结论及停点，当前开工依据见上表。

- 第四轮 `f2bf4bb` 退回 D14，其余 13 项未验。第五轮 `06e8103` 确认 E1–E3 收口，因四处时序漏检退回 D14。
- 第六轮用 `d2ab9769cce0` 工具复核 `f2bf4bb3cc1a` 历史客户端。F1–F4 已修。D14 仍漏检末帧已显示而主步未完、正常松手请求停止后仍报运行、旧入口当前运行结算后完成标志回退。完整主步后取消的 N−1 发布下界另有构造反例。未发现真实原件违反这些条件。D01–D11、D13 缺同版整项裁决，D12 关闭辅助的真人陌生题未验。
- 本机只读证据位于 `E:\G6i-2c11ea\` 下的 `REPORT.md`、`RECHECK.md` 及 `Genesis-M2.2-d2ab9769cce0-R6-Independent-Offline.zip`，ZIP 的 SHA-256 为 `1a30812d59c415d4ce50f5ef00e43843145a27649ce2a443747f4e82948a56db`。最终放行须按原 M2.2 规程为同一冻结版本补齐 D01–D14。
- 第七轮 `1db2209` 验证上述三类时序及构造边界已修复。新发现破损会话降级、正延迟松手前结算及结算后显示旧槽，退回 D14。
- 第八轮 `df515ca` 使用 `f2bf4bb` 历史客户端通过第七轮原题。独立复验对四份单字段异常副本实跑十次，九次误收。D14 仍失败。须统一核对启动时有效设计、会话与设计档的样例属性、松手后归档的延迟下界。未发现真实客户端产生这些矛盾。D12 未验，D01–D11 和 D13 仍缺完整同版独立结论。
- 第八轮独立报告与差量索引位于本机 `E:\G8i-49e11ad\REPORT.md` 和 `RECHECK.md`。独立证据包 SHA-256 为 `3c5f2e5bcd6b97ffab2384eacbee54869be9ebe683534580e8095687907ffba3`。后续在主仓继续修复，复用已有证据。
- **A 批次开发收口自验（含第九轮退回协议完整性统一修复）**：第九轮独立复验（`96fe9f4`，本机只读报告 `build/verification/96fe9f4/independent-f39e6145/REPORT.md`，SHA-256 `cf2d9bd1...`）确认 R8-1/2/3、13 次指定入口、协议分流、D13 精简 7 文件依赖预检与离线生成核对全部通过，因 A9-1（同修订 `hinge_outside_part` 矛盾）、A9-2（`design.hinge.part_id` 未解析）、A9-3（`design_fingerprint` 缺失及裸 `KeyError`）、复验工具首差错位及旧 `sample-flag` 断言不兼容退回 A。主仓（受测代码提交 `83192e7`，文档收口 `f38d0bb`，覆盖契约见 [M2_2_AUDIT_CONTRACT.md](M2_2_AUDIT_CONTRACT.md)）一次性建立五层共享协议完整性校验（设计档字段与三类 64-hex 指纹、单零件引用完整性、含预热帧 #1 的逐修订状态绑定与 V/L 跨文件视图核对）、修复 `recheck_m22_targeted.py` 真实差量/精确首差/定向选择/子进程实际模块取证与崩溃落盘，并同步 `check_m22_replay.py` 的 `sample-flag` 结构化判定。
- **第十轮 A 批次独立复验通过（`f38d0bb`，2026-12-17）**：独立验收报告 `build/verification/f38d0bb/independent-10c2f2aa/REPORT.md`（SHA-256 `abd20f60d029f8415d286226e327bb7e85ae021c16551953d82cf0f9a8e06edd`，树 `b11c055bdb73a86f2d926f67ef3e2196c0c17a19`）确认 **A 批次通过，五个约定验收出口全部满足**（核心 12/12 实入口、67 项定向保护回归、工具错位拒绝与失败回执持久化、46+3+4 条实际模块来源核验与 Offline 7 阶段及两项内容先拦负检），第九轮退回项全部关闭。本结论仅限于 A 批次，正式进入 **B 批次（同版候选构建、唯一冻结、开发同版取证与封存）**；M2.2 整体仍维持 `退回`（尚未通过），D12 真人陌生题尚未验收，D14 尚未完成同版独立复现，C 批次、M2.2-AI 与 M2.3 均未启动。

- **B 批次独立通过**　`3a49f6a0f542` 同版冻结，D04 补证随独立附录保留，六个出口满足，交接 C。
- **C 批次独立结论**　12 项通过，2 项未验。D12 第一次见同件移轴与撤销，第二次四件作品方向与本人陈述一致，仍缺一次完整的真人操作与恢复记录。D14 九阶段 Live 和定向实窗技术复现通过，关联 D12 的签署未完成。详见[两次记录及证据索引](M2_2_RELEASE.md)。负责人随后作出的限定放行不改变上述结论。

**2026-12-17 · AI-01 独立分支**　`3b21333` 从 M2.1 演进，范围为模型配置与合成文本探针。开发报告 `E:\Genesis\build\ai-01-fix\AIC1-AIC12_REPORT.md` 仍将真实外部连接 AIC5/G10 和独立架构复核 G11 列为待验。该分支未合入上述主线基点，不能抵扣 M2.2-AI。

### 0.2 现有装配工作台基线

保留 `2fd1712` 的工作台、生产调用及回归测试。下表和第 1–6 节限定在旧工作台范围，部分早期设计设想尚未启用，实际能力以下表和运行证据为准。原有双进程、五类编辑算子和 L0–L4 工作流不限定新平台的创作方式与模块划分。

| 架构层级 | 当前真实实现 | 状态 | 关键缺口 / 演进依据 |
| :--- | :--- | :--- | :--- |
| **桌面工作台交互** | 装配、运动、复核共用三维视口。支持配合预览与确认、建立运动副、行程与动力学回放、干涉对隔离与见证点定位、从导出账单返回检查工具 | `[浏览器联调通过 / 待原生窗口手测]` | 装配树与清单区分项目和示例，场景协议未提供版本 BOM，料号、计划用量及未知类别标记为待确认。视图隔离不改变复核和总装导出范围。仅精确匹配采样帧时联动定位，缺少位姿的子步标明与当前画面不同。 |
| **桌面外壳 & IPC** | Tauri v2 + WebGL2 + 32-bit ID-Buffer（**含 `InstancedMesh` 拾取**）+ **3D 自由拖拽磁吸** + **Win32 原生打开/保存文件框** + **持久 SHM 映射句柄缓存** + **事件推送秒级重连** + **内嵌 Python 3.12 绿色打包脚本与隔离 PATH 自检** | `[已落地 / 待真机窗口手测]` | 已通过隔离 PATH 实测（`PATH=System32` 启动 `0.06 s` + OCCT + C++ SHM）；WebGPU / Binary RPC 延后（ADR-004）；尚待实机拉起 WebView2 窗口手测高频交互 |
| **C++20 `asm_kernel.pyd`** | 已编出 `.pyd`，**生产路径已真实启用 `ShmWriter`（零拷贝 SHM）+ `Eigen 3.4.0`（`has_eigen_support() == True`，L2 QR/SVD 实跑 C++）**；OCCT/Ondsel/Coal/Chrono 保持关闭 | `[已落地核心热路径]` | 按 ADR-001：`build_native.ps1` 自动引导 VS Build Tools 编译 `ShmWriter + Eigen3`；重型库走预编译原生扩展 |
| **L0 事务与修饰栈** | STM 原子回滚（崩溃检查点持久化 Undo 栈）+ 嵌套 `SubAssemblyNode` 装配树 + 非破坏性修饰栈 + STEP 热重载 + 无 TNP 演化 | `[已落地]` | 崩溃重启后 Undo 历史完好可退回 |
| **L1 B-Rep / Port / 算子** | Python `OCP`（原生 OCCT 7.9，显式 `MM` 单位归一）XCAF 读写 + **分缝半圆柱轴线合并与阶梯传动轴去误判 + 真实孔口-端面配对去重 + Ø2.5mm+ 精密定位套识别 + ISO 公差带配合兼容 + 多基准联合对齐 + 自动止口/轴伸避空与通孔背螺母配齐 + 自适应包络过渡板** | `[已落地 / 工业件实测]` | ML 模型延后（ADR-004） |
| **L2 机构运动学** | **C++20 `Eigen3` QR/SVD 秩揭示降阶（`asm_kernel_eigen_cpp`）** + SE(3) 求解器 + **完整约束 CRUD 与 `diagnose_constraints` 冲突定位** | `[已落地 / C++ Eigen 加速]` | 按需按大闭环压测决定是否编入 `OndselSolver`（ADR-001） |
| **L3 干涉与可装性** | 世界 AABB + 嵌套包络预筛 + `python-fcl` BVH（510 件实测 ~166 ms）+ OCCT 窄相精确 `mm³`（显式拦截空场景/缺失 B-Rep/布尔失败）+ **L2 收敛前置强制门禁** + 轴向走廊 + 外部 STEP 螺纹/压配白名单 | `[已落地 / 真值加固]` | 后续按需评估凸分解 CCD |
| **L4-A 单驱动动力学** | MuJoCo 4.1 在给定运动状态下用 `mj_inverse` 求平移力或转矩，配合 OCCT 惯量、NumPy 六维支承平衡和 `Fraction` 电机包络 | `[已落地 / 单自由度]` | 按 ADR-003 维护。尚不支持任意多驱动机构，不能据此认定 ADR-006 的正向动力学已接通 |
| **L4-B 紧配合接触** | **真实 `NVIDIA Newton 1.9`（GPU/CPU 任意 B-Rep 稀疏 SDF + XPBD）** + **高精 Warp BVH 精确三角面 ROI SDF（`64×64×80`）+ Lamé 过盈径向箍紧阻力（零静默削轴径）** + 256–2048 组 GPU 蒙特卡洛 + LAN 卸载 | `[已落地 / 真值加固]` | Windows 统一走 `Newton + Warp`，Drake 延后至 Linux/LAN（ADR-002） |
| **标准交付 & 验真账单** | **XCAF 树状 STEP AP242** + 实例化 OpenUSD + 实例化 Binary glTF 2.0 (`.glb`) + **结构/位姿双指纹失效追踪 + 五态（`not_checked/stale/computation_failed/engineering_failed/passed`）验真账单** | `[已落地 / 真值加固]` | 均已通过真实多零件外部 STEP 实测 |

---

## 1. 现有装配工作台的定位与流程

**装配引擎客户端（Assembly Engine Client）** 是一款面向机械与自动化装备工程的**独立、无业务耦合、本地优先（Local-First）桌面工作台**。它专注于解决传统 CAD（仅有纯代数配合、易报奇异矩阵、无真实物理过程）与游戏/机器人仿真器（仅有三角网格碰撞、丢失微米级公差与精确拓扑特征）之间的工程断层。

### 核心交互与工程闭环
1. **资产非破坏性接入**：导入标准件与加工件 `STEP (AP214/AP242)`，保持外部源文件引用链接，支持外部 CAD 修改后一键**热重载（Hot-Reload）**。
2. **精确特征提取 + AI `Port` 识别**：C++ `OCCT` 确定性提取平面、圆柱孔轴、孔组节距与沉头/螺纹特征；规则与 AI 模型自动打标强类型机械接口（`Port`），在 3D 视口生成磁吸锚点。
3. **3D 视口磁吸快装**：拖拽零件靠近时按 `Port` 类型兼容矩阵自动过滤与磁吸对齐，支持快捷键翻转朝向/步进旋转，毫秒级完成落位。
4. **在位轻量特征编辑（Modifier Stack）**：磁吸落位后，支持一键在对手件（如空白底板/转接板）上**反推打孔并自动实例化配齐紧固件阵列**，或进行避空开槽、引导倒角、厚度推拉微调，所有修改记录为非破坏性修饰栈。
5. **L1–L3 工程可行性核验**：自动完成冗余约束降阶求解、全行程扫掠包络碰撞检查、轴向插装退刀走廊检查及螺纹/过盈工程白名单豁免。
6. **L4 真实物理验真（先 L4-A 后 L4-B）**：
   - **L4-A 整机多体动力学**：基于 `Port` 六维接触刚度解算静不定导轨/轴承真实载荷分配、悬臂重力下垂与电机动态扭矩轨迹 $\tau(t) - \omega(t)$ 包络校核；
   - **L4-B 局部紧配合接触力学**：截取待插装 `Port` 局部感兴趣区域（ROI）生成高精度连续 SDF / 水弹性压力场，注入 L4-A 末端弹性偏差，验证轴孔/卡扣/螺纹插装是否楔死卡阻及峰值插装力 $F_{\max}$。
7. **双向标准交付**：导出包含在位编辑结果的精确 `STEP AP242` 总装/单件、用于下游协同的 `OpenUSD / glTF` 场景，以及结构化工程验真账单（JSON/报告）。

---

## 2. 双进程桌面客户端总体架构

客户端采用 **“轻量原生窗口渲染进程 + 内存级原生计算 Sidecar 进程”** 的双进程物理隔离架构，100% 离线运行于 Windows 本地，同时天然支持将重算力任务透明卸载至局域网算力节点（如本地 GPU 工作站 / DGX 服务器）。

```mermaid
flowchart LR
    subgraph Client["前台窗口进程：装配引擎客户端外壳 (Tauri v2)"]
        UI["React / TypeScript 工程工作台 (装配树 / 修饰栈 / 自由度表 / τ-ω 扭矩曲线)"]
        VP["Three.js (WebGL2 基线 / WebGPU 延后) 120FPS 工业 PBR 视口"]
        Pick["GPU 离屏 ID-Buffer (微秒级拾取精确 B-Rep 面 / 边 / Port)"]
    end

    subgraph Bridge["本地低延迟双通道 IPC"]
        RPC["控制通道 (Local Authenticated HTTP/JSON): 几十字节动作事务指令"]
        SHM["数据通道 (Windows Shared Memory mmap + Seqlock): 零拷贝网格 & 每帧 ~5KB 位姿流"]
    end

    subgraph Kernel["后台计算进程：装配引擎本地内核 (Python 3.12 + C++20 热点扩展)"]
        STM["L0: STM 原子事务状态机 & 非破坏性 Modifier Stack"]
        CPP["C++20 asm_kernel.pyd (nanobind): ShmWriter + Eigen SVD (+ 按需 Ondsel 扩展)"]
        PY["Python 3.12 编排 · OCP (OCCT 7.9) + python-fcl + MuJoCo + OpenUSD + Warp/Newton"]
    end

    UI <--> RPC <--> PY
    VP <--> SHM <--> CPP
    Pick --> VP
    PY <--> STM <--> CPP
```

### 关键桌面工程机制
* **零浏览器捆绑开销**：`Tauri v2` 直接复用 Windows 10/11 原生系统 `WebView2`（底层直通 DirectX 12），空壳体积极小，无 Electron 内存膨胀问题。
* **微秒级精确拓扑拾取**：C++ `OCCT` 离散网格时将 `brep_face_id` 与 `brep_edge_id` 直接编码进顶点缓冲区；前端通过离屏整数/颜色帧缓冲（ID-Buffer）在本地 GPU 1 微秒内拾取精确解析曲面、轴线与圆弧边，零跨进程射线等待。
* **硬件实例化与共享内存流**：同规格紧固件与标准件仅在显存驻留 1 份几何（`InstancedMesh`）；L2 拖动与 L4 物理仿真播放期间绝不重传网格，每帧仅通过共享内存刷新刚体位姿四元数与反力矢量数组。
* **永不闪退丢进度**：外部破面 STEP 引发的极端几何异常被严格隔离在后台计算进程；一旦后台异常退出，前台 UI 保持存活并在 0.2 秒内自动重启内核、回滚恢复至最近一次 `STM` 原子事务快照。

---

## 3. L0–L4 五层微内核详细设计

```mermaid
flowchart TD
    subgraph L0["L0 事务场景图与非破坏性修饰栈"]
        SG["Assembly Scene Graph IR (四重几何缓存 + 外部 STEP 热重载引用)"]
        MOD["非破坏性在位修饰栈 (Modifier Stack) + STM 原子事务回滚"]
    end

    subgraph L1["L1 精确几何、强类型 Port 与在位编辑层"]
        BRep["OCCT 7.9 + XCAF: 精确曲面/质心惯量提取 + TNaming 拓扑追踪"]
        Edit["5 类在位轻量特征算子 (反推孔系 / 避空切槽 / 引导倒角 / 面偏置 / 过渡板原坯)"]
        Port["强类型 Port (Decimal 零误差公差 + 六维刚度矩阵 K_6x6) & AI 语义配对"]
    end

    subgraph L2["L2 虚约束容错机构求解层"]
        SVD["约束图规范化合并 + Eigen QR/SVD 秩揭示雅可比降阶 (消灭奇异矩阵)"]
        MbD["内存级独立 C++ OndselSolver (含丝杠/同步带相位耦合、居中配合与行程硬限位)"]
    end

    subgraph L3["L3 可装性与两级精确干涉引擎"]
        Broad["第一级: Coal (HPP-FCL) BVH 全行程扫掠碰撞 (CCD) & 轴向插装走廊校验"]
        Narrow["第二级: OCCT Extrema/Common 精确干涉体积 (mm³) + 螺纹/压配工程白名单"]
    end

    subgraph L4["L4 双支路真实物理层 (先 L4-A 后 L4-B)"]
        L4A["L4-A 单驱动逆动力学 · MuJoCo + 支承平衡 + 电机扭矩校核"]
        L4B["L4-B 紧配合接触插装: 局部 Port ROI 高精度 SDF + NVIDIA Newton (GPU) / Drake (CPU)"]
    end

    L0 <--> L1 --> L2 --> L3 --> L4A -->|"注入末端弹性偏差 (Δx, Δθ)"| L4B
```

### 3.1 L0：事务场景图 IR、四重几何投影与无 TNP 修饰栈
1. **单零件四重几何按需投影（Multi-Fidelity Geometry Cache）**：
   - `ExactBRep`（`TopoDS_Shape`）：供 L1 精确测量、在位布尔编辑与 L3 窄相精确求交；
   - `VisualPickingMesh`（带拓扑面/边 ID 的受控弦高网格）：供客户端渲染与拾取；
   - `CollisionBVH`（凸分解与包围盒层次树）：供 L3 宽相扫掠与 L4-A 刚体限位碰撞；
   - `LocalPortSDF`（**严禁全局生成**，仅在触发 L4-B 时对目标接触副 `Port ROI` 局部包围盒按需生成微米级 SDF/水弹性场）。
2. **非破坏性修饰栈与外部 STEP 热重载**：
   - 工程存档记录 `SourceAssetRef (STEP 路径 + SHA256)` + `OrderedModifierOps[]`（参数化在位打孔/开槽/倒角指令序列）。外部 CAD 更新原零件 STEP 后，引擎自动重放修饰栈并在几何被破坏时显式告警。
3. **根治拓扑命名难题（TNP）**：
   - 装配约束**只绑定 `Port UUID`，严禁绑定瞬时 `Face Index`**。
   - 在位特征布尔运算在 C++ 内核直接挂接 `OCCT` 的 `BRepAlgoAPI_BooleanOperation::Modified() / Generated()` 演化映射，并叠加几何不变量指纹（局部法向、质心投影、曲率半径），在单次编辑事务内毫秒级完成存量 `Port` 原地继承。

### 3.2 L1：强类型 `Port` 磁吸快装、AI 分工红线与 5 类在位编辑白名单
> [!WARNING]
> **AI 与精确几何分工红线**：所有尺寸数值（孔径、轴径、节圆直径、平面度、深度、惯量）必须 **100% 由 C++ `OCCT` 确定性算法提取并用 `Decimal` 精确对齐公称规格**，严禁大模型猜测或插值任何几何尺寸；AI 模型仅负责对确定性特征集进行**工程语义分类（如区分电机止口法兰与导轨安装面）和装配配对拓扑推荐**。

* **在位轻量特征编辑严格限定 5 类白名单算子**（坚决不做 2D 草图器与自由曲面建模）：
  1. `HolePatternOp`：通孔、沉头孔、螺纹底孔、销钉孔（支持从已磁吸对手件 `Port` 一键反推投影并自动配齐标准螺钉/垫圈/销钉）；
  2. `CutoutSlotOp`：联轴器/电机轴伸避空孔、腰型调节槽、局部干涉让位切除；
  3. `ChamferFilletOp`：孔口与轴端引导倒角（直接服务于 L4-B 紧配合插装导向）、应力释放圆角；
  4. `FaceOffsetOp`：连接板厚度推拉、垫块高度补偿、轴类端面伸缩；
  5. `StockBridgeOp`：在两个待连接 `Port` 之间快速生成标准矩形过渡板/垫片/轴套原坯。
* **`Port` 内建六维物理刚度属性**：每个 `Port` 除了几何基准坐标系与公差带外，携带可选的六维接触刚度与阻尼矩阵 $(\mathbf{K}_{6\times 6}, \mathbf{C}_{6\times 6})$，打通 L2 运动学与 L4-A 静不定动力学。

### 3.3 L2：工业虚约束容错与内存级多体运动学
* **前置约束图降阶器（C++ `Eigen`）**：将零散面/轴配合合并为标准运动副，对闭环与并联支链雅可比矩阵执行 **列主元 QR / SVD 秩揭示分解**——几何公差内自洽的虚约束（如双平行直线导轨四滑块）自动降阶放行；几何矛盾的过约束直接精确定位冲突零件对报错，彻底终结大装配 `Singular Matrix Error`。
* **可选 `OndselSolver` 适配**按 ADR-001 延后。当前工作台运行 L2 约束图、QR/SVD 降阶和 SE(3) 求解。若后续启用，只将适配代码编入 `asm_kernel.pyd`，保留求解器动态链接边界。

### 3.4 L3：两级精确干涉与轴向可装性核验
1. **宽相与连续扫掠（`Coal` / 原 `HPP-FCL`）**：微秒级校验机构在 `0% → 100%` 全行程运动包络中的扫掠碰撞，以及零件沿安装轴向退刀/插入走廊（Insertion Corridor）是否存在物理阻挡。
2. **窄相精确 B-Rep 核验与工程白名单（`OCCT`）**：仅对宽相筛出距离 `< ε` 的候选对调用 `BRepExtrema_DistShapeShape` / `BRepAlgoAPI_Common` 计算精确最小间隙与 `mm³` 级干涉体积；自动对照 `Port` 连接表豁免合法的公称螺纹啮合（如 M6 螺钉与 M6 底孔重叠体积）及设计过盈压配对。

### 3.5 L4：双支路真实物理层（先 L4-A，后 L4-B）
* **L4-A 单驱动逆动力学（ADR-003）**
  - [dynamics_engine.py](../packages/engine/src/assembly_engine/l4a/dynamics_engine.py) 检查驱动类型、自由度和轨迹，结合 OCCT 质量属性和偏心负载调用 [MuJoCo](../packages/engine/src/assembly_engine/l4a/mujoco_multibody.py) 求所需驱动力或转矩。
  - [bushing_solver.py](../packages/engine/src/assembly_engine/l4a/bushing_solver.py) 用 NumPy 计算六维柔性支承平衡。历史名称 `ChLinkBushing` 描述模型含义，当前执行路径未调用 Chrono。新平台将在限力输入下求运动，边界见 [ADR-006](DECISIONS.md#adr-006)。
* **第二阶段无缝接入 — L4-B 局部紧配合接触插装（Windows 本地 `Warp / NVIDIA Newton`，`Drake` 仅作可选 Linux/LAN 节点，见 ADR-002）**：
  - 仅截取目标配合副 `Port ROI`（例如 `30×30×50 mm` 局部轴孔端面区域）按需生成高精度 SDF / 水弹性压力网格（单次插装、蒙特卡洛与 LAN 远程卸载均完整透传 ROI）；
  - 将 L4-A 算出的真实末端下垂偏差 $(\Delta \mathbf{x}, \Delta \boldsymbol{\theta})$ **按目标 `Port` 的真实世界旋转矩阵投影到局部端面坐标系**后注入：本机具备 NVIDIA GPU 时自动走 `Warp / Newton` `cuda:0` 加速，无独显时自动回退至同源 `Warp CPU` 多核求解，输出楔死/卡阻（Jamming）判定、导向倒角自对中轨迹与最大插装阻力 $F_{\max}$。

---

## 4. 现有 `E:\project` 底座资产按需提纯与断舍离清单

> [!NOTE]
> 对现有仓库 [assembly-platform](file:///E:/project/factory_auto_background/assembly-platform) 保持 **100% 只读零改动**；仅按需提纯其中不到 8% 的纯机械与求解核心逻辑，彻底舍弃业务流、工站硬编码与旧版跨进程胶水。

| 处置策略 | 现有模块路径 | 迁入客户端内核后的重构与升级方式 |
| :--- | :--- | :--- |
| **直接提纯升级 (C++)** | [ondsel_symmetry.h](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/native/ondsel_symmetry.h)、[phase_belt.hpp](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/native/phase_belt.hpp)、[phase_screw.hpp](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/native/phase_screw.hpp) | 保留居中配合、角度限位、同步带与丝杠相位耦合算子；废弃原 `stdin/stdout` 文本子进程（[ondsel_native.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/adapters/ondsel_native.py)），用 `nanobind` 编入 `asm_kernel.pyd` 内存直调 |
| **思想复用重写 (C++)** | [rigid_reduction.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/adapters/rigid_reduction.py) | 保留刚体子载体簇合并逻辑，下沉至 C++ 结合 `Eigen` QR/SVD 升级为通用三维雅可比秩揭示虚约束消解器 |
| **直接提纯复用 (Python)** | [interface_types.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/interface_types.py)、[measured_hole_patterns.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/measured_hole_patterns.py)、[standard_fastener_specs.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/standard_fastener_specs.py)、[nominal_thread_geometry.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/adapters/nominal_thread_geometry.py) | 零业务依赖的 `Decimal` 公差解析、孔组节圆匹配、标准紧固件规格表与公称螺纹几何，直接作为 L1 `Port` 兼容矩阵与 L3 螺纹干涉白名单底座，并扩充 $\mathbf{K}_{6\times 6}$ 刚度字段 |
| **按需裁剪接入** | [cad_measurements.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/adapters/cad_measurements.py)、[usd_exchange.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/workers/usd_exchange.py) | 几何测量高频热路径下沉至 C++ `OCCT`；保留 `OpenUSD` 舞台导出与校验协议 |
| **闭环对接 L4-A** | [equipment_motor_curve.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/equipment_motor_curve.py)、[equipment_motor_duty.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/equipment_motor_duty.py)、[equipment_load_calculation.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/equipment_load_calculation.py) | 保留精确物理单位制电机包络校核逻辑，以现有工作台的 MuJoCo 逆动力学结果作为输入。 |
| **彻底舍弃 (不迁入)** | [product_service.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/application/product_service.py)、[canonical_port_reanchor.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/domain/canonical_port_reanchor.py)、[freecad_scheme_envelope.py](file:///E:/project/factory_auto_background/assembly-platform/src/assembly_platform/workers/freecad_scheme_envelope.py) 及全部 `bom_*` / `catalog_*` / `freecad_*` 子进程脚本 | 彻底剥离 BOM/选型业务流、特定非标工站模板、补丁式重锚定逻辑以及因缺少 L4 而手搓的数千行 FreeCAD 模拟脚本 |

---

## 5. 开源许可证合规矩阵与 Windows 绿色客户端打包

### 5.1 闭源商业客户端分发合规性（零 GPLv3 传染）
| 核心外部依赖 | 所属层级 | 开源许可证 | 商业闭源客户端合规方式 |
| :--- | :--- | :--- | :--- |
| `OpenCASCADE (OCCT 7.9)` | L1 / L3 精确 B-Rep 与 XCAF | **LGPL-2.1** | 动态链接（`.dll`），不修改或仅按 LGPL 公开内核补丁，主程序 100% 合法闭源 |
| `OndselSolver` | L2 机构运动学求解 | **LGPL-2.1** | 作为独立动态库链接，无需捆绑 FreeCAD，合法闭源商用 |
| `Eigen` / `nanobind` / `Coal` | L0 / L2 / L3 矩阵、桥接与碰撞 | **MPL-2.0 / BSD** | 宽松许可，可直接静态编入 `asm_kernel.pyd` |
| `MuJoCo 4.1` | L4-A 整机多体动力学（ADR-003） | **Apache-2.0** | 宽松许可，完全允许闭源商用 |
| `NVIDIA Newton 1.9 (Warp)` / `MIT Drake` | L4-B 紧配合接触物理 | **Apache-2.0 / BSD-3** | 宽松许可，完全允许闭源商用 |
| `Tauri v2` + `Three.js` + `React` | 前台桌面客户端外壳与 3D 视口 | **MIT / Apache-2.0** | 宽松许可，零授权费、零商业限制 |

*(排雷备忘：严禁引入 `SolveSpace / libslvs`、`Dune3D` 或 `Qt GPL 模块` 等 GPL-3.0 强传染性代码。)*

### 5.2 Windows 开箱即用打包方案
* **工作台构建与依赖**见 [build_native.ps1](../scripts/build_native.ps1) 和 [pyproject.toml](../pyproject.toml)。现有 Python 包中有 OCP、python-fcl、MuJoCo、Newton、Warp 和 usd-core。独立的 PyChrono 小试不进入该依赖集合。
* **零环境配置安装包**：安装包内嵌独立裁剪版 `Python 3.12` 与所需动态库，与用户电脑系统环境完全隔离；`Warp / Newton` 自带运行时 JIT，**用户无需安装庞大 CUDA Toolkit**（有 NVIDIA 显卡驱动即启用 GPU 加速，轻薄本无独显时自动无感切换至多核 CPU 模式）。打包后必须通过**屏蔽系统 PATH 的隔离环境 `/health` 启动自检**（ADR-005）。

---

## 6. 现有装配工作台交付记录（Slice 0 → Slice 6）

> 每个切片必须遵循：**先写门禁红灯 → 代码实现打绿 → 同步更新 §0 状态矩阵 → 独立小步 Commit**（严禁跨切片大爆炸提交）。

0. **Slice 0 — 防跑偏契约底座（已完成）**
   - 落地 `AGENTS.md`（跨会话红线）、`docs/DECISIONS.md`（ADR-001~005）、修订 `docs/ARCHITECTURE.md` 真实状态矩阵，并建立 `tests/test_architecture_gates.py` 自动化真值与诚实度门禁。
1. **Slice 1 — 工程真值止血与热路径诚实接线（已完成）**
   - 封堵 `verification_bill.py` 未检误报 `PASS` 漏洞并纳入 `l3_corridor`；
   - 修复 `dynamics_engine.py` 旋转副静默误算，恢复 `motor_envelope.py` 精确 `Fraction` 换算；
   - 修复 `workspace.py` L4-A→L4-B 按目标 Port 世界旋转矩阵投影偏差，打通 MC 与 LAN 远程卸载 ROI SDF 透传；
   - 解除 `narrowphase_occt.py` 外部 STEP 螺钉白名单硬编码并自动推导 Port 公差压配，修复 `StockBridgeOp` 负向偏移与 `occt_backend.py` 单面多孔组提取；
   - 生产 `SharedMemoryChannel` 真正接入已编出的 C++ `asm_kernel.ShmWriter`，修正 `scripts/check_env.py` 误报，补齐实例化 `glTF 2.0 (.glb)` 导出；全部 16 条架构门禁与全仓测试打绿。
2. **Slice 2 — 真实多零件工业 STEP（`XCAF`）与特征完备性（已完成）**
   - 接入 OCCT `STEPCAFControl_Reader/Writer` 与 `SceneGraph` 嵌套 `SubAssemblyNode` 装配树（保留名称/颜色/实例复用与自动跳过厂商空基准点），前端 `AssemblyTree` 支持可折叠嵌套子装配树；
   - 修复沉头孔重叠实体布尔翻转 Bug，补齐引导倒角、沉头孔、`fastener-axis` 自动提取与 `promote_topology_to_port` 手动面/边提 Port；
   - 引入真实厂商多零件 STEP 黄金夹具（Festo `EADP-ES-R3-12`），实测压测 36 件两级减速箱与 510 件/11 子装配/96 原型产线总装，并借压测数据将 510 件 FCL 宽相从 `24.25 s` 优化至 `~0.16 s`（150× 加速）。
3. **Slice 3 — 真客户端交互闭环与零配置绿色交付（已完成代码、编译与隔离 PATH 实测；待真机窗口手测）**
   - 落地 `CadViewport.ts` 3D 视口自由拖拽零件靠近实时磁吸预览与松手落位、`IdBufferPicker.ts` `InstancedMesh` 单 Draw Call 紧固件拾取、`dialogs.rs` Win32 原生打开/保存文件框（含 `glTF` 按钮与面/边一键提 Port）；
   - 落地 `shm.rs` 持久 Windows SHM 映射句柄缓存（含 `VirtualQuery` 边界校验与代际淘汰）、`sidecar.rs` 环境变量隔离 + Tauri `"kernel-status"` 即时推送重连、`stm.py` 检查点持久化最近 16 步 Undo 历史；
   - 落地 `scripts/stage_embedded_runtime.py` + `build_native.ps1 -StageEmbeddedRuntime` 裁剪内嵌 Python 3.12 运行时打包，并实测通过 `PATH=System32` 隔离环境启动 + OCCT `load_demo` + C++ `ShmWriter` 自检。
4. **Slice 4 — 重型物理求解器升级与 C++20 `Eigen3` 真接入（已完成）**
   - 重新编译安装 `asm_kernel.cp312-win_amd64.pyd`（`ASM_KERNEL_WITH_EIGEN=ON`，FetchContent 头文件 Eigen 3.4.0），`has_eigen_support() == True`，生产 L2 雅可比降阶实跑 `asm_kernel_eigen_cpp`；同步修复 `build_native.ps1` 与 `check_env.py` 自动探测 VS 2022 Build Tools 工具链；
   - L4-A 接入原生 C++ **`MuJoCo 4.1`**（`l4a/mujoco_multibody.py`，见 ADR-003），同时支持 `prismatic` 直线与 `revolute` 旋转驱动、精确 OCCT 3×3 空间惯量张量、偏心载荷与 `ChLinkBushing` 静不定支反力；
   - L4-B 接入真实 **`NVIDIA Newton 1.9`**（`l4b/newton_contact.py`，实测 RTX 5060 Ti `cuda:0` 稀疏窄带 SDF + XPBD 任意 B-Rep 接触），并将 `l4b/roi_sdf.py` 升级为 `64×64×80` 细网格 + Warp BVH 精确三角面点面距离。
5. **Slice 5 — 工程真值、验真可靠性与求解器诚实度加固（已完成）**
   - 封堵 L2 未收敛/零帧时 L3 扫掠或 L4-A 动力学仍可能给出通过结论的漏洞，显式输出 `l2_all_converged`、`failed_frame_indices` 与结构化 `diagnostics`；
   - 建立 `structural_fingerprint` + `pose_fingerprint` 双层确定性状态指纹与已过期历史归档（`_stale_reports`），确保非 STM 实时位姿拖动（`commit_stm=False` / `drag_kinematics` / `apply_sweep_frame`）、材料密度修改（`update_part_material`）及任意参数变更后自动失效并标记为 `stale`；
   - 验真账单升级至 Schema v3（100% 向后兼容），严格区分 `not_checked`、`stale`、`computation_failed`、`engineering_failed`、`passed` 五态，并核查空场景、断链 `AssemblyMate`、悬空 `KinematicJoint` / `KinematicCoupling`；
   - 补齐 L3 嵌套同心实体包含检测与缺失 B-Rep / OCCT 布尔失败 `evaluation_error` 拦截；移除 L4-B 蒙特卡洛对过大轴径的静默截断，加入真实 Lamé 厚壁圆筒径向箍紧摩擦阻力与严格输入校验；补齐 `/health` `solver_capabilities` 清单与 `check_env.py` `mujoco`/`newton` 体检。
6. **Slice 6 — 真实工业装配与智能装配能力升级（已完成）**
   - 工业 STEP 几何特征升级：锁定 `xstep.cascade.unit=MM` 自动转换厘米/英寸等非毫米 STEP；合并 SolidWorks/NX/Festo 分缝 180° 半圆柱面并严格将 `Port.origin_mm` 投影至数学旋转轴线（消除 $\frac{2R}{\pi}$ 半壳面积质心偏轴）；按真实物理孔口平面、半空间朝向与面外包盒配对 `bolted-plane`（将 Festo `EADP-ES-R3-12` 阶梯面重复孔组从 24 个去重至 3–6 个真实安装面）；开放 Ø2.5 mm+ 精密定位套/销孔识别（识别 Festo `ZBH-5-B` / `ZBH-7-B`）并消除阶梯传动轴（如 `09_two_stage_gearbox.STEP` `shaft_20`）被误判为螺钉的问题；
   - Port 兼容与多基准配合：支持真实 CNC 公差带孔轴（如 Ø14.011 H7 与 Ø13.994 h6 / Ø14.026 p6）及 `pilot-register <-> bearing-bore` 止口定位兼容，输出结构化 `confidence_evidence`；`snap_mate` / `adjust_mate` 支持多基准联合 SE(3) 求解（平面 + 偏心定位销 + 防转销同时收敛，含 $90^\circ/180^\circ/270^\circ$ 鞍点逃逸）；
   - 约束全生命周期与在位装配增强：补齐 `remove_mate`、`diagnose_constraints`、`update_kinematic_joint`、`remove_kinematic_joint`、`remove_coupling`、`remove_interference_whitelist`、`move_subassembly`；`project_holes_and_fasteners` 新增 `auto_clearance_cutout`（自动为穿过配合面的凸出止口/输出轴切出阶梯避空沉孔与通孔）与 `include_nuts`（背面自动配齐垫圈与 ISO 4032 六角螺母并通过 L3 环形螺纹白名单零干涉核验）；`create_stock_bridge` 支持 `auto_envelope` 横向错位双法兰自动包络尺寸推导。
