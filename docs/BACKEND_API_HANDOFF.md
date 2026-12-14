# 后端接口演进与前端对接交接单（Backend API Handoff）

> 本文件由后端维护，记录后端新增 RPC 接口与向后兼容扩展字段，供前端工作台按需对接（后端绝不直接修改 `apps/desktop/`）。
> **兼容性承诺**：所有既有 RPC 方法名、入参、返回字段语义及 `ASMK v1` 共享内存二进制布局保持 **100% 向后兼容**。

---

## Slice 5 新增接口与扩展字段（工程真值与验真可靠性）

### 1. 新增只读 RPC：`get_verification_bill`
无需写出磁盘文件即可随时拉取当前工作区的实时 L0–L4 工程验真账单（自动识别未检查、已过期、计算失败、工程不合格、真正通过）。

- **请求**：
```json
{
  "method": "get_verification_bill",
  "params": {}
}
```
- **返回（`result.bill`，同时 `export_verification_report` 返回的 `result.bill` 同步升级）**：
```json
{
  "bill": {
    "schema_version": 3,
    "document": {
      "document_id": "doc-a1b2c3d4",
      "name": "Dual-Rail Ballscrew Gantry",
      "revision": 4,
      "structural_fingerprint": "8c14e92a7f3104bd",
      "pose_fingerprint": "f0912bc841e273a1",
      "definition_count": 5,
      "instance_count": 9,
      "visible_instance_count": 8,
      "mate_count": 0,
      "kinematic_joint_count": 6,
      "coupling_count": 2
    },
    "summary": {
      "overall_status": "passed | incomplete | failed",
      "overall_passed": false,
      "checks": {
        "l1_zero_tnp_ports_healthy": true,
        "l2_kinematics_consistent": true,
        "l3_static_interference_clear": null,
        "l3_swept_envelope_clear": true,
        "l3_corridor_insertable": null,
        "l4a_motor_envelope_pass": true,
        "l4b_tight_fit_no_jamming": true
      },
      "check_states": {
        "l1_zero_tnp_ports_healthy": "passed",
        "l2_kinematics_consistent": "passed",
        "l3_static_interference_clear": "stale",
        "l3_swept_envelope_clear": "passed",
        "l3_corridor_insertable": "not_checked",
        "l4a_motor_envelope_pass": "passed",
        "l4b_tight_fit_no_jamming": "passed"
      },
      "check_diagnostics": {
        "l1_zero_tnp_ports_healthy": [],
        "l2_kinematics_consistent": [],
        "l3_static_interference_clear": [],
        "l3_swept_envelope_clear": [],
        "l3_corridor_insertable": [],
        "l4a_motor_envelope_pass": [],
        "l4b_tight_fit_no_jamming": []
      },
      "required_checks": [
        "l1_zero_tnp_ports_healthy",
        "l3_static_interference_clear",
        "l4b_tight_fit_no_jamming",
        "l2_kinematics_consistent",
        "l3_swept_envelope_clear",
        "l4a_motor_envelope_pass"
      ],
      "stale_checks": ["l3_static"],
      "failed_checks": [],
      "computation_failed_checks": [],
      "engineering_failed_checks": [],
      "broken_ports": [],
      "failed_modifiers": [],
      "broken_mates": [],
      "broken_joints": [],
      "broken_couplings": []
    }
  }
}
```
- **状态枚举说明（`summary.check_states[key]`）**：
  - `"not_checked"`：尚未执行该项检查；
  - `"stale"`：曾执行过，但因后续几何、材料、约束或非 STM 实时位姿拖动而失效（同时对应简写键写入 `summary.stale_checks`，与前端 `BillDialog.tsx` 的 `staleKey` 完全对齐）；
  - `"computation_failed"`：求解器未收敛（如 L2 冲突/发散）、零有效帧、空场景或缺失 B-Rep 几何；
  - `"engineering_failed"`：求解收敛且数据有效，但物理指标不合格（实体干涉、走廊阻挡、电机超包络、插装卡阻/超力）；
  - `"passed"`：当前修订与当前位姿下新鲜、收敛且满足工程判据。

---

### 2. 新增事务 RPC：`update_part_material`
支持修改零件定义的材料名称与密度（单位：`kg/m³`，必须 `> 0`），自动写入 STM Undo 历史并使既有 L4 动力学验真结果标记为 `stale`。

- **请求**：
```json
{
  "method": "update_part_material",
  "params": {
    "definition_id": "def-gantry-bridge",
    "material_name": "Alloy Steel 42CrMo",
    "density_kg_m3": 7850.0
  }
}
```
- **返回**：最新 `EngineStateSnapshot`。

---

### 3. 新增能力声明 RPC：`get_solver_capabilities`（亦随 `GET /health` 与 `get_compute_capabilities` 返回）
如实披露 L1–L4 各层当前实际运行的计算后端及支持边界（如 `l4a_dynamics.supported_drive_joint_types`、`max_independent_driven_dofs`）。

---

### 4. L3 / L4 报告新增可选诊断字段（向后兼容）
- `StaticVerificationReport`：`verification_status`（`"passed" | "engineering_failed" | "computation_failed"`）、`visible_instance_count`、`evaluation_error_count`、`diagnostics[]`；`NarrowphasePairResult.status` 新增 `"evaluation_error"`（`is_failure: true`）。
- `SweptVerificationReport`：`verification_status`、`l2_all_converged: boolean`、`converged_frame_count: number`、`failed_frame_indices: number[]`、`evaluation_error_count`、`diagnostics[]`。
- `CorridorReport`：`verification_status`、`evaluation_error_count`、`diagnostics[]`。
- `L4ADynamicsResult`：`converged: boolean`、`l2_all_converged: boolean`、`failed_frame_indices: number[]`、`verification_status`、`diagnostics[]`。
