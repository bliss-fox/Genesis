# Genesis · M2.2 历史归档索引

2026-12-18 · [负责人授权](DECISIONS.md#m22-archive-decision) · [归档规则](GENESIS_ROADMAP.md#m22-cleanup) · [原始验收结果](M2_2_RELEASE.md) · [换机](PROJECT_MEMORY.md#move)

**M2.2 仍为限定放行。** 受测版本 `3a49f6a0f542` 的 D01–D11、D13 通过，D12、D14 未验。只核对材料的保管和恢复，没有补测、合并真人经历或重签任何阶段。

## 从哪里取原件

所有路径均相对于原机 Genesis 主仓。首次换机须另行保留受控的本机材料。仅克隆仓库无法恢复归档内容。

| 范围 | 位置与核对方法 |
| --- | --- |
| 正式冻结包、B 批次独立验收、C 批次原判和补充回执 | 原位保留 `build/verification/3a49f6a0f542/`。按[冻结记录](M2_2_RELEASE.md)五个摘要核对，另验四份清单共 509 条。真人作品、录像与确认材料继续按原权限保管。 |
| 第九轮与 A 批次、已退役工单 | 原位保留 `build/verification/96fe9f4/independent-f39e6145/`、`build/verification/f38d0bb/independent-10c2f2aa/` 和 `build/verification/M2.2/retired-briefs/`。原报告和退役工单的定位摘要见归档内 `originals.json`。 |
| 下表的原 E 盘目录 | 主仓本机 `build/verification/M2.2/archive-20261218/`。包括压缩卷、逐路径索引、清单和离线读取工具。历史绝对路径只标识当时位置，用去掉盘符后的路径查找。 |

## 本次清理的完整边界

| 原盘根目录（均在 `E:\` 下） | 受测版本或来源 |
| --- | --- |
| `Genesis-M22-r3-96b358b`、`Genesis-M22-audit3-96b358b-05e6fa64a8`、`Genesis-M22-transfercheck-96b358b-dd5416` | 第三轮 `96b358b` 交付、独立审核与转交核对 |
| `M22-r3repair-2a64aee283`、`G4-8f90d4f2` | 第三轮修复过程和第四轮 `f2bf4bb3cc1a` 审核，包含原只读环境文件 |
| `G5-71ced5`、`G5i-9826fe` | 第五轮 `06e810315286` |
| `G6-d14a`、`G6i-2c11ea` | 第六轮 `d2ab9769cce0`，含对旧客户端的核对 |
| `G7-d14a`、`G7i-f1462c1` | 第七轮 `1db2209e9812` |
| `G8-r8d14`、`G8i-49e11ad` | 第八轮 `df515ca85ee8`，含[原收口工单](M2_2_CLOSEOUT.md)引用的反例、工具与独立报告 |
| `WickedFactory-build-20261214` | 早期静态渲染原型。保留草图、截图、日志、脚本和复现输出。排除可从原重建脚本取得的 Wicked Engine `accaa68f838f` 干净检出及其构建、OIDN 2.5.1 依赖及下载包、已识别的编译中间文件和字节码缓存。 |

除上表外未清理其他盘根目录。原生主仓和兼容连接、现用构建与解释器、其他项目及原型正式包均保留。`PhysicsTest-20261214-1354` 仍被原物理小试脚本引用。历史目录名不能用作日后自动清理规则。

## 校验结果

- 13 个 M2.2 目录保留全部普通文件。连同渲染原型留存项，共 681,754 条文件路径，按 SHA-256 去重后存储 100,348 份内容，分为 11 卷。另记 66,998 个子目录、2,621 个测试链接和 2,779 个不保留内容的原型缓存文件。清单包含原路径与内容摘要，原始材料不推送到 GitHub。
- 归档总计 32,482,851,298 字节，约 30.25 GiB。原机 E 盘可用空间从 446.24 GiB 增至 524.10 GiB，两次读数相差约 77.87 GiB。该差值含同期磁盘活动。清理后核对其余 18 个盘根项的身份和兼容连接，未见变化。冻结包和验收清单再次核对一致。

两次独立读取核对路径、长度、修改时间和文件 SHA-256，随后从每个压缩卷读回所有唯一内容校验。从 14 个来源试恢复 20 份代表文件，含 10 个历史 ZIP，通过原摘要和 ZIP 内部校验。历史 G5i 清单的 `mx/SHA256SUMS.txt` 在文件树中位于 `mx/brief/SHA256SUMS.txt`，独立包内仍有原路径，三者摘要相符。保留原布局，不改写清单。

原目录的 `*current` 测试链接均指向本目录树内，索引仅记录目标。未沿链接复制或清理。清理前核对主仓与已登记工作树的引用、目录边界和现场文件。归档验证只证明文件内容可取回。恢复不重建 NTFS 权限、硬链接关系或原机运行环境，旧绝对路径需在临时副本中显式重定向。

## 离线核对与临时恢复

在主仓根目录用 PowerShell 和 Python 3.12 执行，先对照本页的两个摘要，匹配后再运行工具。首次迁移应对全卷执行 `verify`。工具只用标准库，新机未建虚拟环境时把 `$python` 换为当地可用的 Python 3.12 解释器路径。

~~~powershell
$a = Join-Path (git rev-parse --show-toplevel) 'build/verification/M2.2/archive-20261218'
$python = '.\.venv\Scripts\python.exe'
$reader = Join-Path $a 'restore.py'
if ((Get-FileHash -LiteralPath (Join-Path $a 'SHA256SUMS.txt')).Hash -ne 'a202f8578ab77e024b6b0330bd8c9a603ae455ecbe4777d133c49c01de817592') { throw 'Index hash mismatch' }
if ((Get-FileHash -LiteralPath $reader).Hash -ne '8dd09e97f2e613a7159cbcbd6b3a441a596d1abfad6614cc24c52b735e8b45ef') { throw 'Reader hash mismatch' }
& $python -I -B $reader verify
if ($LASTEXITCODE -ne 0) { throw 'Archive verification failed' }
& $python -I -B $reader list G8i-49e11ad REPORT.md
& $python -I -B $reader restore G8i-49e11ad/REPORT.md G8i-49e11ad/RECHECK.md
~~~

`restore` 接受原文件或子目录路径，以正斜杠分隔。输出到新建的系统临时子目录，逐文件核对，处理完后只清理本次临时副本。恢复的脚本只供查阅，运行前确认输入、输出和依赖，避免写回历史原件。原工具环境若无法迁移，另建环境并记录差异。

**不用工具也可以查找。** `inventory.json` 按来源计数。`paths.jsonl.gz` 解压为 UTF-8 JSON 行，每行依次为类型、原相对路径、修改时间（纳秒）、原 Windows 属性。普通文件 `F` 追加长度、SHA-256 和卷号，按内容摘要在 `data-<三位卷号>.zip` 中查同名条目。目录 `D` 无附加字段。链接 `L` 追加原目标，缓存 `C` 追加长度和摘要，不恢复这两类。缺卷或摘要不符时保留现场，按原判标明本机缺证。
