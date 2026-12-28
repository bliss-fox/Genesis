# 把一个问题交给另一个观察者

画好草图之后，先自己猜一猜。把 D 向左、向上各移 20 mm，机器一定摆得更开吗？如果有人只告诉你“增加了 6.56°”，追问观察了多久、用的什么负载。

## 用本机跑一次

在仓库根目录先构建 `scripts/build_world.ps1`。脚本只用 Python 标准库和本机引擎，以下命令无需账号、客户端或模型。示例目录必须是新目录，重复试验请另取名字，省略 `--out` 只打印摘要。

```powershell
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-shift.json --out build\move-d
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-pen.json --out build\watch-pen
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-again.json --input build\watch-pen\study.json --out build\watch-again
.\.venv\Scripts\python.exe scripts\linkage_lab.py native\world\examples\ask-timing.json
```

| 问题 | 可以查到什么 |
|---|---|
| [挪支点](../native/world/examples/ask-shift.json) | 只比较同一阻尼、同一时长下的原稿与改稿。1.3 秒低阻尼变化约 +6.56°，高阻尼约 −3.12°。看满 2.6 秒两者都约 +6.56°。这是这一段内的角跨度，无法据此推断稳态。 |
| [找一段近似直线](../native/world/examples/ask-pen.json) | 前 650 ms 提议一支笔，固定通道后检查后续经过。支点向右挪 0.05 mm 会越界。只看首次行程选出的新笔位，在向左挪支点时被两种步长判成不同结果。查看 [逐帧依据](LINKAGE.md#stroke)。 |
| [在旧记录上追问](../native/world/examples/ask-again.json) | 先复算上一行的原记录，再问 650 ms 以后从 10° 到 35° 比倒回来慢多少。该段只有一组完整往返，耗时比约为 2.44 至 2.48。 |
| [换一张图](../native/world/examples/ask-timing.json) | 同一个角区在另一台机器上首次去程较慢，后两次回程较慢。返回三个时刻的笔尖坐标。 |

在新目录中，`request.json` 是问题，`answer.json` 是面向观察者的摘要，`sketch.json` 是可编辑草图。观察与试笔得到 `study.json`，移点对照得到 `comparison.json`。在桌面打开“草图 / 试验记录”，选择草图或完整记录。对照文件需要用同一问题和草图重跑。原稿和新问题分别保留。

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

每次提供一种输入。用 `source` 指定 `ink`、`start`、`branch` 或人工载入的 `selected`，也可用 `sketch` 传入 [v1 草图](LINKAGE.md)。点和杆均从 0 编号，时间为整数微秒，坐标和位移为毫米，角度为度，阻尼单位 N·m·s/rad。四个命令均不接受文件路径。

| 工具 | 额外参数与证据 |
|---|---|
| `genesis_inspect` | 只读输入。草图返回 `input_only`，未证明可运行。选择完整记录时先逐帧复算，`previous` 保留旧问题摘要。 |
| `genesis_observe` | 可选 `measurement` 和最多 8 个 `times_us`。角区、起始帧、虚拟笔、直线搜索见 [观测格式](LINKAGE.md)。只接受实际帧，不内插。 |
| `genesis_compare` | 位置编号 `pin`、1 至 8 个不重复非零 `offsets_mm`、另一档 `test_damping_nm_s_per_rad`。可选 `minimum_change_deg` 和 `double_duration`。未分辨的小变化保留为 `unresolved`。 |
| `genesis_probe_pen` | `stroke`、`pin`、`offsets_mm`。可选沿杆的比例间隔 `fraction_step` 和每侧个数 `each_side`。通道宽 `band_mm` 是总宽。后段报告带内、越界、反向、分歧、未检和无法逐次配对的位置。 |

### 读摘要时

- `completed` 表示完成本项试验。设计目标看 `original_evaluation.target_status`，物理校核看 `physics_status`，动力不足不得判断达标。某个观察为 `partial` 或 `not_checked` 时看该层的诊断。即使工具调用成功，末尾截断的行程仍是未检。
- 计时摘要最多列 8 组往返，通道核对最多列前 4 次进入。换笔摘要为每个位置选一组代表性行程，优先展示分歧和越界。切勿把代表行的峰值当成全部行程的峰值。原生文件保留逐次读数。虚拟笔不带质量，近似直线无加工保证。
- 使用 [MCP 2025-11-25 的初始化流程](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle) 和 [stdio 传输](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports)。实现 [工具枚举与调用](https://modelcontextprotocol.io/specification/2025-11-25/server/tools)、ping 和 [取消通知](https://modelcontextprotocol.io/specification/2025-11-25/basic/utilities/cancellation)。标准输出只发送单行 UTF-8 JSON-RPC。每个请求上限 128 KiB，含运行中最多 8 个请求，单进程串行执行。断开输入会取消未完成任务。人工输入文件上限 64 MiB，原生单次调用限时 180 秒。
- 工具没有保存、替换、导出或登记能力。想保留完整读数，用同一份 `name` 与 `arguments` 写成问题文件，再运行本地命令并指定新的输出目录。脚本不安装客户端、不启动网络服务，不修改正式作品。
