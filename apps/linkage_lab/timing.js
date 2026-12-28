// Preview only. All intervals, offsets, pairs and band observations are
// immutable native readings. Re-submit the exported question to verify it.
const windowText = {
  within_samples:"样本内满足", missed:"不满足", unresolved:"跨门槛",
  disagreement:"步长分歧", not_checked:"未检"
};
function combineWindow(items) {
  if (!items.length) return "not_checked";
  for (const status of ["not_checked","disagreement","unresolved","missed"])
    if (items.some(r=>r.status===status)) return status;
  return items.every(r=>r.status==="within_samples") ? "within_samples" : "not_checked";
}

function checkStep(data, q) {
  if (!data?.exit_us || !data.duration_us || !["inside","outside"].includes(data.band))
    return {...data,status:"not_checked"};
  const [a,b]=data.exit_us, [short,long]=data.duration_us;
  const deadline=b<=q.finish_by_us ? "within" : a>q.finish_by_us ? "late" : "unresolved";
  const duration=short>=q.min_duration_us ? "within" : long<q.min_duration_us ? "short" : "unresolved";
  let status="within_samples";
  if (data.band==="outside" || deadline==="late" || duration==="short") status="missed";
  else if (deadline==="unresolved" || duration==="unresolved") status="unresolved";
  return {...data,status,deadline,duration};
}

function checkPair(item, q) {
  const a=checkStep(item.original_step,q), b=checkStep(item.smaller_step,q);
  let status=a.status;
  if (item.status==="not_checked") status="not_checked";
  else if (a.band && b.band && a.band!==b.band) status="disagreement";
  else if (!a.exit_us || !b.exit_us) status="not_checked";
  else if (a.deadline!==b.deadline || a.duration!==b.duration) status="disagreement";
  return {status,number:item.number,original_step:a,smaller_step:b,
    diagnostic:status==="not_checked" ? item.diagnostic : undefined};
}

function timePreview(reading, q) {
  const positions=reading.positions.map(r=>{
    const encounters=r.encounters.slice(0,q.encounters).map(item=>checkPair(item,q));
    const status=encounters.length===q.encounters ? combineWindow(encounters) : "not_checked";
    return {offset:r.offset_mm,encounters,status,diagnostic:r.diagnostic};
  });
  const status=combineWindow(positions);
  const steps=positions.flatMap(p=>p.encounters.flatMap(s=>[s.original_step,s.smaller_step]));
  const measured=steps.filter(s=>s.exit_us);
  const complete=measured.length===2*positions.length*q.encounters && status!=="not_checked";
  return {positions,status,
    last:complete ? Math.max(...measured.map(s=>s.exit_us[1])) : null,
    shortest:complete ? Math.min(...measured.map(s=>s.duration_us[0])) : null,
    peak:complete ? Math.max(...measured.map(s=>s.max_offset_mm)) : null,
    late:measured.some(s=>s.deadline==="late"), short:measured.some(s=>s.duration==="short"),
    outside:measured.some(s=>s.band==="outside"), complete};
}
