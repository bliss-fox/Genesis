# Genesis M2.6 · 动力与负载（已独立通过）

Windows x64 原生 DX12 客户端的 [M2.6 动力与负载](../../docs/reviews/M2.6.md) 已按 [ADR-021](../../docs/DECISIONS.md#adr-021) 与[冻结工单](../../docs/M2_6.md)独立通过。当前进入 [M3 首台机械](../../docs/GENESIS_ROADMAP.md#m3)，本人现场操作待验。关闭 AI（`--assist off`）后可自行选轴、设置有限转矩和阻尼、控制试动并观察角度、转速、实际转矩、功率与能量收支。保存为 `genesis.work` v4 后可离线重开继续修改，也可打开 v1–v3。

<a id="m26"></a>

## M2.6：有限转矩输入、阻尼负载、实时遥测与回放控制

```powershell
Set-Location -LiteralPath 'E:\Genesis'
& '.\build\world_viewer\Genesis.exe' --assist off
```

1. **配置输入轴动力与输出轴阻尼负载（`T`）**：
   - 在已建立有效旋转副（`J`）且已设机架（`M`）的多零件机构中，按 **`T`** 或点击左侧 **「动力与负载 T」** 打开右侧动力与负载配置面板（草稿态，按 **`Esc`** 取消零污染原作品）；
   - **输入动力（有限转矩）**：启用后循环选择任意有效旋转副（支持与负载同轴或异轴），点击输入非负有限转矩（`N·m`），选择方向（`+1 CCW` / `-1 CW`），切换通能/断能对照开关，并可按需开启定时断能并输入 `cutoff_time_s`（`s`）；
   - **输出负载（可调粘性阻尼）**：启用后循环选择任意有效旋转副，点击输入非负有限粘性阻尼系数（`N·m·s/rad`）并可切换加载/旁路对照；
   - 按 **`Enter`** 或点 **「确认」** 以单笔原子历史提交（不重建 OCCT 几何），视口自动在驱动/负载旋转副上绘制彩色双环与 `[输入]` / `[断能]` / `[负载]` / `[旁路]` / `[输入+负载]` 徽标；按 **`Z` / `Y`** 可一次完整撤销或重做。
2. **启停、暂停、停止、复位与实时遥测（`F5` / `F6` / `F7` / `F9` / `Space`）**：
   - 按 **`F5`** 或点底部 **「启动 F5」** 启动后台 Chrono 固定步长隐式 HHT 多体求解，右侧遥测卡片实时显示输入/输出轴转角 `θ`、转速 `ω (rad/s)` 与 `rpm`、实际转矩 `τ (N·m)`、瞬时输入功率 `Pin (W)`、负载吸收功率 `Pload (W)`、累计功 `Win` / `Wload (J)`、动能 `T`、势能 `U` 与能量收支残差 `RE`；
   - 按 **`F6`** 暂停或继续回放（暂停不修改后台 Chrono 物理步进），按 **`F7`** 停止运行，按 **`F9`** 复位至精确 `t = 0` 初态；同时保留 M2.5 按住 **`Space`** 试动、松开复位；
   - 顶栏严格分列七态评估结论：**通过** / **动力不足** / **目标未达** / **超差** / **求解失败** / **未检** / **已取消**；复位后按 `T` 修改转矩、方向、断能或阻尼，即可从完全相同初态重新求解进行因果对照；设计发生任意变更立即撤权旧试算。
3. **保存、退出与离线重开（`genesis.work` v4，兼容 v1/v2/v3）**：
   - 按 **`Ctrl+S` / `Ctrl+Shift+S`** 原子保存：含动力或负载时自动写出 `format_version: 4`（`units` 显式声明 `torque: "N*m"`、`damping: "N*m*s/rad"`、`time: "s"`，四重 SHA-256 指纹保护）；不含动力/负载的作品继续写出 v1/v2/v3；彻底退出后离线重开完整恢复几何、连接与动力/负载参数，重新分配 `session_id` 且旧试算授权清零。
4. **当前限制与独立复核入口**：
   - 仅限平面 XY 刚体（`g_z = 0`）、理想 `±Z` 旋转副/固定连接、恒定转矩（含可选定时断能）与线性粘性阻尼；**不含**接触碰撞、干摩擦（M3.1）、柔性体或电机特性曲线；严禁预设机构脚本或强制输出角度/转速。
   - 无窗口独立数值、能量收支与反例复核：
     - `.\.venv\Scripts\python.exe -B scripts\recheck_m26.py`
     - `.\.venv\Scripts\python.exe -B -m pytest tests/test_m26_headless.py -p no:cacheprovider -v`
   - 核验单个 v1/v2/v3/v4 存档：
     - `.\.venv\Scripts\python.exe -B scripts\recheck_m26.py --inspect-archive "<路径>.genesis.json"`
   - 实窗复核（`tests/test_m26_window.py`）默认由 `GENESIS_WINDOW=1` 门控，须另获当次桌面授权后运行。

---

<a id="m25"></a>

## M2.5：自由连接（固定连接 / 理想旋转副）与重力多体试动

对应 [ADR-020](../../docs/DECISIONS.md#adr-020) 与 [docs/M2_5.md](../../docs/M2_5.md)，关闭 AI（`--assist off`）即可全程手工完成。

```powershell
Set-Location -LiteralPath 'E:\Genesis'
& '.\build\world_viewer\Genesis.exe' --assist off
```

1. **从空台造多件并指定机架**：
   - 在空白试验台绘制第一件（`part-01`）生成实体后，按 **`A`**（或点「添加零件」）继续绘制其余零件（`part-02`、`part-03`…），按 **`M`** 将底板/支架固定为机架。
2. **自由创建、修改、重选与拆除连接（`J`）**：
   - 按 **`J`** 或点击左侧 **「连接管理 (N) J」** 打开右侧自由连接面板，顶部实时显示当前拓扑自由度（`DOF`）、开链/闭环状态及固定/旋转连接计数；
   - 点击 **「+ 新建连接」**，选择连接类型（**`R`** 理想旋转副 / **`X`** 固定连接），自由切换零件 A 与零件 B，通过画面直接点选局部连接点或点击 **「输入 A/B 坐标」** 精确输入零件局部 `(lx, ly)` 毫米坐标；
   - 面板实时显示两点世界重合偏差（mm）。如需由系统平移件 B 对齐连接点，可显式勾选 **「确认时平移件 B 对齐连接点 (`L`)」**（不会移动机架或破坏既有连接）；按 **`Enter`** 一次原子提交，按 **`Esc`** 取消零污染原作品；
   - 在列表中选中任意连接后，可点 **「修改 / 重选」** 修改类型、目标件或重选局部锚点，或点 **「拆除连接」** 删除该连接（已用连接 ID `conn-01, conn-02…` 永不复用）；随时按 **`Z` / `Y`** 撤销或重做整组状态。
3. **改形失效保护（P2）**：
   - 选中已连接零件按 **`G`** 改形或移位时，若未破坏几何约束则自动保留连接；若锚点落出轮廓、世界不再重合或固定相对转角被破坏，确认后受影响连接将显式标记为 **「已失效」**（视口红虚线警示并阻断试动），绝不静默错绑；按 `J` 重选/拆除或按 `Z` 撤销即可恢复。删除零件时同步拆除全部关联连接且无悬空引用，撤销可完整恢复。
4. **重力下真实多体试动（`Space`）**：
   - 当存在有效连接且无失效连接时，按住 **`Space`** 启动后台 Chrono 固定步长隐式 HHT 多体求解，3D 视口与连接标记严格跟随实时求解位姿运动，松开 `Space` 立即复位至初始设计态；0 条连接或存在失效连接时按 `Space` 明确拒绝并报告原因。
5. **保存、退出与离线重开（`genesis.work` v3，兼容 v1/v2）**：
   - 按 **`Ctrl+S` / `Ctrl+Shift+S`** 原子保存（含连接或连接发号历史写出 `format_version: 3`，含 `issued_connection_ids` 与 SHA-256 指纹；无连接多件继续写出 v2，单件继续写出 v1）；彻底退出后离线重开完整恢复零件、连接、局部锚点、位姿与机架，分配新会话且旧试算与旧授权清零，可继续修改并重新求解。
6. **当前限制与独立复核入口**：
   - 仅限平面 XY 刚体（`g_z = 0`）与理想 `±Z` 旋转副/固定连接；**不含**电机有限转矩驱动、阻尼负载与功率核算（M2.6）及接触碰撞/摩擦（M3.1）。
   - 无窗口独立数值与反例复核：`.venv\Scripts\python.exe -B scripts\recheck_m25.py` 及 `.venv\Scripts\python.exe -B -m pytest tests/test_m25_headless.py -p no:cacheprovider -q`
   - 核验单个 v1/v2/v3 存档：`.venv\Scripts\python.exe -B scripts\recheck_m25.py --inspect-archive "<路径>.genesis.json"`
   - 实窗复核需当次桌面授权。[独立签署](../../docs/reviews/M2.5.md)列出本轮定向命令和范围。相关用例见 [test_m25_window.py](../../tests/test_m25_window.py)。

---

<a id="m24"></a>

## M2.4：多零件世界、机架指定与同版装配 BOM

对应 [ADR-019](../../docs/DECISIONS.md#adr-019) 与 [docs/M2_4.md](../../docs/M2_4.md)，关闭 AI（`--assist off`）即可全程手工完成。

```powershell
Set-Location -LiteralPath 'E:\Genesis'
& '.\build\world_viewer\Genesis.exe' --assist off
```

1. **空台创建多个不同零件**：
   - 在空白试验台画完第一件（`part-01`）并生成实体后，点击左侧 **「添加零件 A」** 或按 **`A`**，在保持已有零件可见的同时继续在 XY 平面绘制第二件不同轮廓（含凹多边形）、设定厚度与密度并生成实体（`part-02`），自动进入多零件世界（`assembly`）。
2. **复制、切换选择、独立编辑与摆放**：
   - **选择零件**：在 3D 视口直接点击任意零件，或在右侧 **「装配与同版 BOM」** 面板点击零件行，或按 **`Tab`** 循环切换当前选中零件；
   - **复制零件**：点击 **「复制零件 K」**、按 **`K`** 或 **`Ctrl+D`**，以全新独立稳定 ID（如 `part-03`）复制当前选中零件（默认沿 `+X` 偏移 `30 mm` 便于观察）；修改副本绝不影响原件；
   - **独立编辑与摆放**：选中任意零件后按 **`G`**（或点 **「编辑零件 G」**）进入原位实时预览，仅隐藏当前编辑件、保留其余零件作空间参照；支持改顶点/整体尺寸/边长/厚度/密度/BOM 分类、拖动平移、按 `R` 旋转及 `H` 临时扶住参考点（绝不增加物理关节），按 `Enter` 一次原子提交至历史。
3. **机架指定与删除零件**：
   - **固定为机架**：选中任意零件后按 **`M`**（或点 **「设为机架 M」**）将其固定为机架（视口高亮显示 `[机架 FIXED]` 徽标）；再按 `M` 可取消机架，选中他件按 `M` 可切换机架；
   - **删除与撤销/重做**：按 **`Delete`**（或点 **「删除零件 Del」**）删除选中零件（删除机架件自动清除机架引用，绝不产生悬空引用；已删 ID 永不复用）；随时按 **`Z` / `Y`** 撤销或重做整组状态。
4. **同版装配 BOM 展示与单件入口保护**：
   - 右侧 **「装配与同版 BOM」** 面板（按 **`B`** 展开/收起，由共用布局器 `bom_layout.hpp` 求解）严格绑定当前修订，始终分列 **加工件** 与 **标准件** 两组，保留 **采购总成** / **内部件** 等原类别，无截断逐行显示完整名称、完整编号、计划用量与当前装配实例数并分别汇总种数与件数；缺失信息显式标为 **「待确认」**；演示/示例数据单列单计并完整展示示例逐项明细，绝不混入项目统计；左侧选中件卡片与编辑面板统一按 BOM 映射展示分类；
   - 多零件模式下按 `Space`（单件试摆）、`P`（单件放轴）或 `C`（单件支点比较）会明确拒绝并提示等待 M2.5，严禁静默只计算第一件。
5. **保存、退出与离线重开（兼容 M2.3 v1）**：
   - 按 **`Ctrl+S` / `Ctrl+Shift+S`** 保存整组作品（多件写出 `genesis.work` v2，含 `saved_part_geometry_revisions` 与 `issued_part_ids`，单件保持 `genesis.work` v1，原子替换保护原有效存档）；完全退出后按 **`Ctrl+O`** 或命令行传入文件路径离线重开，OCCT 从零重编译每件实体与网格，保留 `work_id`、各件稳定 ID、历史已发放 ID、逐件几何修订、厚度/密度来源、位姿、机架与 BOM，分配新会话且旧试算与旧授权清零；未保存修改（含已保存作品删除最后一件至空台）在关闭、打开或新建重画时均受 `UnsavedGuard` 弹窗保护，不支持保存空作品时明确提示并保留现场与撤销历史。
6. **独立复核入口**：
   - 无窗口数值与反例复核：`.venv\Scripts\python.exe -B scripts\recheck_m24.py` 及 `.venv\Scripts\python.exe -B -m pytest tests/test_m24_headless.py -p no:cacheprovider -q`
   - 核验单个存档（v1 或 v2）：`.venv\Scripts\python.exe -B scripts\recheck_m24.py --inspect-archive "<路径>.genesis.json"`
   - 实窗复核（须另获当次桌面授权后设 `GENESIS_WINDOW=1`）：`$env:GENESIS_WINDOW='1'; .venv\Scripts\python.exe -B -m pytest tests/test_m24_window.py -p no:cacheprovider -q`

---

<a id="m23"></a>

## M2.3：原位编辑已有零件与离线可编辑存档

对应 [ADR-018](../../docs/DECISIONS.md#adr-018) 与 [docs/M2_3.md](../../docs/M2_3.md)，关闭 AI（`--assist off`）即可全程手工完成。

```powershell
Set-Location -LiteralPath 'E:\Genesis'
& '.\build\world_viewer\Genesis.exe' --assist off
```

1. **进入原位编辑**：创建或打开零件后，点击左侧 **「编辑零件 G」**、点击 3D 零件后点浮动标签 **「编辑零件 G」**，或直接按 **`G`** 进入实时预览编辑（保持 `part.id` 不变，无需删除重画）。
2. **修改轮廓、尺寸、厚度、密度与位姿**：
   - **顶点与尺寸**：在视口直接拖动顶点 `V1..Vn` 改形；使用右侧面板或快捷键：`E` 精确输入顶点局部坐标、`W` 整体尺寸 `W×H`、「改边长」、`+插入` / `-删除` 顶点；
   - **厚度与密度**：按住 `D` 上下拖动鼠标调厚，或点击厚度/密度框精确输入，也可选标明「示例」的参考材料；
   - **平移与旋转**：拖动零件内部平移、按住 `R` 左右拖动旋转，或点击「平移 X/Y」「转角 θ°」「±15° / 0°」精确调整；
   - **临时扶住参考点（非物理关节）**：按 **`H`** 或点击「扶住选中点 / 点选扶住点」临时固定参考点；缩放与旋转锚定该点，绝不新增物理关节，按 `H` 松开；
   - **预览、确认与取消**：连续拖动仅更新预览、不产生多笔正式历史；按 `Enter` 或点击「确认修改」执行 OCCT 重建、直接体积/质心/惯量积分与四阶段原子提交（一次确认 = 一笔历史）；按 `Esc` 取消不污染正式作品；改形后原板面试摆轴若落出轮廓，预览期实时警示，确认后显式剥离并要求按 `P` 重选，撤销（`Z`）可完整恢复。
3. **保存与离线重开**：
   - **保存**：点击左侧 **「保存」**（`Ctrl+S`）或 **「另存为」**（`Ctrl+Shift+S`），默认保存至 `build\world_viewer\works\*.genesis.json`（`genesis.work` v1 格式，采用临时文件 + `FlushFileBuffers` + `ReplaceFileW` 原子替换，失败不损坏原有效文件）；
   - **离线重开**：完全退出后重新启动程序，点击 **「打开作品 / 打开」**（`Ctrl+O`）选择文件，或直接命令行传入路径 `& '.\build\world_viewer\Genesis.exe' '<存档路径>.genesis.json' --assist off`；重开从设计真值经 OCCT 重新编译实体与网格，保留 `work_id`、`part.id`、轮廓、物性、位姿与有效试摆轴，分配全新会话并将旧试算与旧授权清零；重开后的新编辑可正常撤销（`Z`）与重做（`Y`）；
   - **未保存防丢**：存在未保存修改时，关闭窗口、打开其他作品或新建零件均会弹出确认框（保存并继续 `S` / 放弃修改 `D` / 取消 `Esc`）。
4. **独立复核入口**：
   - 无窗口数值与反例复核：`.venv\Scripts\python.exe -B scripts\recheck_m23.py` 及 `.venv\Scripts\python.exe -B -m pytest tests/test_m23_headless.py -p no:cacheprovider -q`
   - 核验单个用户存档：`.venv\Scripts\python.exe -B scripts\recheck_m23.py --inspect-archive "<路径>.genesis.json"`
   - 实窗复核（需另行取得桌面授权后启用 `GENESIS_WINDOW=1`）：`$env:GENESIS_WINDOW='1'; .venv\Scripts\python.exe -B -m pytest tests/test_m23_window.py -p no:cacheprovider -q`

---

<a id="m22"></a>

## 第一次使用：从空白试验台造出第一件零件

1. **直接无参数启动 `Genesis.exe`**（即便移走全部 `*.json` 示例文件也能正常启动）。窗口打开即为空白试验台，水平 XZ 光具台上方呈现清晰的竖直 XY 创作面（`Z = 0`），`-Y` 为重力方向。如需打开旧示例，请显式传入 `Genesis.exe start.json`（标题与顶栏标明「示例」）；传入不存在或损坏的文件会显式报错，绝不静默退回空台。
2. **绘制直边轮廓**：在 XY 创作面上左键逐点落点，或按 `E` 就地输入世界 `X / Y`（mm，支持负号、小数与全角 `１．２`）。`Backspace` 退一笔，`Esc` 取消当前草稿。点击高亮的首点或按 `Enter` 闭合（最后一条闭合边同样校验）。右键旋转、滚轮缩放、`1` 正视、`Home` 复原斜视期间已落点不跳。
3. **设置厚度与材料参数**：闭合后进入轻量 ±Z 对称拉厚预览。按住 `D` 上下拖动鼠标（或在视口按住左键上下拖动）改变总厚度，也可点击厚度/密度框或按 `E` 精确键入。选择明确标有「示例」的参考材料，或输入有限正密度（自动记为「用户输入」）。未确定物性前不可生成实体。
4. **生成正式实体**：点击「生成实体」或按 `Enter`，后台执行 OCCT B-Rep 建形、有效性检查、直接体积/质心/惯量积分与三角化。完成后创作面淡出，左侧面板显示体积、质量、质心、厚度与密度来源；此时无轴，按空格仅提示先放轴。
5. **放置第一根试摆轴并试摆**：点击「放试摆轴」或按 `P`，点击零件正面或背面内部（自动沿厚度法向正交投到中面 `Z = 0`，排除侧壁、凹口与边界），或按 `E` 精确输入后按 `Enter` 确认（固定世界 `+Z` 轴向、不开孔、不改质量）。按住 `Space` 从静止试摆，松开复位；拖动轴移过质心再试，按 `Z` / `Y` 逐次撤销至空台并重做，或按 `N` 重新创作新件。

### M2.2 冻结操作与按键表

| 状态 / 阶段 | 按键 / 操作 | 作用 |
| --- | --- | --- |
| 全局观察 | 右键拖动 / 滚轮 / `1` / `Home` / `F` | 旋转视角 / 缩放 / 正视 / 复原斜视 / 适配当前零件视野 |
| 空台空闲 | 左键点击 XY 面 / `E` / `Z` / `Y` / `Esc` | 落第一点开始画形 / 精确输入第一点 / 撤销 / 重做 / 退出 |
| 绘制轮廓 (`sketch`) | 左键 / `E` / `Backspace` / 点首点或 `Enter` / `Esc` | 落点 / 坐标输入 / 退一笔 / 校验并闭合 / 取消草稿 |
| 厚度物性 (`extrude`) | 按住 `D` 移动 / `E` / 点示例材料 / `Enter` 或「生成实体」 / `Backspace` / `Esc` | ±Z 调厚 / 精确输入厚与密度 / 选示例密度 / OCCT 造件 / 返回改轮廓 / 取消 |
| 无轴实体 (`part_only`) | `P` 或「放试摆轴」 / `N` / `Z` / `Y` / `Space` | 进入放轴 / 重画新件 / 撤销至空台 / 重做 / 提示先放轴（不运行） |
| 放置首轴 (`place_hinge`) | 点正背面内部 / `E` / `Enter` 或「确认放轴」 / `Esc` | 法向投中面预览 / 精确输入 / 提交首轴 / 取消 |
| 有轴实体 (`hinged`) | 按住 `Space` / 拖圆环 / `E` / `Tab` / `F8` / `N` / `Z` / `Y` | 试摆并松开复位 / 移轴（含 M2.1c AI 建议） / 精确改轴 / 采纳可见建议 / 开关 AI / 新建件 / 撤销 / 重做 |
| 任意数字输入框 | `Tab` / `Enter` / `Esc` / `Ctrl+A` / `Backspace` / `Delete` | 切换字段 / 仅确认当前字段组 / 关闭输入框（保留草稿） / 全选 / 删字符；`Space`/`Z`/`Y` 不触发试摆或历史 |

### M2.2 验证与真人记录入口

> **工具状态提示（[ADR-022](../../docs/DECISIONS.md#adr-022)）**：本节及下方 M2.1 历史复核章节中引用的 M2.1c/M2.2 专用脚本（`package_m22.py`、`exercise_m22.py`、`replay_m22_runs.py`、`record_m22_session.py`、`check_m22_*.py`、`exercise_assist.py`、`exercise_visibility.py`、`exercise_keyboard.py`、`exercise_pivot.py`、`exercise_viewer.py`、`check_viewer*.py`、`check_pivot.py`、`recheck_m21c*.py`、`assist_metrics.py`、`record_pivot_session.py`）已从 `HEAD` 退役，共享驱动与捕获已迁入 `tests/harness/`。需要复现历史阶段时按[工具索引](../../docs/VERIFICATION_TOOLS.md)通过 `git archive af4b68a` 取出至系统临时目录运行。

调厚时以上下位移为准。左键取松手位置，D 取最后一次有效移动。按住右键旋转视角时暂停调厚，这时松开左键保留旋转前的厚度。先松开右键则从当前位置继续调厚。调厚净位移回到零时保留原值和输入来源。切到 E 会退回手势前的厚度，Enter 会结清手势并尝试生成一次。失焦、取消、最小化或丢失捕获会撤销当前拖动。建形时失焦会保留可修改的草稿，需要重新确认。失焦或关窗后返回的试摆结果只供查阅。

提交证据的 `design-r*.json` 分开记录实际设计和 `raw_input`。指针的 x/y 为可回读的坐标，附客户区物理像素、相机和工作面。数字框的 typed 保留实际键入的字面，raw 保存规范化数值串，未键入的字段不虚构输入。只有已经放轴的手工移轴可调用原本地模型，Tab 仍要求同一请求的候选已实际呈现。

在 Windows x64、PowerShell 7、CPython 3.12 上使用 NumPy、SciPy、Pillow、`windows-capture==2.0.1`、`av==19.1.0`。录制需 Windows Graphics Capture 与 Media Foundation H.264 编码器。以下命令以仓库根目录为起点。`$py` 为此 Python 的绝对路径，`$client` 指解压的 Genesis 目录，`$kit` 指原验收工具和 20 题所在目录，`$out` 是新候选目录。

```powershell
& $py -B scripts/package_m22.py $out --freeze-client --kit $kit --review $review
Expand-Archive "$out/Genesis-M2.2-x64.zip" "$out/unpacked"
$client = "$out/unpacked/Genesis"
& $py -B scripts/exercise_m22.py "$out/evidence/m22-suite" --viewer-dir $client --cli "$client/world_release.exe" --movie
```

这是定向消息自动化。完整交付还需无窗数值、专项、原始测试记录和交接说明。按候选 RECHECK_HANDOFF.md 执行，最后用 `--pack-evidence --kit $kit --review $review` 封证据，不再冻结客户端。RECHECK.ps1 的 Offline 核对包、程序、题库、事件、历史、几何和原始试摆，Live 额外启动新实窗。第二轮后的门禁包括 `test_m22_authority_window.py`、`test_m22_source_bytes.py`、`test_m22_d05_resources.py`、`test_m22_recorder.py` 和 `test_m22_delivery.py`。测试屏障和故障参数仅供带 `--out` 的开发对照。

#### 第四轮退回后的离线复算与封包输入

两个阶段都要显式指定原 K 和旧验收资源。可从已验的第四轮开发证据包解压到全新短目录。以下 `$evidenceZip` 指该 ZIP 的绝对路径，`$inputs` 须为尚不存在的目录。也可将 `$kit` 指向独立原 K。检出时保留 Git 的 LF 原字节，避免自动换行改变模型头文件和工具锁。制作正式包前按本版 Release 流程准备 `build/world` 和 `build/world_viewer`。

```powershell
if ((Get-FileHash -LiteralPath $evidenceZip).Hash -ne 'a844e884bf11723f6cf96d5e2a75d751090beb72fd2c7be8eb48dd1d236f5638') { throw 'R4 evidence' }
if (Test-Path -LiteralPath $inputs) { throw 'Choose a new input directory' }
Expand-Archive -LiteralPath $evidenceZip -DestinationPath $inputs
$kit = Join-Path $inputs 'tools'
$review = Join-Path $kit 'review'
$env:GENESIS_M22_KIT = $kit
$env:GENESIS_M22_REVIEW = $review
& $py -B -m pytest -p no:cacheprovider tests/test_m22_repair_headless.py -k 'd14_package or d14_recheck_script or d14_pack_evidence'
```

原 K 的 20 题与校核器由 `recheck_m22.KIT` 校验。旧资源由 `package_m22.REVIEW` 按两个脚本和 14 题的完整相对路径及 SHA-256 校验。缺目录、缺件、多件或错版会在冻结或封包前停止。两个交付测试共用本次冻结的真实 ZIP，局部交接目录缺证据包时必须准确报出其文件名。工程测试包只验证封包路径。

用 `& $py -B scripts/replay_m22_runs.py $fresh --client $client --kit $kit --roots $sessions` 检查全新输出目录中的复算账本。输入必须与该客户端配套。对齐建形交付和提交、每笔运行的发布下界、呈现时刻与姿态、松手、撤权、结论和复位。允许发布领先显示和报告包含更多真实主步。查看 `index.json` 的 `complete`、`first_mismatch`、`required`、`verified`、`unverified` 与 `unassigned`。仅有编辑记录可在混合批次中核实，不能代替真实试摆。已完成的历史兼容性复算不能代替本版独立验收。

第三轮 96b358b 已退回。新版本见 ADR-013。鼠标捕获随右键观察、左键调厚或移轴结束而释放，单独按 D 不需要捕获。指定错误文件会进入不可试摆的无效状态。程序以二进制读取完整文档，非法字节诊断可在 error.json 中检查。

开发测试须在已授权、独占且潜在盲测者不在场的桌面串行执行。仓外解压后在新目录用 check_m22_bytes.py 的 --windows 选项复查原始语料，用 check_m22_replay.py 检查重复试摆和撤权反例，用 check_m22_recording.py 审查开发预演与录像变异。完整 pytest 须使用原顺序和全新输出目录。每个捕获会话由独立的 Python 工作进程访问本窗像素，父进程负责判定。GENESIS_WGC_IN_PROCESS=1 只供未隔离故障对照。保留表面时钟与视频的逐帧对应。性能原始事件另存队列年龄、分段耗时和输入时钟。详见同版 RECHECK_HANDOFF.md。

M2.2 保持限定放行，D12、D14 未验。M2.3 另按 [ADR-017](../../docs/DECISIONS.md#adr-017) 和[阶段放行表](../../docs/ARCHITECTURE.md#genesis-release)执行。以下真人流程需未来另行授权，本轮不启动。

独立真人先做陌生题，避免提前展示公开用例。经操作者同意，由独立验收者在冻结后为未参与实现的操作者启动下列零注入记录。材料存入新的私有目录，严禁混入公开证据。录像绑定本次窗口，若无法确认窗口归属或记录有缺口应保留原件并标明。严格校核成功最多表示资料可供审阅，身份、预测和解释仍须另行核实。

```powershell
& $py -B scripts/record_m22_session.py record $private --client $client --assist off --kit $kit --strict
& $py -B scripts/record_m22_session.py audit $private --client $client --kit $kit --strict --out "$private/review-new.json"
```

- 首轮退回修复门禁（[ADR-011](../../docs/DECISIONS.md#adr-011)）：`tests/test_m22_repair_headless.py`（D04/D11/D12/D14）与 `GENESIS_WINDOW=1` 下的 `tests/test_m22_repair_window.py`（D03 调厚回滚与精度保真、D04 文件加载、D05 GPU 暂存与发布前中止不毁重做栈、D06 首轴读数卡防穿透与 Y 保真、D08 建形失焦撤权与关窗迟到隔离、D10 瞬态提示清理及遮挡拒 Tab、凹七边形回归）。测试故障注入参数（`--test-gpu-prep-fail-once`/`-at`、`--test-publish-abort-once`/`-at`、`--test-persist-notice`）均强制绑定 `--out`。

<a id="m22-ai-stage1"></a>

## M2.2-AI 第一阶段：原生窗口手工支点比较与隔离试算

对应 [ADR-016](../../docs/DECISIONS.md#adr-016) 与 [M2_2_AI_STAGE1.md](../../docs/M2_2_AI_STAGE1.md)，关闭 AI（`--assist off`，0 次模型调用）即可完整使用。

1. **启动与自主造件**：运行 `.\build\world_viewer\Genesis.exe --assist off`（记录证据时附加 `--out <新的空目录>`），从空白试验台绘制轮廓、设定厚度与密度生成实体，再按 `P` 放置第一根理想试摆轴 O（空台、无轴件或示例件尝试比较会被显式拒绝并说明原因）。
2. **进入比较模式**：点击左侧「比较支点 C（隔离试算）」按钮或按 `C`，界面锁定当前正式作品（不修改设计、不消耗正式修订、完整保留撤销栈与非空重做栈），自动将试件框选入无遮挡安全视区，并由共用布局求解器 `comparison_layout.hpp` 自适应停靠只读比较面板（宽屏 `1440×900` 停靠右侧紧凑卡片，窄/方屏 `960×900` 停靠底部双栏卡片，支持一键「收起/展开」与 O/A/B 三标签联合防叠压排布；关闭比较时自动复原原机位）。
3. **自由指定候选 A 与 B**：
   - **鼠标选点**：点击「选点 A」/「选点 B」（或按 `A` / `B` / `Tab` 切换）后在三维视口中自由点击落点；比较面板与固定 HUD 区域注册 `Overlay::block` 严格阻断左键选点与右键旋转穿透；
   - **精确输入**：点击对应「坐标」按钮或按 `E` 键入毫米绝对坐标（支持 `Tab` 切换 X/Y、全角数字与小数点、`Enter` 确认候选、`Esc` 退出输入框）；
   - 自动校验 O/A/B 两两不共轴、坐标有限与显示精度；允许合法板外理想轴并显式标注「外置轴 · 试验假设」。
4. **后台串行隔离试算与查看结果**：点击「开始试算」或按 `Enter`（重算按 `R`），立即撤下旧代次结论并在后台串行执行 O → A → B 三组独立 Chrono 物理试算（不阻塞视角旋转与界面渲染，支持单项「取消 A/B」与「取消全部」）。结果表并列展示 O、A、B 的支点坐标、重力矩 `τ_z`、支点惯量 `I_P`、起步角加速度 `α`、起转方向、相对原版是否反向、计算状态与工程校核，下方给出确定性物理原因、运行引用与正式作品只读提示。
5. **输入隔离与安全退出**：比较期间 `Space`、`Z`/`Y` 正式历史、正式移轴与 AI 建议自动锁定，右键旋转、滚轮缩放、`1` 正视、`Home` 复原与 `F` 适配安全视区正常可用；窗口失焦会立即撤销当前比较交互资格；按 `Esc` 或点击「关闭」退出比较（不退出程序），返回原正式作品继续手工移轴、试摆或撤销/重做。运行中关闭窗口会安全停止并回收后台试算线程。
6. **实窗与独立复算入口**：
   - 导出证据位于 `<--out>/comparison/`（含 `sessions/<task-id>/` 与全量历次/当前 `runs/<run-id>/` 及完整 `SHA256SUMS.txt`），可直接交由 `scripts/recheck_m22_ai_stage1.py` 独立复算；
   - 获桌面授权后的实窗自动化验证：`uv run --no-project --with windows-capture==2.0.1 --with pillow --with numpy --with scipy python -B scripts\exercise_m22_ai_stage1.py "<新输出目录>" --viewer .\build\world_viewer\Genesis.exe --cli .\build\world\world_release.exe`（附加 `--targeted-r3` 可定向复验 1440×900 与 960×900 布局、旋转视角可见性、收起/展开、遮挡区不穿透、非空重做栈恢复与 6 笔运行整包复算而不重跑预览性能套件）。

> 下方保留 M2.1c 修正版历史说明与复核记录作为存量回归参考。

---

## Genesis M2.1c 修正版 · 支点拖动与可拒绝的同高建议（历史冻结基线 `1560d69`）

这是单个均质示例件绕理想固定轴自由响应的 Windows x64 客户端。显式传入 `Genesis.exe start.json` 可继续打开该示例；从压缩包运行时先完整解压到可写目录，保留 DLL、`shaders`、`licenses` 和 `start.json` 的相对位置。

- 按住右键旋转视角，滚轮改变相机距离。`1` 正视，`Home` 恢复初始斜视。这两个按键会重新对准当前支点。拖动、提交和撤销都保持机位。
- 悬停查看对象，左键选择实体或转轴，点空处清除。橙色线段表示理想轴，圆点标出有向轴的正端。该标记不表示实体孔或销。
- 按住空格从静止释放。默认输入运行 1 秒，请保持按下直到显示“步进完成”，再松开回到初态。右上角分别显示最近一次的起步与整段评价。提前松开或失焦取消未结束的运行。空闲时 `Esc` 退出。
- 正常启动在程序旁的 `sessions\<会话>` 保存输入、视图、事件和各次原始报告。`--out` 指定新目录，额外记录逐次 Present 并显示鼠标与点击标记。程序不会覆盖非空证据目录。

<a id="assist"></a>

## 试一试同高建议

左键抓住支点圆环，向右拖一段，稍稍向上偏，保持按住并停顿片刻。原位留下点环，手下的实心环和读数始终跟随自由落点。若出现“AI 建议 · 保持原高度”，空心菱形和点线标出另一个位置。原高度指世界 Y，斜视时参考线可能在屏幕上倾斜。

| 想做的事 | 操作 |
| --- | --- |
| 保留斜向落点 | 直接松开左键。可用 Z 撤销，再试一次 |
| 采纳虚影 | 虚影可见时按一次 Tab，再松开左键。只有一次提交。按住空格重新试摆 |
| 改主意 | 继续拖动，让上一条建议失效。Esc 取消整笔 |
| 明确坐标 | E 进入输入，Tab 切换 X 和 Y，Enter 确认。数值输入期间不建议 |
| 关闭或重开 | F8 或点左下角开关。拖动中用 F8 保留手下草稿，关闭立即撤掉虚影 |

无需给出提示词。可选地，在模型模式下拖动时按 F 表达保留自由点的偏好，按 H 表达希望同高。偏好只作用于这次拖动，仍需手动确认。动作过短、反复试探或模型判断更可能自由放置时，可能没有建议。候选重合、与原轴等价或标记无法清楚显示时，不接受隐藏候选。

自由落点读数会在圆环附近换边，给同高菱形、原支点和固定信息保留空间。两点接近时，较大的空心菱形以建议点为中心，实心环仍跟随鼠标。两点投影相差不足 2 个物理像素、标记越界或提示放不下时，菱形与采纳提示一起隐藏。没有提示时 Tab 不提交，直接松手仍使用手下位置。缩放窗口后等新提示实际出现再按 Tab。

### 本地模型与对照

默认 `Genesis.exe --assist model`，CPU 内嵌 `PivotIntent-MLP-4x8x3-v1-0a97a8d3aca3`。不需要服务、密钥、模型下载或 Python。使用 `Genesis.exe --assist off` 从关闭状态启动，或用 `Genesis.exe --assist rule` 比较固定规则。后者标“规则提示”，F8 重新开启仍为规则。开关状态只在本次会话有效。若未得到有效回复，继续手工编辑。

模型读取斜向程度、屏幕位移、手势路径效率和可选偏好。本地 6,144 个合成样本训练，独立种子 1,500 条里 1,451 条分类符合合成标签。其中有 36 次误建议同高、8 次漏掉同高。不能据此推断真人效率。客户端不上传设计、视图或按键。实验日志和保存的输入中有完整的设计数据，请单独保管。

稳定 120 ms 后请求一次，500 ms 未交付则超时。事件 `assist_request` 携带最小上下文、候选与本地身份，`assist_reply` 保留意图、协议原文及耗时，`assist_visible` 记录首次呈现，`assist_invalidate` 记录失效，`commit.source` 记录提交来源。按作品、请求及草稿关联。直接松手仍记作 manual。模型推理耗时、稳定等待及 CPU 输入到 Present 为三个不同指标。

### 验收者入口

仓库中用 `scripts/train_pivot_intent.py --export <新头文件>` 重训，用 `tests/test_pivot_model.py` 将部署结果逐条对照。原生实窗用 `scripts/exercise_assist.py <新目录> --kit <M2.1目录>`，需中文键盘布局和空闲的交互桌面，录像依赖同下方键盘录像命令。用 `scripts/recheck_m21c_assist.py <实窗目录> --out <新JSON>` 独立重算权重和候选归属。用 `scripts/recheck_m21c.py audit <实窗目录> --out <新JSON>` 按各次修订与 CLI 对照。

只在 `--out` 实验模式可另加 `--test-drag`，允许在已抓住的草稿上用 WM_APP+21 输入平面坐标（有符号整数 μm）。精确复现只替代最后一笔有像素量化的鼠标样本，建议、确认、物理仍走实际路径。另有纯像素拖动对照。`--test-assist` 的故障替身标为 test，绝不计入模型成功次数。详见交接资料的 C1–C6 记录。

### 修正版复验

在仓库根目录用 `scripts/exercise_visibility.py <新目录> --kit <M2.1目录>` 执行 V1–V12。拖动中的 `present` 事件记录客户区物理像素。方框依次为左、上、宽、高。用 `draft_px` 和 `free_readout_rect` 核对手下位置与读数，用 `suggestion_px`、`candidate_marker_bounds`、`suggestion_rect` 核对候选、轮廓与提示。未显示提示时后者为空。用 `candidate_visible`、`candidate_acceptable`、`suppression_reason` 和当前请求、草稿、序号、修订判断是否能采纳。

复核新记录时给 `scripts/recheck_m21c_assist.py` 增加 `--layout`。运行 `scripts/assist_metrics.py <C 组目录>` 可从原始事件重算三模式六类任务、故意误采纳对照与连续位置更新频率。自动化速度和失误次数不能代替真人数据。

真人记录必须另开会话。使用 `scripts/record_pivot_session.py record <新目录> --client <解压后的 Genesis 目录>`，不要传测试输入。先选支点，按住空格完成初摆。自然斜拖出同高建议后直接松手，再试摆。按 Z 撤销后重拖，见到提示按 Tab 并松手，第三次试摆后关闭窗口。每次都等“步进完成”再松空格。详见交付证据中的 HUMAN.md。

### M2.1c 初版开发方实测 · fa2ab14

同一窗口只从 start.json 启动。两次斜拖的自由点均为 (120, 18, 0) mm。忽略时起转 +89.27457098 rad/s²，采纳后为 +87.20000000 rad/s²。采纳、重做和手工输入同高点的三次报告仅修订标记不同。正式 C 组 16 窗共有 8 份报告、32,008 个主快照。21 次本机模型输出、7 次规则和 24 次故障替身请求分别统计。实际记录见 build/m21c 的 C1-C6.md 和 RECHECK_HANDOFF.md。

关闭、规则、模型、慢响应、断连各 3 轮，最高 CPU 输入至 Present 的 P95 为 1.931 ms。模型组 483 条预览有 78 条被合并，统计只覆盖单独呈现的更新。未测输入硬件至屏幕延迟。关闭辅助的原 B5 三轮 P95 为 1.698、1.599、1.575 ms。原 A 组、键盘与预检通过。GENESIS_WINDOW=1 下 195 项 pytest、前端类型检查和 32 项测试通过。限本机自动化，真人收益未验，待独立架构复验。

## 在同一窗口复现反向起转

1. 直接打开默认示例。先按住空格跑完一轮，记下左上角的起转读数，再松开。默认输入没有指定起步目标，显示“未请求”。整段评价独立计算。
2. 左键抓住圆环或转轴端点，拖过蓝色质心标记。箭头沿重力方向，虚线连到原支点。保持左键按下，按 `E`，键入 `120`，按 `Tab` 后键入 `15`，按 `Enter` 确认，再松开鼠标。也可直接松开鼠标接受任意落点，或点选转轴后点“编辑”。读数按世界坐标系的绝对毫米值显示，拖动保持原 Z，不吸附。
3. 确认版本升到 R02，评价回到未运行。再次按住空格，观察起转反向。轴向按右手定则取正。支点由质心重力作用线的一侧移到另一侧时，重力对该轴的力矩变号。相机翻到另一侧只改变观察方向。
4. 松键后用 `Z` 撤销、`Y` 重做，或点顶栏按钮。各自重新试摆。`Ctrl+Z` 与 `Ctrl+Y` 同样可用。撤回相同坐标时仍需重新求解。

编辑中 `Esc` 取消并保留窗口。草稿期间空格无效，数值框中的 `1` 只输入数字。输入有误时改正后可再次确认。拖动失焦或丢失鼠标捕获会取消。视线贴近拖动平面时请调整视角。试摆期间不能改轴。移动只是重新定义理想轴，没有打孔、材料切除或接触模拟。

中文键盘布局下可以直接按 `E` 和输入科学计数法，无需切换输入法。全角数字和全角小数点 `．` 会显示为半角。逗号、空白、非有限值、不完整指数和未确认的组合输入都会阻止提交。点击有误的 X 或 Y 重新输入，或用 `Esc` 放弃整次草稿。按住命令键不会反复执行命令。窗口只接受坐标与操作键，不提供拼音候选或通用文本编辑。

## 构建、换件与导出

在仓库根目录的 PowerShell 中执行。构建需要 [M1.1 工具链](../../native/world/README.md)、VS 2022 v143 和 Windows SDK 10.0.26100.0。默认构建先调用 `build_world.ps1`，只改显示端且世界已构建时可用 `-SkipWorld`。无窗口目标不依赖 Wicked、图形设备或 Python。

```powershell
.\scripts\build_viewer.ps1
.\build\world\world_release.exe apps\world_viewer\cases\start.json > build\baseline-start.json
.\build\world_viewer\Genesis.exe
.\build\world_viewer\Genesis.exe apps\world_viewer\cases\tee.json
.\build\world_viewer\Genesis.exe apps\world_viewer\cases\shifted.json --hz 60 --out build\shifted-01
```

[构建脚本](../../scripts/build_viewer.ps1)锁定 Wicked Engine v0.72.156，Git 提交 `accaa68f838f95ec4b381f877cc86fcee9f4b60b`。核对提交和跟踪文件，使用共享 CRT 重建静态引擎库与 OfflineShaderCompiler。在 `build/viewer-deps` 中编译 400 个 HLSL6 着色器。版本、源码树和编译器摘要与新下载的稀疏检出一致。OCCT 7.9.3、Chrono 10.0.0、Eigen 3.4.0 与 nlohmann/json 3.12.0 沿用 [world 构建脚本](../../scripts/build_world.ps1)的归档摘要及源码提交。TKMesh、其余 OCCT 模块和 Chrono 核心动态链接。

运行需要支持 AVX、FMA3、F16C 的 CPU、当前 x64 Visual C++ 运行库、DX12 硬件及驱动、Windows 媒体组件、等线、Consolas 和 Segoe UI Semibold 字体。启动检查运行库、着色器清单和大小、DX12 适配器与 HLSL6。首次构建需网络，运行使用本地文件。这里只验证了开发机。缺依赖时查看启动诊断和 `log.txt`，没有动画兜底。

[输入示例](cases/start.json)与无窗口实验共用字段。窗口只从一个初态启动，不接受非空 `edits`。`--verify-view <旧的 view.json>` 要求外部产物与本次重新编译结果一致，错配时屏蔽实体与试摆。`--hz N` 指定显示目标，`--slow-ms N` 仅延迟活动窗口读取。`--delay-result-ms N` 要求同时指定 `--out`，仅用于迟到测试，延迟到松键至少 N 毫秒后再投递实际结果。

每次有效提交、撤销或重做都保存 `input-N.json` 与 `view-N.json`，N 为设计修订。可把前者交给 `world_release.exe` 独立复算。`run-N.json` 的 N 是运行序号，可能与修订不同。`events.jsonl` 用 `start` 连接二者。`result_revision` 和 `result_generation` 属于原运行，`applied` 说明结果能否用于当前设计。运行结束后历史栈随进程释放。

## 复核方法

测试会短暂将新建窗口置顶。需登录桌面并保持客户区无遮挡。通过 Win32 消息输入按键和鼠标坐标，程序照常完成投影、拾取、步进、显示和报告导出。录屏器只读取可见客户区，由 Windows Media Foundation 编码，不向客户端传图像或位姿。Python 回归使用仓库虚拟环境。截图工具还需要 Pillow，录像命令用 uv 临时加载捕获及编码依赖。

```powershell
$run = "build\check-$(Get-Date -Format yyyyMMdd-HHmmss-fff)"
$keys = "$run\keyboard"
.venv\Scripts\python.exe -B -u scripts\exercise_keyboard.py $keys
uv run --no-project --with av==19.1.0 --with windows-capture==2.0.1 --with pillow --with numpy --with scipy python -B -u scripts\exercise_keyboard.py $keys --only movie
$b = "$run\b"
.venv\Scripts\python.exe -B scripts\exercise_pivot.py $b
uv run --no-project --with av==19.1.0 --with windows-capture==2.0.1 --with pillow --with numpy python -B scripts\exercise_pivot.py $b --movie
.venv\Scripts\python.exe -B scripts\check_pivot.py $b
$root = "$run\a"
.venv\Scripts\python.exe scripts\exercise_viewer.py $root
uv run --no-project --with av==19.1.0 --with windows-capture==2.0.1 --with pillow --with numpy python scripts\exercise_viewer.py $root --movie
$folders = (Get-ChildItem $root -Directory).FullName
.venv\Scripts\python.exe scripts\check_viewer.py @folders
.venv\Scripts\python.exe scripts\check_viewer_pixels.py "$root\picking"
$env:GENESIS_WINDOW = '1'
.venv\Scripts\python.exe -m pytest
Remove-Item Env:\GENESIS_WINDOW
Push-Location apps\desktop
npx tsc --noEmit
npm test
Pop-Location
```

`check_viewer.py` 比较两个运行目录的 world.dll 摘要，并对每份输入重新调用无窗口程序。逐条核对全量 JSON 数值、记录顺序和评价，取消时核对已提交前缀。另验事件代次、帧来源、单调时间、重复帧、跳过数与已显示状态。统计 Hz 使用按下后首次 Present 至首次呈现终点之间的间隔，另列首帧后固定 1 秒的提交计数。`check_viewer_pixels.py` 在指定正视和斜视截图中独立测量支点环标和近侧面右上角。沿正面向外取第一条显著边界，避免把高亮的远侧边缘计作近侧顶点。阈值为 2 个物理像素。

**前台键盘专项**　前两条 Python 驱动命令需要中文布局 `0x0804` 和空闲的交互桌面。若出现等待提示，请激活新开的 Genesis 窗口。驱动仅在启动时等待前台，逐批向本轮进程及窗口发送 `SendInput`，失焦即停止。鼠标操作和专门标注的直接消息对照走 Win32 消息。`session.json` 保存进程、键盘布局及程序摘要，`sent-keys.jsonl` 保存方法、时刻和观察到的字段，`events.jsonl` 保存拒绝、修订和试摆。`--out` 还会记录本窗口的按键和字符，请仅用于实验输入。常规 pytest 不向系统发送键盘输入。

### 变换与所有权

[世界库](../../native/world/include/experiment.hpp)先用同一最终布尔实体积分、再三角化。每个面保留独立节点，应用 OCCT 的位置和反向面，顶点单位为局部 mm。显示在双精度下先消去世界偏移，再转 float。B 将右手世界映射到 Wicked 左手系，保留 X、Y，反射 Z。

```text
B = diag(1, 1, -1)
v_body = B (vertex_local_mm * 0.001 - local_com_m)
t = B (frame.com_m - origin_mm * 0.001)
q_Wicked_xyzw = (-x, -y, z, w)   ←   frame.rotation_wxyz
v_render = t + R(q_Wicked) v_body
```

OCCT 输出外向逆时针三角形。反射后保留索引，按 Wicked 约定用 `(v2-v0) × (v1-v0)` 得到渲染面法向。窗口按实际相机和实体矩阵投影，抖动关闭。浮层按最近一帧的物理像素布局优先命中。其后判断投影轴标记，再将射线逆变换到实体局部系与三角形求交。标尺按支点深度计算。台面与背景放在初始旋转包围球外，换轴或绕到背面时隐藏可能遮挡的布景。材质、灯光和标尺只服务观察。

[ADR-007](../../docs/DECISIONS.md#adr-007)说明运行隔离。`view.json` 包含稳定对象 ID、修订、指纹和几何键，`events.jsonl` 记录会话作品 ID、运行 ID、交互代次与时间，`run-N.json` 保留原始世界报告。`present.time_us` 是已画出的主步，`published` 和 `primary_finished` 在 Present 返回后采样。`done` 表示工作线程连同报告输出已结束。`result_run` 指明终态归属，旧运行可归档，不能写入新视图。单调时钟为主步定速，半步只在后台校核。显示取最新已发布槽位，未显示的中间主步仍保留在原始报告中。

<a id="pivot"></a>

## M2.1b 输入修正 · 2026-12-14

原候选 `353f9f4` 的直接消息测试漏掉了中文布局下的两个实际问题。系统曾将 E 和 3 处理为组合输入，随后旧编辑器丢掉了非 ASCII 字符，导致 `1e309` 被提交为 109。相同过滤也会把 `1，2` 变成 12。命令 E、Z、Y 则可能在分派前被输入法消费。本次只改窗口的按键与字符处理，详见 [ADR-008](../../docs/DECISIONS.md#adr-008)。本地结果待独立架构复验。

| 项目 | 本机实测与证据，位于 `build/m21b-input` |
|---|---|
| P1 输入完整性 | `keyboard/p1-scan-1` 到 `p1-scan-3` 三个独立 PID，布局低位均为 0x0804。逐键呈现 `1 → 1e → 1e3 → 1e30 → 1e309`，Enter 和按钮重复确认均拒绝。拒绝阶段零提交、零试摆。Unicode 与直接字符输入均拒绝全角逗号，全角小数点显示为半角。X、Y 均测。各窗修正后仅一次提交，(111.375, 15) 和 (103.875, 16.625) mm 起转分别为 +62.81916450、+33.71753545 rad/s² |
| P2 快捷键与焦点 | `keyboard/p2-vk`、`keyboard/p2-scan` 各 4 轮试摆。空闲及拖动按 E、编辑中按 1、Space、Z、Y、Esc，确认后松鼠标、撤销重做及 Ctrl 组合均按上下文生效。长按重复命令只消费一次。快速输入 120、110、100 和消息排队的 0 后紧跟确认分别核对 |
| 记录与证据 | `keyboard/movie/operation.mp4` 为一次连续系统按键实录，392 帧，末帧 14132 ms。含纠错、试摆、撤销及重做。`keyboard-audit.log` 核对 6 个实窗、14 份原始报告共 56014 个主步快照，与同版 CLI 逐帧一致。组合未完成与重复字符计数另用 [直接消息测试](../../tests/test_pivot_text.py)，未模拟真人输入法选词 |

**修正版回归**　原生专项 36 项，启用 `GENESIS_WINDOW=1` 的全量 pytest 176 项，前端类型检查和 32 项测试通过。A1–A6 共 20 窗，13 份基准报告逐字节相同，原独立预检门禁 9/9。B1–B5 共 6 窗，15 份报告与 CLI 的 60015 个主快照同刻一致。两次延迟 1516.18 和 1516.61 ms 的结果均未应用。B5 有外部指针更新的采集被原门禁拒绝，保留在 `perf-interrupted` 与 `perf-unexpected*`。将窗口移至宽桌面右侧，等待 8 秒再运行原三轮拖动，每轮各 160 次更新均独立呈现，CPU 消息到 Present 的 P95 分别为 2.220、2.621、2.120 ms。未测输入硬件及屏幕扫描延迟。详见 `audit-b.log` 和 `latency.csv`。

## M2.1b 初版实窗记录 · 2026-12-14

从已独立验收的 `4847649` 开发。[ADR-008](../../docs/DECISIONS.md#adr-008) 说明草稿、历史和试摆边界。`build/m21b-final/evidence` 中每次只打开一次 `start.json`。本轮使用 Win32 消息自动输入，真实 Wicked DX12 客户区录屏。各项数据来自本机运行，尚待独立架构复验。

| 检查 | 结果与原始证据 |
|---|---|
| B1 反向 | `history` 和 `movie` 均从 (60, 15) 移至 (120, 15) mm，起转 −105.02189781 → +87.20000000 rad/s²。撤销、重做、背视重试仍从静止起步。物体身份、网格、质量、初态质心和惯量不变 |
| B2 自由与精确 | `precision` 斜视轴端拖到 (104.38755908452765, 33.60938682026857) mm，独立射线反算偏差 0.000001824 mm。就地输入 (111.375, 15)、(98.625, 18.125)，起转分别 +62.81916450 和 +9.50468720 rad/s²。可给驱动加 `--extra-x` 和 `--extra-y` 换点 |
| B3 原子性 | `gestures` 在 1440 × 900 与 1158 × 764、144 DPI、正视及斜视测标签、偏心轻点、取消、失焦、捕获丢失、离中心重抓与近乎平行拒绝。四组各两次移动、两次撤销。`history` 连续确认后再松鼠标只提交一次 |
| B4 失效 | `delayed` 中两次真实结果分别迟到 1516.65 和 1516.58 ms，改版与撤销回同坐标后均为 `applied=false`。错误文本与数值溢出被拒绝，修正后单次提交。世界库另测非有限值与过期句柄 |
| B5 延迟 | `performance/sent.json` 和 `events.jsonl` 按输入序号匹配首个显示该草稿的 Present。480 次更新，478 个单独呈现，2 个合并，0 个未接收。三轮均满足 P95 ≤50 ms |

Intel Core Ultra 9 285K、RTX 5060 Ti、Windows 11 26200，桌面 2560 × 1440，客户区 1440 × 900，144 DPI，VSync 关闭，目标 60 Hz。计时从 CPU 处理鼠标消息开始。表内时间均为毫秒。

| 轮次 | 发送 / 单独呈现 | 合并 | Present Hz | P50 | P95 | 最大延迟 | 最大帧间隔 |
|---|---|---|---|---|---|---|---|
| 1 | 160 / 159 | 1 | 60.665 | 1.732 | 2.037 | 30.723 | 17.842 |
| 2 | 160 / 159 | 1 | 60.005 | 1.760 | 2.113 | 2.268 | 17.632 |
| 3 | 160 / 160 | 0 | 59.998 | 1.657 | 1.835 | 1.913 | 17.121 |

`movie/operation.mp4` 共 402 帧，末帧采集时间 14227 ms。六个会话中 15 份独立报告共 60015 个主步快照，按 250 μs 全量匹配。检查器只对齐独立 CLI 的三处修订号。`evaluation` 为 `not_checked`，`trajectory` 为 `passed`。主步、半步、能量与收敛规则沿用 M1.1。

**初版构建回归**　双键共用同一次鼠标捕获，转动相机后仍可继续拖动。原标签坐标 (830, 412) 位于当前标签内，点击进入输入，原值确认零提交。极低密度件改轴后真实求解失败，修订 2 保留有效初帧和 SparseQR 诊断。启用 `GENESIS_WINDOW=1` 的 169 项 Python 测试通过，前端类型检查退出 0，32 项前端测试通过。未改 Rust 壳。

**A1–A6 与 P1**　20 个观察窗口、16 次拾取与截图复测通过，最大偏差 0.9374 px。三档各三轮，Present 间隔实测 29.996–30.010、59.859–60.055、144.003–144.143 Hz，移动相机 60.014 Hz，慢读 10.629 Hz。13 份报告逐字节一致，含两轮录像。独立 P1 门禁 9/9，14 组 CLI 输入的退出码与输出字节均与 A 版相同。

交互限单件单轴。未测真人使用体验、鼠标硬件到屏幕的端到端延迟、跨显示器 DPI 切换或其他 GPU。未接入多体、接触、几何编辑、持久化历史或 AI。

<a id="preflight"></a>

## M2.1a 输入预检修正复测 · 2026-12-14

**复验范围**　基线 `e0e54d7` 在主步发布后才检查观测总数，超限时窗口显示完整运动却没有本轮记录。字符串目标也要等到评价才报错。两项检查现已移到建形前的[世界库预检](../../native/world/src/design_parse.cpp)（原位于 `experiment.cpp`，按 [ADR-022](../../docs/DECISIONS.md#adr-022) 拆分）。上限包含初态，计数方法见[无窗口说明](../../native/world/README.md)。本次没有改变渲染、动力学、容差或独立核验脚本。

独立 `gate.py` 在旧版上有 4 项失败，退出码 1。新构建的 9 项全部通过，退出码 0。两种拒绝情形均实测按空格，窗口显示“输入无效”，产生与 CLI 报告相同的 `error.json`，记录为空、两项评价均未完成。没有 `view.json`、`start`、姿态或运行文件。

| 试验参数 | 结果 |
|---|---|
| 1 s，250 μs，999999 Hz | 1000000 个索引逐个核对，4001 个快照和评价完整保留。实窗报告与修正前逐字节相同 |
| 1 s，250 μs，1000000 Hz | 1000001 个索引，CLI 和实窗拒绝，诊断为 `more than 1000000 observations` |
| 字符串目标 `"bad"` | CLI 和实窗拒绝，诊断为 `target_alpha_rad_s2 must be a finite number` |
| 1.0005 s，500 μs | 999500 Hz 产生 1000000 个索引，999501 Hz 超出 1 项。CLI、视图准备入口与实窗均拒绝超限输入 |
| 0.999999 s，999 μs | 1000000 Hz 可用，含初态正好 1000000 个索引 |
| 100000 s，1000000 Hz | CLI 与实窗在总时长乘频率前拦截 100000000001 个索引的请求 |

**实窗回归**　重新构建三个二进制。运行进程的模块表确认 CLI 和窗口均加载各自目录下同一版本的 world.dll。通过 Win32 消息复测 20 个窗口和 25 次求解。证据目录为 `build/m21-final`，旧证据保留在 `build/m21`。上面的复测命令始终使用新目录。仓库内[边界测试](../../tests/test_world_view.py)和[真实窗口测试](../../tests/test_genesis_window.py)不依赖个人验收文件。

| 项 | 结果 | 本轮实测 |
|---|---|---|
| A1 | 通过 | L、T、100 m 平移件与 CLI 全量一致，故意错配的 T 视图被拒绝 |
| A2 | 通过 | 168 DPI，两种尺寸，正视与斜视 16 次命中检查，最大测量偏差 0.9374 px |
| A3 | 通过 | 录像第一轮 149500 μs 画面对应 Present 5405.5798 ms，已发布 599 帧，主求解尚未完成。中途关窗和连续三次取消后第四次完成 |
| A4 | 通过 | 30、60、144 Hz 三档各三轮，实测 29.931–30.002、59.952–60.035、143.945–144.066 Hz，分别跳过 3969、3939、3855 个显示样本。移动相机 59.866 Hz，慢读 10.690 Hz。11 份基准及 2 份录像报告逐字节相同。仅测客户端 Present |
| A5 | 通过 | 正常、错误数值目标 0、零重力、粗步、四种非法输入、极低密度均保持原判。SparseQR 残差失败时保留 0 μs 快照和诊断。扩展边界见上表 |
| A6 | 通过 | `evidence/movie/operation.mp4` 实录 9.101 秒，1440 × 900，271 帧，时间戳递增。同目录保留截图、两轮报告和事件 |

**补充检查**　上表另开 4 个窗口核验长短时长、边界和整数溢出。用 C++ 在内存中传入正负无穷与 NaN，两条入口都拒绝。11 份原有示例输入的全部 CLI 报告与旧版逐字段一致。

**A 组交付记录**　压缩包中 `version.json` 记录完整提交及各文件 SHA-256。解压后可从同一目录运行 `Genesis.exe` 及 `world_release.exe start.json`。119 Hz 显示器未验证 144 Hz 扫描。A 组已通过独立架构复验。标签命中在上述 B 组处理。

## 2026-12-14 首次验收 · e0e54d7

Windows 11 专业版 26200，Intel Core Ultra 9 285K，RTX 5060 Ti，驱动 32.0.16.1074。桌面 3840 × 2160，系统报告 119 Hz。客户区默认 1440 × 900，DPI 168，关闭 VSync。下表路径相对于 `build/m21/evidence`。20 次开窗，25 次启动求解，包括 20 次完成、4 次取消和 1 次数值失败。另有 5 次在输入或版本检查时拦截。

| 项 | 结论 | 可复核证据 |
|---|---|---|
| A1 | 通过 | `movie`、`tee`、`shifted` 使用同版 DLL 对照无窗口。T 板绕 +X，重力沿 −Z，20 ms 共 81 帧。整体平移 (+100 m, −100 m, 0) 的 L 板保留局部运动。`mismatch` 对 L 输入故意提供 T 视图，拒绝显示。原生门禁另测相同 ID 下的异形网格及单顶点篡改 |
| A2 | 通过 | `picking` 正视、斜视各两组，含缩放和 1156 × 756 改尺寸。16 次悬停与点选，分别命中 pin-01、example-01、切口空处和背景。16 张截图估计支点最大偏差 0.0000、偏轴顶点最大偏差 0.9374 物理像素。全部实窗独立数学投影误差小于 0.001 px |
| A3 | 通过 | `movie/middle.png` 第一轮 149500 μs，`wall_ms=5454.5641`，已发布 605 帧，主步尚未结束。`closing` 中途关窗，`restart` 连续取消三次后第四次完成。旧结果到达时当前轮保持独立。无半步、回退、死锁。20 ms 的 T 板不单独作为完成前可见的证据 |
| A4 | 通过，限客户端 Present | 三档各三次，加 `orbit` 与 `slow`，共 11 份报告逐字节相同。无窗口 JSON 逐帧数值零差异。下表给出实测。屏幕 144 Hz 扫描未验 |
| A5 | 通过 | 正常、错误目标、粗步、零重力、四种非法输入和极低密度均符合下表。错误运行未继承成功结论 |
| A6 | 通过 | `movie/operation.mp4` 为 1440 × 900 连续 H.264 实录，约 9.1 秒，271 帧。含选件、选轴、清除、两次试摆、绕看和回位。同目录有 `initial.png`、`middle.png`、`restored.png`、两份报告和按次事件 |

| 显示条件 | 实测 Present 间隔折算 Hz，按轮次 | 帧间隔 P95 毫秒，按轮次 | 每轮跳过的主步 | 每轮在主求解完成前显示的中间帧数 |
|---|---|---|---:|---:|
| 30 Hz | 29.933 / 30.005 / 29.995 | 34.768 / 33.727 / 34.040 | 3969 | 29 |
| 60 Hz | 60.016 / 60.041 / 60.002 | 17.138 / 17.130 / 17.152 | 3939 | 59 |
| 144 Hz | 144.050 / 144.089 / 143.981 | 7.932 / 7.410 / 7.419 | 3855 | 143 |
| 移动相机，目标 60 Hz | 60.000 | 17.788 | 3939 | 59 |
| 读端每帧额外等待 90 ms | 10.674 | 97.653 | 3989 | 10 |

从收到试摆请求到首次提交非零物理时刻的画面，30 Hz 档为 34.861–43.246 ms，60 Hz 为 18.345–26.643 ms，144 Hz 为 8.219–16.915 ms。移动相机为 27.643 ms，慢读为 102.811 ms。起点由程序记录，终点取 Present 返回后的事件，不计键盘硬件和显示器扫描。

单次窗口为 1 秒，包含调度抖动。各档均有实测到达目标的运行，也有略低于目标的运行。以上不能证明持续保底帧率或屏幕端到端延迟。慢读的 10 次中间显示仍对应同样的 4001 个主快照。所有完整基准轮次按 `start → result → release` 返回。CLI 保存物理步序，没有界面事件。对照字段包括质心、wxyz、线速度、轴向及刚体系角速度、时钟、后端、评价与半步校核。窗口报告 SHA-256 为 `cbb8a1d36baaf3fd52b6652a46413aeaa404e2f8767cb136c1239bfdd709d772`。

| 输入 | 起步 | 整段 | 关键读数或诊断 |
|---|---|---|---|
| start / shifted | not_checked | passed | 250 μs，4001 帧，起转约 −105.02189781 rad/s²。原位铰点最大漂移 0.0003454 mm，角误差 0.121055°，相对能量变化 0.144302% |
| tee | not_checked | not_checked | −273.93363011 rad/s² |
| coarse | passed | failed | 1000 μs，保留 1001 帧，角度与能量超限 |
| zero-g | not_checked | incomplete | 全程静止，能量基准不可用 |
| wrong-target | failed | passed | 起步目标为零，主运动与 start 相同 |
| missing-density / wrong-pin / zero-axis / bad-solver | incomplete | incomplete | 分别指出密度、断链、轴向及求解器错误，退出码 1 |
| extreme-density | incomplete | incomplete | SparseQR 残差失败，computation_failed，仅 0 μs 有效 |

**回归**　构建命令及上面的完整回归通过。启用真实窗口的 pytest 143 项通过，TypeScript 类型检查退出码 0，前端 32 项测试通过。Rust 壳未改动。

**首次验收范围**　单示例件，无项目装配或 BOM。未验证跨显示器 DPI 切换、实物材质、接触、STEP 输入、多体、超长运行或其他显卡。试摆与校核彼此独立，所有显示数据只读。支点移动与撤销重做的后续结果见 [B 组实测](#pivot)。

C 组的默认入口按原有 `--only demo/intent/isolation/comparison/performance` 五组顺序使用各自的 Python 进程。Windows Capture 2.0.1 在录像线程退出后调用下个窗口的 `start_free_threaded` 实测出现访问冲突。隔离各组的采集生命周期，仍逐组检查退出码和全部 17 个会话，故障时保留该次记录并停止。所有组均须独占交互桌面。
