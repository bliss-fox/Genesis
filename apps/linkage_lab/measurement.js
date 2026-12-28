// One sample holds time, input, output and each moving bar's own directed endpoints.
// A shared hinge can have small constraint residuals. Never average those endpoints.
function endpoints(frame, index) {
  const k = 3 + 4 * index;
  return [frame[k], frame[k + 1], frame[k + 2], frame[k + 3]];
}

function penAt(frame, marker) {
  const [x, y, b, c] = endpoints(frame, marker.bar);
  const u = b - x, v = c - y, d = marker.normal_mm / Math.hypot(u, v);
  return [x + marker.fraction * u - d * v, y + marker.fraction * v + d * u];
}

function pickPen(frame, bar, x, y) {
  const [a, b, c, d] = endpoints(frame, bar);
  const u = c - a, v = d - b, length = Math.hypot(u, v);
  const fraction = ((x - a) * u + (y - b) * v) / (length * length);
  const normal = ((y - b) * u - (x - a) * v) / length;
  return {bar, fraction: clamp(fraction, -10, 10), normal_mm: clamp(normal, -10000, 10000)};
}

function nearestBar(frame, count, x, y) {
  let distance = Infinity, bar = 0;
  for (let i = 0; i < count; i++) {
    const m = pickPen(frame, i, x, y);
    const p = penAt(frame, {bar: i, fraction: clamp(m.fraction, 0, 1), normal_mm: 0});
    const test = Math.hypot(x - p[0], y - p[1]);
    if (test < distance) { distance = test; bar = i; }
  }
  return {distance, bar};
}

function clamp(value, low, high) { return Math.max(low, Math.min(high, value)); }

function exportQuestion(trace, marker, cursor) {
  // JSON.stringify converts -85.0 to -85. Preserve the native sketch tokens:
  // its identity includes integer vs floating-point representation.
  const sketch = trace.sketch_text || JSON.stringify(trace.sketch);
  const time = trace.frames[cursor][0];
  return '{"name":"genesis_observe","arguments":{"sketch":' + sketch +
    ',"measurement":{"tracer":' + JSON.stringify(marker) + '},"times_us":[' + time + ']}}\n';
}

function exportSwingQuestion(trace, begin, end, low, high) {
  // A question contains no claimed results. The engine checks the interval
  // and recomputes each extremum even when it shares an endpoint.
  const time=i=>trace.frames[i][0];
  const width=trace.swing.window_us;
  if(time(end)-time(begin)!==width)throw Error("所选时段不足完整窗口");
  if(JSON.stringify(JSON.parse(trace.sketch_text))!==JSON.stringify(trace.sketch))
    throw Error("草图与复算输入不一致");
  const measurement={swing_window_us:width,swing_from_us:time(begin)};
  const times=[...new Set([begin,low,high,end].sort((a,b)=>a-b))].map(time);
  return '{"name":"genesis_observe","arguments":{"sketch":' + trace.sketch_text +
    ',"measurement":' + JSON.stringify(measurement) + ',"times_us":' + JSON.stringify(times) + '}}\n';
}

function sketchSource(source, sketch) {
  // A v1 sketch contains only flat scalar fields and numeric arrays.
  // Only preserve an object which decodes to the actual sketch from this file.
  const expected = JSON.stringify(sketch);
  for (const match of source.matchAll(/"sketch"\s*:\s*(\{[^{}]*\})/g)) {
    if (match[1].length > 131072) continue;
    if (JSON.stringify(JSON.parse(match[1])) === expected) return match[1];
  }
  return expected;
}

// Imported files are unverified. Display readings only, never their alleged verdicts.
// The strict, full semantic check lives in --revisit-linkage.
function readRecording(doc) {
  const isNumber = n => Number.isFinite(n) && Math.abs(n) < 1e12;
  const point = xy => Array.isArray(xy) && xy.length === 2 && xy.every(isNumber);
  const assert = (ok, reason) => { if (!ok) throw new Error(reason); };
  const basic = "请选择桌面导出的完整试验记录，草图和摘要都不含运动帧。";
  assert(doc?.format === "genesis.linkage.study" && doc.format_version === 1, basic);
  const s = doc.sketch;
  assert(doc.status === "completed" && doc.original_evaluation?.physics_status === "passed"
    && doc.original_evaluation.insufficient_power === false, "这份记录没有完整的可用试算。");
  assert(s?.format === "genesis.linkage" && s.format_version === 1 && typeof s.example === "boolean", basic);
  assert(Number.isInteger(s.steps) && s.steps >= 1 && s.steps <= 20000
    && Number.isInteger(s.step_us) && s.step_us > 0 && s.step_us <= 10000
    && Array.isArray(doc.samples) && doc.samples.length === doc.sample_count && s.steps + 1 === doc.sample_count
    && doc.trajectory?.step_us === s.step_us && doc.trajectory.steps === s.steps, "帧数或时间间隔不一致。");
  assert(Array.isArray(s.pins_mm) && s.pins_mm.length >= 2 && s.pins_mm.length <= 26
    && s.pins_mm.every(point), "草图缺少支点。");
  const index = k => Number.isInteger(k) && k >= 0 && k < s.pins_mm.length;
  assert(Array.isArray(s.bars) && s.bars.length >= 1 && s.bars.length <= 32
    && s.steps*s.bars.length <= 120000
    && s.bars.every(pair => point(pair) && pair.every(index) && pair[0] !== pair[1])
    && Array.isArray(s.fixed) && s.fixed.length > 0 && s.fixed.length <= s.pins_mm.length && s.fixed.every(index)
    && index(s.input) && index(s.output), "无法读取杆件连接。");
  assert([s.width_mm, s.thickness_mm, s.density_kg_m3, s.torque_nm, s.damping_nm_s_per_rad,
    s.gravity_y_m_s2].every(isNumber) && s.width_mm >= .5 && s.width_mm <= 500, "运动参数不全。");
  const bom = doc.bom;
  assert(typeof bom?.bom_version === "string" && bom.bom_version.length < 100 &&
    bom.design_revision === doc.trajectory.revision && Array.isArray(doc.parts_geometry)
    && doc.parts_geometry.length === s.bars.length + 1, "缺少同版 BOM 或几何信息。");
  const parts = new Set(doc.parts_geometry.map(p => p.part_id));
  assert(parts.size === doc.parts_geometry.length, "实体编号重复。");
  for (const side of ["project", "example"]) {
    const example = side === "example";
    const groups = bom[side]?.groups;
    if (example && !s.example && Array.isArray(groups) && !groups.length
        && bom.example.total_instance_count === 0 && bom.example.total_kind_count === 0) continue;
    assert(Array.isArray(groups) && groups.length >= 2 && groups.length <= 36
      && ["加工件", "标准件"].every(cat => groups.some(g => g.category === cat)), "缺少零件类别。");
    let count = 0;
    for (const g of groups) {
      assert(g.is_example === example && Array.isArray(g.rows) && g.kind_count === g.rows.length,
        "BOM 种数与条目不符。");
      let total = 0, planned = 0, unknown = false;
      for (const row of g.rows) {
        assert(row.is_example === example && Array.isArray(row.part_ids)
          && row.instance_count === row.part_ids.length && row.part_ids.every(id => parts.delete(id)),
          "零件归属或实例数量不符。");
        if (row.planned_qty == null) unknown = true;
        else {
          assert(Number.isSafeInteger(row.planned_qty) && row.planned_qty >= 0, "计划数量无效。");
          planned += row.planned_qty;
        }
        total += row.instance_count;
      }
      assert(g.instance_count === total && g.has_unknown_planned_qty === unknown
        && (unknown || g.planned_qty_total === planned), "BOM 汇总与条目不符。");
      count += total;
    }
    assert(count === (s.example === example ? s.bars.length + 1 : 0), "示例与项目用量不一致。");
  }
  assert(!parts.size, "BOM 未覆盖所有实体。");
  const frames = doc.samples.map((sample, i) => {
    assert(sample.time_us === i * s.step_us && isNumber(sample.input_deg) && isNumber(sample.output_deg)
      && Array.isArray(sample.bars_mm) && sample.bars_mm.length === s.bars.length, "时间或杆件读数不完整。");
    const frame = [sample.time_us, sample.input_deg, sample.output_deg];
    for (const line of sample.bars_mm) {
      assert(Array.isArray(line) && line.length === 2 && line.every(point)
        && Math.hypot(line[1][0] - line[0][0], line[1][1] - line[0][1]) > .01, "杆端读数无效。");
      frame.push(...line[0], ...line[1]);
    }
    return frame;
  });
  return {sketch: s, frames, bom};
}
