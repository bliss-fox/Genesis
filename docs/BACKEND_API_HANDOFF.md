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

---

## Slice 6 新增接口与扩展字段（真实工业装配、多基准配合与约束全生命周期）

### 1. 约束全生命周期与冲突诊断 RPC
- **`remove_mate`**：`params: { "mate_id": "mate-xxx" }` -> 返回 `EngineStateSnapshot`（非破坏性解除装配配合，保留零件当前位姿）。
- **`diagnose_constraints`**：`params: {}` -> 返回 `{ "diagnosis": { "is_consistent": boolean, "converged": boolean, "status": string, "actual_dof": number, "virtual_redundant_count": number, "overconstraint_conflict_count": number, "overconstraint_conflicts": [...], "conflicting_mate_ids": string[], "conflicting_joint_ids": string[], "reference_integrity": {...} } }`。
- **`update_kinematic_joint`**：`params: { "joint_id": "jnt-xxx", "updates": { "limit_min"?: number | null, "limit_max"?: number | null, "is_driven"?: boolean, "enabled"?: boolean, "label"?: string, "axial_offset_mm"?: number } }` -> 返回 `EngineStateSnapshot`。
- **`remove_kinematic_joint`**：`params: { "joint_id": "jnt-xxx", "cascade_couplings"?: boolean }` -> 返回 `EngineStateSnapshot`。
- **`remove_coupling`**：`params: { "coupling_id": "cpl-xxx" }` -> 返回 `EngineStateSnapshot`。
- **`remove_interference_whitelist`**：`params: { "entry_id": "wl-xxx" }` -> 返回 `EngineStateSnapshot`。
- **`move_subassembly`**：`params: { "subassembly_id": "sub-xxx", "transform": Transform3D }` -> 刚性联动平移/旋转该子装配下所有嵌套子装配与零件实例，返回 `EngineStateSnapshot`。

### 2. 多基准联合配合与配对证据
- **`snap_mate` / `adjust_mate`**：对同一 `child_instance_id` 依次建立多个配合（例如：第 1 基准端面重合 `coincident` + 第 2 基准偏心定位孔/止口同轴 `coaxial` + 第 3 基准防转销同轴 `coaxial`）时，内核自动固定父基准并执行多基准联合 SE(3) 求解。
- **`SnapRecommendation`** 新增 `confidence_evidence: string[]` 字段（例如 `["interface_pair:shaft-axis<->bearing-bore", "port_confidence:0.95", "grounded_parent_datum:+0.08", "coaxial_fit:D14_D14"]`）。

### 3. 反推打孔、自动止口/轴伸避空、背面螺母配齐与自适应包络过渡板
- **`project_holes_and_fasteners`** 新增可选参数（默认 `false`，完全兼容旧调用）：
  - `include_nuts?: boolean`（当 `hole_kind` 为 `"through"` 或 `"counterbore"` 时，自动计算目标板厚，选配穿透螺钉长度，并在目标板背面自动实例化垫圈与 `ISO 4032` 六角螺母）；
  - `auto_clearance_cutout?: boolean`、`radial_clearance_mm?: number`（默认 `1.0`，自动扫描源零件穿过配合平面的凸出止口与轴伸，在目标件上自动插入阶梯/贯穿圆形避空 `CutoutSlotOp`）；
  - 返回值新增 `clearance_op_id: string | null`、`clearance_op_ids: string[]`。
- **`create_stock_bridge`** 新增可选参数 `auto_envelope?: boolean`、`margin_mm?: number`（默认 `12.0`），自动包裹横向错位的两个目标 `Port` 及其孔组范围并居中落位。

