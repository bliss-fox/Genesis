# Genesis 验证工具索引与历史退役清单

2026-12-23 · [ADR-022](DECISIONS.md#adr-022) · [阶段放行表](ARCHITECTURE.md#genesis-release) · [开发规划](GENESIS_ROADMAP.md)

本页记录仍在 `HEAD` 维护的共享测试底座与阶段脚本，以及按 [ADR-022](DECISIONS.md#adr-022) 从 `HEAD` 退役的已结项阶段（M2.1c、M2.2 及 M2.2-AI-S1 打包辅助）专用复验脚本与纯工具自测。退役不改变任何历史独立签署或冻结证据；已签署的 `docs/reviews/*.md` 与历史冻结文档保持原样。

---

## 一、现役共享底座与脚本（HEAD）

### 共享测试底座 `tests/harness/`（9 模块，1,502 行）

由 `tests/conftest.py` 将 `tests/` 挂入 `sys.path`，以 `harness.<module>` 导入。所有函数逐字抽自原脚本，保持原有异常类型与导入副作用（含 `SetProcessDpiAwarenessContext(-4)`）。

| 模块 | 行数 | 职责 | 抽取来源（`aaad711`） |
| --- | --- | --- | --- |
| `tests/harness/__init__.py` | 5 | 包说明 | 新建 |
| `tests/harness/strict_json.py` | 47 | 严格 JSON 解码、防重键、非有限与下溢拒绝、SHA-256 摘要（`require` 抛 `ValueError`） | `scripts/recheck_m22.py` |
| `tests/harness/win32_target.py` | 112 | 实窗目标归属与定向输入前置守卫 | `scripts/m22_target.py` |
| `tests/harness/session_runtime.py` | 51 | 运行库白名单 `_runtime`、实进程加载模块核验 `_loaded`、显示环境 `_screen` | `scripts/record_m22_session.py` |
| `tests/harness/capture.py` | 492 | 基于 `windows-capture==2.0.1` 的子进程隔离 HWND WGC 截图与 `WindowCapture` | `scripts/capture_m22.py` |
| `tests/harness/window_driver.py` | 306 | `LiveDriver`、`stage_blank_client`、坐标投影、`sha256_file`、`write_json`（`require` 抛 `RuntimeError`） | `scripts/exercise_m22.py` |
| `tests/harness/prism_reference.py` | 143 | 单件棱柱 `Fraction` 精确积分 + SciPy `DOP853` + 同版 CLI 独立复算 | `scripts/exercise_m22.py` |
| `tests/harness/gesture_observer.py` | 72 | Win32 鼠标捕获跨手势追踪与审计 | `scripts/check_m22_gestures.py` |
| `tests/harness/legacy_viewer.py` | 274 | 旧单件窗口驱动（`Window`/`launch`/`assist_launch`/支点拖动与键入辅助） | `scripts/exercise_viewer.py`、`exercise_pivot.py`、`exercise_keyboard.py`、`exercise_assist.py` |

### 现役 `scripts/`（13 文件，6,917 行）

- **构建与开发工具**：`build_world.ps1`、`build_viewer.ps1`、`build_native.ps1`、`check_env.py`、`dev.py`、`stage_embedded_runtime.py`、`train_pivot_intent.py`。
- **现役物理与比较参照**：`recheck_m23.py`、`recheck_m24.py`、`recheck_m25.py`、`recheck_m26.py`（后两者同时被 `tests/test_m25_window.py`、`tests/test_m26_headless.py`、`tests/test_m26_window.py` 导入）；`recheck_m22_ai_stage1.py` 与 `exercise_m22_ai_stage1.py`（现役比较面板的唯一独立复算与实窗入口，已改指 `tests/harness/`）。

---

## 二、如何取出已退役脚本复现历史结论

所有退役文件在提交 `af4b68a7a06edc0caf8c9e29ab187728ff92d684`（`cb3c09a` 的直接父提交）均完整存在；如需对照原冻结版，也可直接改用对应签署提交号（M2.1c：`1560d69`；M2.2：`3a49f6a0f542573814bf5197d9e0126c1017e643`；M2.2-AI-S1：`de5f9a021b816b3cd464a8d680b41bfcfe6788dc`）。

按 `AGENTS.md` 规定，临时解包必须放入系统临时目录，不得在 E 盘根目录新建目录，用完清理：

```powershell
$tmp = Join-Path $env:TEMP "genesis-retired-$(Get-Date -Format yyyyMMdd-HHmmss)"
New-Item -ItemType Directory -Force $tmp | Out-Null
# 按需替换提交号与路径；取出多个文件直接追加在末尾
git archive af4b68a7a06edc0caf8c9e29ab187728ff92d684 scripts/recheck_m22.py scripts/audit_m22.py | tar -x -C $tmp
# 复现结束后清理
Remove-Item -Recurse -Force $tmp
```

---

## 三、已退役脚本清单（33 文件，14,588 行）

退役提交：`cb3c09aba7212a715ee14970f6e8a392edb24e85`；最后所在提交：`af4b68a7a06edc0caf8c9e29ab187728ff92d684`。

| 脚本路径 | 原行数 | 归属阶段 / 引用依据 | 处理方式 |
| --- | --- | --- | --- |
| `scripts/assist_metrics.py` | 321 | M2.1c（`1560d69`，`ARCHITECTURE.md` C6） | 退役；历史复现从 `af4b68a` 或 `1560d69` 取出 |
| `scripts/audit_m22.py` | 648 | M2.2（`3a49f6a0f542`，`M2_2_AUDIT_CONTRACT.md`） | 退役；`identical` 已迁入 `tests/harness/strict_json.py` |
| `scripts/capture_m22.py` | 643 | M2.2（`3a49f6a0f542`，WGC 录屏与截图） | 截图与 `WindowCapture` 已迁入 `tests/harness/capture.py`，录屏退役 |
| `scripts/check_m22_bytes.py` | 218 | M2.2 R3（`3a49f6a0f542`，79 份原始字节语料） | 退役；现役字节门禁见 `tests/test_world_document_bytes.py` |
| `scripts/check_m22_gestures.py` | 77 | M2.2 R3（`3a49f6a0f542`，跨手势捕获） | 已迁入 `tests/harness/gesture_observer.py` |
| `scripts/check_m22_interactions.py` | 632 | M2.2（`3a49f6a0f542`，交互核查） | 退役 |
| `scripts/check_m22_keyboard.py` | 205 | M2.2（`3a49f6a0f542`，键盘核查） | 退役；消息回归见 `tests/test_pivot_text.py` |
| `scripts/check_m22_legacy.py` | 189 | M2.2（`3a49f6a0f542`，兼容核查） | 退役 |
| `scripts/check_m22_model.py` | 314 | M2.2（`3a49f6a0f542`，本地模型核查） | 退役；部署权重对照见 `tests/test_pivot_model.py` |
| `scripts/check_m22_negatives.py` | 314 | M2.2（`3a49f6a0f542`，负向反例核查） | 退役 |
| `scripts/check_m22_recording.py` | 202 | M2.2（`3a49f6a0f542`，录屏预演核查） | 退役 |
| `scripts/check_m22_replay.py` | 221 | M2.2 A 批次（`f38d0bb`，回放核查） | 退役 |
| `scripts/check_pivot.py` | 379 | M2.1b（`e6bb1b2`，支点复核） | 退役 |
| `scripts/check_viewer.py` | 1571 | M2.1/M2.2（`1560d69`/`3a49f6a0f542`，离线日志核查） | 退役 |
| `scripts/check_viewer_pixels.py` | 142 | M2.1（`e6bb1b2`，拾取像素核查） | 退役 |
| `scripts/collect_m22_ai_stage1_evidence.py` | 671 | M2.2-AI-S1（`de5f9a021b81`，取证打包辅助） | 退役；复核器 `recheck_m22_ai_stage1.py` 保留 |
| `scripts/exercise_assist.py` | 639 | M2.1c（`1560d69`，支点建议驱动） | `assist_launch` 已迁入 `tests/harness/legacy_viewer.py`，其余退役 |
| `scripts/exercise_keyboard.py` | 571 | M2.1b（`e6bb1b2`，前台 `SendInput` 驱动） | `ForegroundLost` 与 ctypes 原型迁入 `legacy_viewer.py`，其余退役 |
| `scripts/exercise_m22.py` | 894 | M2.2（`3a49f6a0f542`，实窗驱动与全量套件） | `LiveDriver`/`stage_blank_client`/棱柱参照已迁入 `tests/harness/`，其余退役 |
| `scripts/exercise_m22_recorder.py` | 135 | M2.2（`3a49f6a0f542`，录屏预演） | 退役 |
| `scripts/exercise_pivot.py` | 298 | M2.1b（`e6bb1b2`，支点拖动驱动） | 辅助函数已迁入 `tests/harness/legacy_viewer.py`，CLI 退役 |
| `scripts/exercise_viewer.py` | 267 | M2.1（`e6bb1b2`，旧窗口驱动） | `Window`/`launch`/`project` 已迁入 `tests/harness/legacy_viewer.py`，CLI 退役 |
| `scripts/exercise_visibility.py` | 316 | M2.1c（`1560d69`，V1–V12 实窗可见性） | 退役；离线布局回归保留于 `tests/test_pivot_layout.py` |
| `scripts/m22_target.py` | 111 | M2.2（`3a49f6a0f542`，目标守卫） | 整体迁入 `tests/harness/win32_target.py` |
| `scripts/package_m22.py` | 307 | M2.2（`3a49f6a0f542`，M2.2 交付封包） | 退役 |
| `scripts/recheck_m21c.py` | 468 | M2.1c（`1560d69`，独立复核入口） | 退役 |
| `scripts/recheck_m21c_assist.py` | 368 | M2.1c（`1560d69`，模型与布局复算） | 退役 |
| `scripts/recheck_m21c_windows.py` | 104 | M2.1c（`1560d69`，窗口编排） | 退役 |
| `scripts/recheck_m22.py` | 290 | M2.2（`3a49f6a0f542`，交付校验） | 严格 JSON 工具已迁入 `tests/harness/strict_json.py`，其余退役 |
| `scripts/recheck_m22_targeted.py` | 1890 | M2.2 A 批次（`f38d0bb`，定向复验） | 退役 |
| `scripts/record_m22_session.py` | 568 | M2.2（`3a49f6a0f542`，D12 真人录制） | `_runtime`/`_loaded`/`_screen` 已迁入 `tests/harness/session_runtime.py`，其余退役 |
| `scripts/record_pivot_session.py` | 359 | M2.1c（`1560d69`，G5 真人录制） | 退役 |
| `scripts/replay_m22_runs.py` | 258 | M2.2（`3a49f6a0f542`，离线回放账本） | 退役 |

---

## 四、已退役纯工具自测清单（8 文件 + 2 文件内部分用例，3,190 行）

以下测试仅验证上述已退役脚本自身的解析/打包/计量逻辑，不直接调用产品代码，随对应脚本一并从 `HEAD` 退役（最后所在提交同为 `af4b68a7a06edc0caf8c9e29ab187728ff92d684`）：

| 测试路径 | 原行数 | 说明 |
| --- | --- | --- |
| `tests/test_assist_metrics.py` | 115 | 仅测 `scripts/assist_metrics.py` |
| `tests/test_m22_delivery.py` | 202 | 仅测 `recheck_m21c`/`package_m22`/`audit_m22` 交付清单 |
| `tests/test_m22_display_history.py` | 1311 | 仅测 `audit_m22`/`check_viewer`/`replay_m22_runs` 合成日志解析 |
| `tests/test_m22_protocol_integrity.py` | 577 | 仅测 `audit_m22`/`check_m22_replay`/`check_viewer` 协议检查器 |
| `tests/test_m22_recorder.py` | 262 | 仅测 `record_m22_session` 录制与审核；其中 `test_capture_rejects_missing_or_exited_hwnd` 已迁入 `tests/test_m22_wgc.py` 保留 |
| `tests/test_m22_replay.py` | 292 | 仅测 `replay_m22_runs`/`check_m22_replay`/`audit_m22` |
| `tests/test_m22_targeted_recheck.py` | 349 | 仅测 `recheck_m22_targeted.py` |
| `tests/test_record_pivot_session.py` | 82 | 仅测 `record_pivot_session.py` |

此外，在保留的产品回归文件中移除了两类纯工具自测：
- `tests/test_m22_repair_headless.py`：保留全部 D04 字节/数值/Unicode 边界与 D14 `stage_blank_client` 回归；移除 `test_d11_metrology_*`、`test_d12_audit_session_*` 及强依赖外部环境变量 `GENESIS_M22_KIT`/`GENESIS_M22_REVIEW` 的 `package_m22` 打包用例（此前在默认 `pytest` 下稳定报 10 个 fixture ERROR）。
- `tests/test_m22_round3.py`：保留全部 5 项 D03/D14 实窗手势回归；移除 4 项 `measure_stream_latency`/`assist_metrics` 合成计量自测。

---

## 五、后续阶段验证工具约束

见 [GENESIS_ROADMAP.md#stop-patching](GENESIS_ROADMAP.md#stop-patching) 与 [ADR-022](DECISIONS.md#adr-022)：
1. 新阶段测试复用 `tests/harness/`，用例尽量以声明式 JSON 数据或参数化测试表达；
2. 单阶段专用复验脚本上限 300 行，超出部分必须抽象回 `tests/harness/`；
3. 阶段完成独立签署后，将该阶段不再被产品测试依赖的专用脚本登记入本页并从 `HEAD` 退役。
