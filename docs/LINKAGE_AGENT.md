# 把一个问题交给另一个观察者

画好草图之后，先自己猜一猜。把 D 向左、向上各移 20 mm，机器一定摆得更开吗？如果有人只告诉你“增加了 6.56°”，追问观察了多久、用的什么负载。

## 用本机跑一次

在仓库根目录先构建 `scripts/build_world.ps1`。脚本只用 Python 标准库和本机引擎，以下命令无需账号、客户端或模型。示例目录必须是新目录，重复试验请另取名字，省略 `--out` 只打印摘要。

```powershell
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-shift.json --out build\move-d
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-pen.json --out build\watch-pen
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-again.json --input build\watch-pen\study.json --out build\watch-again
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-timing.json
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-relay.json --out build\relay
```

| 问题 | 可以查到什么 |
|---|---|
| [挪支点](../native/world/examples/ask-shift.json) | 只比较同一阻尼、同一时长下的原稿与改稿。1.3 秒低阻尼变化约 +6.56°，高阻尼约 −3.12°。看满 2.6 秒两者都约 +6.56°。这是这一段内的角跨度，无法据此推断稳态。 |
| [找一段近似直线](../native/world/examples/ask-pen.json) | 前 650 ms 提议一支笔，固定通道后检查后续经过。支点向右挪 0.05 mm 会越界。只看首次行程选出的新笔位，在向左挪支点时被两种步长判成不同结果。查看 [逐帧依据](LINKAGE.md#stroke)。 |
| [在旧记录上追问](../native/world/examples/ask-again.json) | 先复算上一行的原记录，再问 650 ms 以后从 10° 到 35° 比倒回来慢多少。该段只有一组完整往返，耗时比约为 2.44 至 2.48。 |
| [换一张图](../native/world/examples/ask-timing.json) | 同一个角区在另一台机器上首次去程较慢，后两次回程较慢。返回三个时刻的笔尖坐标。 |
| [只接手一道题](../native/world/examples/ask-relay.json) | 把 [固定世界通道](LINKAGE.md#route) 交给第二张图。各自选一支笔，再用两种步长检查后段。改稿在支点移动 ±0.20 mm 时留在带内，在 ±1 mm 时越界。注意两台机器的笔位不同。 |

在新目录中，`request.json` 是问题，`answer.json` 是面向观察者的摘要，`sketch.json` 是可编辑草图。观察与试笔得到 `study.json`，移点对照得到 `comparison.json`。在桌面打开“草图 / 试验记录”，选择草图或完整记录。对照文件需要用同一问题和草图重跑。原稿和新问题分别保留。 有可传递的世界通道时，`route.json` 只含通道、时间和动力条件。可以单独交给下一位创作者。

## 可选的本地智能体入口

让支持 MCP 的客户端启动 `scripts/linkage_mcp.py`。在客户端填写解释器和脚本的绝对路径即可。示例中的盘符按实际位置修改。默认不读取个人作品。需要时由人显式在启动参数中追加 `--input` 和一份草图或完整记录的绝对路径。客户端有可能把读数和草图传给外部模型，只选允许分享的资料。

```json
{
  "command": "E:\\Genesis\\.venv\\Scripts\\python.exe",
  "args": ["E:\\Genesis\\scripts\\linkage_mcp.py"]
}
```

可以从这段要求开始。

> 先用 genesis_inspect 读 ink 的原始输入。别提前告诉我运行结果，让我猜挪动支点会怎样。再用 genesis_compare 比较移动 D 和不动 D 两种情况，向左、向上各移 20 mm，把阻尼换成 0.075 再各做一次。把时长翻倍后，原先的观察还成立吗？保留原目标、失败条件和所有未检项。最后请提出一个能推翻自己看法的新试验。

每次提供一种输入。用 `source` 指定 `ink`、`start`、`branch`、`relay`、`echo`、`quick`、`bored` 或人工载入的 `selected`，也可用 `sketch` 传入 [v1 草图](LINKAGE.md)或 [v2 分层稿](LINKAGE.md#bores)。点和杆均从 0 编号，时间为整数微秒，坐标和位移为毫米，角度为度，阻尼单位 N·m·s/rad。工具参数均不接受文件路径。前五项默认可见，第六项需在启动时显式选择一份完整记录。

| 工具 | 额外参数与证据 |
|---|---|
| `genesis_inspect` | 只读输入。草图返回 `input_only`，未证明可运行。选择完整记录时先逐帧复算，`previous` 保留旧问题摘要。可传 [window 问题](../native/world/examples/ask-window.json) 复查[节拍](LINKAGE.md#window)，只适用于已选择的完整记录。 |
| `genesis_observe` | 可选 `measurement` 和最多 8 个 `times_us`。角区、起始帧、虚拟笔、直线搜索见 [观测格式](LINKAGE.md)。只接受实际帧，不内插。 |
| `genesis_compare` | 位置编号 `pin`、1 至 8 个不重复非零 `offsets_mm`、另一档 `test_damping_nm_s_per_rad`。可选 `minimum_change_deg` 和 `double_duration`。未分辨的小变化保留为 `unresolved`。 |
| `genesis_probe_pen` | `stroke`、`pin`、`offsets_mm`。可选沿杆的比例间隔 `fraction_step` 和每侧个数 `each_side`。通道宽 `band_mm` 是总宽。后段报告带内、越界、反向、分歧、未检和无法逐次配对的位置。 |
| `genesis_check_interference` | 只读原位 OCCT 交集与间距。对分层图另读 `ideal_bounds`。保留 `swept_motion` 和 `fabrication` 的未检状态。参考[孔板问题](../native/world/examples/ask-bores.json)。 |
| `genesis_try_layout` | 仅 `source: selected`。给出 `edits`、`pen` 和 `window`，在已有双步长试笔记录的副本上复算一次新提议。分别读 `baseline.window.status`、`window.status` 与 `original_evaluation`。[改图步骤](#layouts) |

### 读摘要时

- `completed` 表示完成本项试验。设计目标看 `original_evaluation.target_status`，物理校核看 `physics_status`，动力不足不得判断达标。某个观察为 `partial` 或 `not_checked` 时看该层的诊断。即使工具调用成功，末尾截断的行程仍是未检。
- 计时摘要最多列 8 组往返，通道核对最多列前 4 次进入。换笔摘要为每个位置选一组代表性行程，优先展示分歧和越界。切勿把代表行的峰值当成全部行程的峰值。原生文件保留逐次读数。虚拟笔不带质量，近似直线无加工保证。
- 使用 [MCP 2025-11-25 的初始化流程](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle) 和 [stdio 传输](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)。实现 [工具枚举与调用](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)、ping 和 [取消通知](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation)。标准输出只发送单行 UTF-8 JSON-RPC。每个请求上限 128 KiB，含运行中最多 8 个请求，单进程串行执行。断开输入会取消未完成任务。人工输入文件上限 64 MiB，原生单次调用限时 180 秒。
- 工具没有保存、替换、导出或登记能力。想保留完整读数，用同一份 `name` 与 `arguments` 写成问题文件，再运行本地命令并指定新的输出目录。脚本不安装客户端、不启动网络服务，不修改正式作品。

<a id="notebook"></a>

## 生成可以带走的实验手记

```powershell
.\.venv\Scripts\python.exe scripts\linkage_tour.py --out build\pen-notebook
.\.venv\Scripts\python.exe tests\verify_linkage_tour.py build\pen-notebook --replay
```

第一条命令需要原生引擎和一个不存在的输出目录。打开其中的 `index.html`，不用服务器或网络。首页先展示原稿。可以先猜 D 右移后会怎样，也可以点任意一根杆换笔。用左右方向键逐帧看，点放大图定位，选择「保存问题文件」交给本机命令。发给另一位观察者时把整个目录一起带走，保留下载链接和原始记录。

示例在 ±0.05 mm 的对照外另加 +0.20 mm。每次位移都重新建模，各跑 400、200 微秒两档。独立的长记录将 1.3 秒延到 2.6 秒，仍在 650 ms 分段。页面同时保留最初目标的失败、笔位分歧和未走完的行程。选择「打开我的记录」可以读另一份包含全部样本的 v1 记录，仅供换笔、导出读数和提问。若要验证它的结论，在原生桌面端打开同一份文件。

第二条命令核对页面和原始证据，调用原生引擎复算，并对这一特定示例使用独立的单自由度 RK4 积分，子步长 10 µs。它核对离散时刻的输入角、输出角、笔尖、边界帧和行程内读数。相同的理想平面假设限制了两种算法能说明的范围。

### 两张图能不能用相同的笔位？

同一条生成命令还会产生 `relay.html`。它把[接力示例](LINKAGE.md#route)的两张图放到同一时间轴上。横偏放大图共用纵向比例尺。「各看峰值」分别定位所选段的两个读数，此时两边的时间可以不同。切回「同一时刻」可逐帧比较。每台机器有自己的同版物料清单。

可以先选择 D 原位，再点「都用甲笔位」。乙的首段后期横偏峰值由约 0.082 mm 变成约 2.014 mm。只换虚拟笔已经越界，不能将越界归因于支座位移。两张图的 BC 长度不同，交换笔位只锁定从 B 到 C 的比例与法向偏距。分界后第二次进入时，两边可能都没走完。

手记内嵌每个下载项的原始字节。支持 `DecompressionStream` 的浏览器可以直接另存，旧版可在 `Evidence` 子目录取用。两个 HTML 文件都建议随目录一起传递，便于切页和独立复查。文件较大，打开后等到画布和笔迹出现再操作。

- `route-ink` 和 `route-relay` 保留各自选笔的试验。`cross-ink` 和 `cross-relay` 保留交换笔位的试验。从头判断交叉用笔时，原位已越界，位移归因应保持 `not_checked`。后段逐次读数在 `stroke_test.slide.options[0].positions`。
- `--replay` 还会复算两张图的 20 份后段对照运动和两份交叉用笔记录。独立程序核对每一段的入口、出口、行程内读数与未走完的结尾，再以相同步长抽取独立 RK4 结果。检查范围只覆盖这两种示例几何，不对任意上传文件作相同承诺。
- 内嵌下载项与原始文件的字节不同、页面丢失样本、显示的笔位或原始评价不同，都会中止核对。两个积分器判定相同的数量单独报告。

<a id="choice"></a>

## 先选一张图，再改一次条件

在仓库根目录构建世界内核后，生成[节拍试验](LINKAGE.md#window)的六张示例图。命令只写新目录。第一条需要逐一建模、做双步长位移试验并复算。第二条另做独立验证。

```powershell
.\.venv\Scripts\python.exe scripts\linkage_choice.py --examples --out build\first-choice
.\.venv\Scripts\python.exe tests\verify_linkage_choice.py build\first-choice --replay
```

用浏览器打开生成目录里的 `index.html`。可以只看几何与物料清单，点一张图，先问自己**哪个条件会改变我的选择**。判断和后续想法只在当前页面中临时保留，刷新前要用「另存个人手记」。这段文字不会进入测量文件或观察工具。

1. 原题看 650 ms 后的前两次进入，最晚 1200 ms 出口，每次至少 45 ms，D 在原位和水平 ±0.20 mm。三种位置各看 400、200 µs 两档，任一缺口都不能计为满足。六张图最初的 90° 摆幅目标都未达到。
2. 丙、戊、己满足这道示例题的采样要求。戊沿用接力的 C，把 B 改到 (30, 10) mm。三根动杆约 100.02 g，最晚出通道 1123.2 ms，最短用时下限 50.4 ms。改动「每次至少」到 55 ms，只有 B 在 (27, 16) mm 的己还满足，最短用时下限 60.4 ms。把截止时刻改成 1100 ms，则没有一张图能确认满足。这些条件和候选都是探索后选取的。
3. 点击某行比对其原位回放。时间图的两行对应两档步长。展开表格看每一次的区间、越界与缺口。定位出口显示原位该次的后一帧，可能与全部位移中的最晚出口不同。
4. 「所选记录」连同「当前节拍题」交给原生引擎，或连同「保存智能体问题」交给本地命令。页面列出所选图对应的命令。读取 `window.status`，并保留最初的摆幅结论。新题没有覆盖原始记录。

### 换成自己的试验

例如先按前一节生成双机手记，从中取两份记录。也可提供自己导出的完整记录，要求已做双步长笔位试验。相同题目中没有测过的位移仍会标为未检。

```powershell
$e = ".\build\pen-notebook\Evidence"
.\.venv\Scripts\python.exe scripts\linkage_choice.py --out build\two-choices `
  --window native\world\examples\linkage-window.json `
  "$e\route-ink\study.json" "$e\route-relay\study.json"
```

选择 2–6 份记录。通道、时长、工况、采样步长、项目或示例类别必须相同，点号和位移含义请自行核实。页面包含所有选中的原始文件，分享即交出这些数据。附带的六图验证程序用于特定水平通道、装配分支与积分条件，不能用于任意自选记录。它分开统计每档步长的分类一致和包围帧完全一致，不能由前者推断后者。

<a id="layouts"></a>
## 把筛选范围交给人，把一张改图交给观察者

把截止提前到 1100 ms，每次至少观察 55 ms。六张示例图中没有一张能确认满足。保持接力稿的 A、D、材料、截面、输入和负载不变，在 [选定范围](../native/world/examples/linkage-layouts.json) 里移动 B 和 C。位置用绝对坐标（mm），和试移支座用的相对位移分开。

```powershell
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-relay.json --out build\relay-start
.\.venv\Scripts\python.exe scripts\linkage_explore.py --input build\relay-start\study.json --plan native\world\examples\linkage-layouts.json --out build\layouts
.\.venv\Scripts\python.exe tests\verify_linkage_explore.py build\layouts
```

- 第一条取得含双步长试笔的完整记录。第二条会实际执行 30 × 12 张原位初筛以及入选图的全量复查，需数分钟。最后一条只适用于这批示例，用独立的单自由度积分器核对入选图的逐次观测。另存目录须不存在。想缩短运行时间，可在计划副本中减少 `positions_mm` 的数量。
- 在 `build/layouts/index.html` 点格子查看未检原因、入口和出口区间、改动坐标和原始摆幅目标。还可查看前几张入选图的运动对照。保留 `screen.jsonl` 中每张原位初筛，`report.json` 另附复查摘要。每次选点组合都重新建模，不能因原位看起来合适而跳过双步长试验。
- 试读当前候选时下载「起点记录」和「复算问题」。例如取第 125 张，改用原笔时只把 `pen` 换成 `keep`，其余保持不变。原笔指同一杆上的比例和法向坐标。重选笔 `refit` 只看前段，换支座时不能再挑。相同布局下这两道题的答案可能不同。

```powershell
.\.venv\Scripts\python.exe scripts\linkage_lab.py build\layouts\Trials\125\request.json --input build\layouts\source.json --out build\try-125
```

原位未入选的图也可以单独问。下例在第 125 张的完整记录上保留笔位，改问四个斜向位置。先按上面的命令复算，另将下文保存为 `ask-corners.json`。

```json
{
  "name": "genesis_try_layout",
  "arguments": {
    "source": "selected", "edits": [], "pen": "keep",
    "window": {
      "pin": 3, "offsets_mm": [[0.2,0.2],[0.2,-0.2],[-0.2,0.2],[-0.2,-0.2]],
      "encounters": 2, "finish_by_us": 1100000, "min_duration_us": 55000
    }
  }
}
```

```powershell
.\.venv\Scripts\python.exe scripts\linkage_lab.py ask-corners.json --input build\try-125\study.json --out build\corners-125
```

`edits` 的每个元素形如 `{"pin": 1, "xy_mm": [24, 20]}`。不可指定不存在、重复或重合的点。空列表保留几何。新题先复验来源，`baseline.window` 中缺少的位置依旧未检。新求解在 `window` 中单独给出。只有完整覆盖所有指定位置、次数和两种步长时，才可用 `limits` 查看全组极值。子项已越界而某次进入缺失时，不能把总体未检解读为没有反例。

工具一次只做一张。有限组的筛选、排名与文件生成只在本地命令中进行。选择前先写出最看重的条件，也留一组没有参与选择的位置。若遇反例，连同问题一起保存。选出以后补问的新条件不能倒算成原先就有的证据。

<a id="offsets"></a>
## 同一张图，往哪边移会先越界？

第 125 张图在 D 水平移动 ±0.20 mm 的样本中满足新节拍。最短用时下限 62 ms，最晚出口上限 1089.2 ms。原位摆幅约 35.75°，仍未达到最初的 90°。下面的命令可以直接复现实验，无需先跑 360 张图。

```powershell
.\.venv\Scripts\python.exe scripts\linkage_offsets.py --example --out build\directions
.\.venv\Scripts\python.exe tests\verify_linkage_offsets.py build\directions
```

生成器从[接力图](../native/world/examples/linkage-relay.json)和[明确的改动与位移](../native/world/examples/linkage-offsets.json)出发。用前段重新确定笔位，之后不再移动它。打开 `build/directions/index.html`，选择点位，切换第几次经过和两档步长。点“看行程内最大”与“定位峰值”，判断它们是否在同一帧。

1. 两个坐标各改 0.20 mm。四个角点离原位约 0.282843 mm。在 (+0.20, −0.20) 处，两次行程内都有越界帧。在 (−0.20, +0.20) 处，两档都报越界，但超限帧在行程以外。
2. 把移动距离固定为 0.20 mm。取四个轴向和四个斜向点，后者的两个分量绝对值分别为 0.12 和 0.16 mm。这八个位置和原位均在指定样本内满足。
3. 仍取 0.20 mm，补看与第一组同向的四个斜向点及另两对方向。位置 (−0.192, +0.056) 的入口包围帧在 400 μs 步长下越界，换成 200 μs 就留在带内。两次都是分歧。不能把八个离散读数写成整圆公差。

可以重复传入 `--pair 完整记录.json 节拍题.json`。每组必须有相同草图、试验指纹、笔位、通道、移动点与时间要求。问题中未测的位置留空。用页面底部的输入框另存单点问题，配合同组完整记录交给 `linkage_lab.py` 执行。原目标属于当前位移和步长的副本。回放仅覆盖入口到出口的实际采样，包含两端包围帧。

页面可单独打开，包含所选记录。生成目录的 `Evidence/Frames` 另存各运动副本的原始压缩 JSON。校验脚本重读完整记录、每帧的端点、笔尖位置、横偏、越界帧数和峰值时刻，不负责独立求解。不要把一致性核对当成模型精度或实际加工的保证。

<a id="circle"></a>

## 把实体改动带回原来的问题

试用[第 125 张连杆图](#layouts)，先分层、钻通孔，保持输入、阻尼、总时长、世界通道、虚拟笔位和节拍。笔在共面稿的前段选定，后五次不再找笔。6 份原记录依次为共面、孔径 4、5、6、7、8 mm。各图只用原位和 D 水平 ±0.20 mm 做第一轮对照。要求两次各不少于 55 ms，1100 ms 内走完。输出带宽为 0.50 mm。

```powershell
$p = ".\.venv\Scripts\python.exe"
& $p scripts\linkage_lab.py native\world\examples\ask-bores.json
& $p scripts\linkage_choice.py --bores --out build\hole-choice
& $p tests\verify_linkage_choice.py build\hole-choice --replay
$a = "build\hole-choice\Evidence"
& $p scripts\linkage_offsets.py --circle "$a\6\study.json" "$a\window.json" --radius-mm 0.20 --step-deg 5 --out build\hole-circle
& $p tests\verify_linkage_offsets.py build\hole-circle
```

共面稿及 8 mm 稿在这些水平采样里满足。其余四种孔径在向左偏移时，两档步长有分歧。6 mm 稿第一次经过，含入口包围帧的横偏峰值分别为 0.255651 和 0.245838 mm。两档行程内的样本都没有越界。共面稿原位有 5 对实体交叠。8 mm 只是一张值得补测的图。原输出摆幅目标仍未达到。

`--circle` 接受可复验的完整试笔记录和配套时间问题。可自定正半径与 5 至 120 度间能整除 360 的整数步距。只替换位移列表，笔位和问题保留。零度指向 +X，角度从 +X 逆时针增加。点圆周上的标记，或选「下一处需复查的方向」，再选经过次序与步长，定位真实峰值。「本次读数的链接」定位到同一组、支点、经过次序及步长。完整原件在 `Evidence`。

本例 72 个方向分 9 组，另有共用原位。8 mm 稿在 69 个方向的两档采样都满足，145° 的第一次、160° 和 190° 的第二次有分歧。400 μs 的包围帧横偏峰值分别约 0.250810、0.253802 和 0.251952 mm，200 μs 的判定均在带内。圆周统计不计原位。其余半径、点之间、实际间隙与负载尚无结论。

<a id="swing"></a>

## 给同一段运动换计时起点

先运行[分段摆幅问题](../native/world/examples/ask-swing.json)。生成离线手记后打开 `build/swing-review/index.html`。选 36 mN·m，逐段看，再移动金色时段，点「定位最小摆幅」。还可以点低点和高点查看对应姿态。参考[原例与改稿](LINKAGE.md#swing)。

```powershell
$py = ".\.venv\Scripts\python.exe"
& $py scripts\linkage_lab.py native\world\examples\ask-swing.json --out build\swing-question
& $py scripts\linkage_swing.py --examples --out build\swing-review
& $py tests\verify_linkage_swing.py build\swing-review --replay
.\build\world\world_release.exe --linkage native\world\examples\linkage-swing.json --measure native\world\examples\linkage-swing-window.json
```

- MCP 的 `genesis_observe` 支持 `source` 为 `swing` 或 `swing-revised`，也可提供自己的草图。给 `measurement` 增加 `"swing_window_us":1300000`。传入的正整数必须落在实际采样点上，时长不超过整段，最多 64 段，末尾不足一段也占一个名额。
- 先看 `simulation_status`、`original_evaluation`。测量完成用 `swing.status=measured` 表示。固定时刻分段看 `swing.finding` 和 `windows`。逐帧换起点看 `rolling.finding`、`below_count`、`start_count` 和 `worst`。只有样本内达到最低摆幅才有 `within_samples`。缺目标为 `no_target`。末段太短时整组固定分段报 `not_checked`，保留已测时段和滑窗完整的读数。
- 每个完整窗口都包含两端。相同角度取最早时刻。首个累计跨度达到最低要求的真实样本记为 `first_reached_us`。输入功、吸收功和输入角变化均按窗口端点相减。分段不替代输入单向性、完整往返、节拍或实机要求。
- 给脚本传入 1 至 6 份草图路径和 `--window-us`，可选 `--half-step`。对照图仅允许坐标与输入扭矩不同。双步长保留时长，要求原步长为偶数微秒，减半后步数也要在引擎支持范围。若某份轨迹不可用，脚本拒绝发布这一组回放。各档均保留原始记录，不能用有利结果覆盖未检。
- 如果要重测一个特定时段，在同一 `measurement` 中指定 `"swing_window_us":1300000,"swing_from_us":1722800`。从 `swing.selected` 读取起止时刻、极值、首达、功和每段判据。切勿把 `from_us` 当作摆幅起点，前者仅用于指定角区。起点必须非负、落在采样帧并能看满整个时段。选段和固定时段组的结果可能不同。 使用[接题示例](../native/world/examples/ask-swing-picked.json)直接试。桌面接收自带草图的 `genesis_observe` 问题，只有 `sketch`、可选的 `measurement` 和 `times_us` 三个参数。使用 `source` 的提问仍由脚本或 MCP 工具读取。
- 在离线手记拖动金色时段，按「带走所选时段」。下载的是 `genesis_observe` 请求。可以直接在 [Genesis 连杆画布](LINKAGE.md#question)按 Ctrl+O 打开。也可以将它作为第一个实参交给下面的脚本。起点、终点和极值点都在 `times_us` 内。与下面的文件名不同时，换成实际下载路径。输出目录须未创建。桌面重开这份记录时会重新求解并定位到所选起点。

```powershell
& $py scripts\linkage_lab.py "$env:USERPROFILE\Downloads\ask-swing-2-400us-1722800.json" --out build\picked-swing
.\build\world_viewer\Genesis.exe --linkage build\picked-swing\study.json
```
