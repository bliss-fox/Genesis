// The saved record is immutable. The user's reasoning stays in this page unless
// they explicitly save a separate text note. Neither is sent to a model.
const drawings=lab.drawings, original=lab.question, route=drawings[0].reading.route;
const nameOf=i=>"甲乙丙丁戊己"[i];
const ms=us=>us===null ? "—" : String(us/1000);
const brief=q=>"前 "+q.encounters+" 次，每次至少 "+ms(q.min_duration_us)+" ms，在 "+ms(q.finish_by_us)+" ms 内出通道";
const label=s=>el("span",windowText[s],"badge "+s);
const shift=v=>v.every(n=>n===0) ? "原位" :
  char(original.pin)+" ("+v.map(n=>n>0?"+"+n:n).join(", ")+")";
const positionList=drawings[0].reading.positions.map(p=>shift(p.offset_mm)).join("、");
const goalName={passed:"达到",failed:"未达到",not_checked:"未检"};
const requirements=s=>[
  s.min_swing_deg!==undefined?"输出摆幅 ≥ "+s.min_swing_deg+"°":"",
  s.min_input_rotation_deg!==undefined?"输入转角 ≥ "+s.min_input_rotation_deg+"°":""
].filter(Boolean).join("、");
const originalGoal=d=>{
  const t=d.trace, goal=t.original_evaluation.target_status, terms=requirements(t.sketch);
  return "输出摆幅 "+t.output.swing_deg.toFixed(3)+"°，原目标"+
    (terms?" "+terms+"（"+(goalName[goal]||"未检")+"）":"未设置")+"。";
};
let active=0, prior=null, query=original, revealed=false, previews=[];
let cursor=0, animation=0, ink, box;
const selected=()=>drawings[active];

function sketchImage(canvas,s) {
  const {c,width:w,height:h}=surface(canvas);
  const xs=s.pins_mm.map(p=>p[0]), ys=s.pins_mm.map(p=>p[1]);
  const x=Math.min(...xs), y=Math.min(...ys), u=Math.max(...xs), v=Math.max(...ys);
  const k=Math.min((w-34)/(u-x+s.width_mm),(h-38)/(v-y+s.width_mm));
  const points=s.pins_mm.map(([a,b])=>[(a-(x+u)/2)*k+w/2,h/2-(b-(v+y)/2)*k]);
  for (let i=0;i<w;i+=15) line(c,i,0,i,h,"#c0e8e510");
  for (let i=0;i<h;i+=15) line(c,0,i,w,i,"#c0e8e510");
  const r=clamp(k*s.width_mm/2,3,10);
  for (const i of s.fixed) anchor(c,...points[i],r);
  s.bars.forEach(([a,b],i)=>rod(c,points[a],points[b],r,metal[i%metal.length]));
  points.forEach((p,i)=>joint(c,...p,r*.85,s.fixed.includes(i)));
}

function showStructure() {
  const d=selected(), t=d.trace, s=t.sketch;
  const id=nameOf(active);
  text("prediction","我倾向 "+id);
  text("picked","试验与数据　/　"+id+" 图 · "+(active+1)+"-study.json");
  text("structure",id+" 图　/　"+s.bars.length+" 根动杆　·　"+d.loops+" 个独立闭环");
  text("design","原位坐标。每幅缩略图按各自边界缩放，请以表中尺寸为准。");
  nodes("pins",makeTable(["铰点","x / mm","y / mm","约束或作用"],s.pins_mm.map(([x,y],i)=>[
    char(i),x,y,[s.fixed.includes(i)?"固定":"活动",s.input===i?"施加力矩":"",s.output===i?"输出阻尼":""].filter(Boolean).join(" · ")
  ])));
  text("links",s.bars.map((_,i)=>barName(s,i)).join("、")+"。动杆总质量 "+d.mass_g.toFixed(3)+" g。");
  text("material","杆宽 "+s.width_mm+" mm，厚 "+s.thickness_mm+" mm，密度 "+s.density_kg_m3+" kg/m³。"+
    (s.stack?"通孔直径 "+s.stack.bore_diameter_mm+" mm，相邻层净距 "+s.stack.gap_mm+
      " mm，底板和各杆层号 "+s.stack.layers.join("、")+"。按理想转轴试算，未建模销轴或孔壁接触。":"共面无孔。"));
  const m=d.reading.frozen.marker;
  const fit=d.pen_source==="route_fit"?"前段选笔":"记录笔位";
  text("equipment","输入 "+char(s.input)+"，输出 "+char(s.output)+"。"+fit+"在 "+barName(s,m.bar)+
    " 上，沿杆比例 "+m.fraction+"，法向 "+m.normal_mm+" mm。原目标"+(requirements(s)||"未设置")+"。");
  showParts(t.bom);
  const folder="Evidence/"+(active+1)+"/";
  $("record").href=folder+"study.json";
  $("sketch").href=folder+"sketch.json";
  $("native").href=folder+"reading.json";
  const source=(active+1)+"-study.json";
  text("commands",".\\build\\world_viewer\\Genesis.exe --linkage "+source+
    " --window current-window.json\n.\\build\\world\\world_release.exe --revisit-linkage "+source+
    " --window current-window.json\n.\\.venv\\Scripts\\python.exe scripts\\linkage_lab.py ask-window.json --input "+source);
}

function showFrame(index) {
  const {trace,reading}=selected();
  cursor=clamp(index,0,trace.frames.length-1);
  $("cursor").value=cursor;
  text("time",ms(trace.frames[cursor][0])+" ms");
  mechanism($("motion"),trace,cursor,ink,reading.frozen.marker,box,reading.frozen,true,true);
  $("prev").disabled=cursor===0;
  $("next").disabled=cursor===trace.frames.length-1;
}

function pause() {
  cancelAnimationFrame(animation);
  animation=0;
  text("play","▶"); $("play").setAttribute("aria-label","播放");
  text("playing","原位 · 逐帧回放");
}

function play() {
  if (animation) { pause(); return; }
  const trace=selected().trace, last=trace.frames.length-1;
  const start=performance.now(), offset=trace.frames[cursor===last?0:cursor][0];
  function tick(now) {
    showFrame(Math.floor((offset+(now-start)*200)/trace.sketch.step_us));
    if (cursor===last) pause();
    else animation=requestAnimationFrame(tick);
  }
  text("play","Ⅱ"); $("play").setAttribute("aria-label","暂停");
  text("playing","原位 · 0.2 倍速");
  animation=requestAnimationFrame(tick);
}
function seek(i) { pause(); showFrame(i); }
function loadMovie(time) {
  const {trace,reading}=selected(), m=reading.frozen.marker;
  ink=trace.frames.map(f=>penAt(f,m)); box=bounds(trace,ink);
  $("cursor").max=trace.frames.length-1;
  text("letter",nameOf(active)+" 图");
  text("pen",barName(trace.sketch,m.bar)+" 笔点　·　"+trace.sketch.step_us+" µs");
  seek(Math.round(time/trace.sketch.step_us));
}

const limits={late:"晚出",short:"过短",unresolved:"跨门槛",within:"满足"};
function stepReason(s) {
  if (!s.entry_us) return s.diagnostic||"缺少该步长读数";
  const remark=s.band==="outside" ? s.travel_outside_count ?
    "行程内 "+s.travel_outside_count+" 点越界" : "仅包围帧越界" : "带内";
  return [remark,"截止 "+limits[s.deadline],"用时 "+limits[s.duration]].join(" · ");
}
function showIntervals(preview) {
  const lanes=[], rows=[];
  const edge=el("div",null,"edge");
  edge.append(el("span",ms(route.through_us)+" ms"),el("span",ms(route.end_us)+" ms"));
  const lane=(name,middle,end)=>{
    const div=el("div",null,"lane");
    div.append(el("span",name),middle,end); lanes.push(div);
  };
  const part=t=>100*(t-route.through_us)/(route.end_us-route.through_us);
  const range=v=>v ? v.map(ms).join(" – ") : "—";
  lane("位移 / mm",edge,el("span","合看"));
  for (const p of preview.positions) {
    const rail=el("div",null,"rail");
    const offset=shift(p.offset);
    if (!p.encounters.length) rows.push([offset,"—","—","—","—","—","—",label(p.status),p.diagnostic||"没有这组试验"]);
    for (const pair of p.encounters) {
      wire.forEach((key,i)=>{
        const s=pair[key], a=s.entry_us, b=s.exit_us;
        rows.push([offset,pair.number,s.step_us??"—",range(a),range(b),range(s.duration_us),
          a?mm(s.max_offset_mm):"—",label(pair.status),[stepReason(s),pair.diagnostic].filter(Boolean).join(" · ")]);
        if (!a) return;
        const draw=(from,to,style)=>{
          const span=el("span",null,style+" "+pair.status);
          span.style.left=part(from)+"%";
          span.style.width=(part(to)-part(from))+"%";
          span.style.top=(6+14*i)+"px";
          span.title="第 "+pair.number+" 次　"+s.step_us+" µs　"+stepReason(s);
          rail.append(span);
        };
        draw(a[0],b[1],"extent"); draw(a[1],b[0],"core");
      });
    }
    const deadline=el("div",null,"deadline");
    deadline.style.left=part(query.finish_by_us)+"%"; rail.append(deadline);
    lane(offset,rail,label(p.status));
  }
  text("timingHead",nameOf(active)+" 图每次经过的时间");
  nodes("intervals",...lanes);
  nodes("auditTable",makeTable(["位移 / mm","次","步长 µs","入口 ms","出口 ms","用时 ms","横偏 mm","两档合看","本档读数与诊断"],rows));
}

function showSelected() {
  const v=previews[active], d=selected();
  mark("list",active);
  const target=v.positions[0].encounters.at(-1);
  const t=target?.original_step?.exit_us?.[1];
  $("last").disabled=t===undefined;
  $("last").title=t===undefined?"原位没有这次完整的出口读数":"仅定位原位第 "+target.number+" 次出口的后一帧";
  $("last").onclick=()=>seek(t/d.trace.sketch.step_us);
  const why=[];
  if (v.outside) why.push("有越界点");
  if (v.late) why.push("晚出");
  if (v.short) why.push("用时不足");
  if (!v.complete) why.push("有缺口，整题留空");
  if (v.status==="disagreement") why.push("两种步长判断不同");
  if (v.status==="unresolved") why.push("采样区间跨门槛");
  if (v.status==="within_samples") {
    why.push("截止前剩 "+ms(query.finish_by_us-v.last)+" ms",
      "最短用时多 "+ms(v.shortest-query.min_duration_us)+" ms");
  }
  text("margin",nameOf(active)+" 图　"+why.join("，"));
  text("meaning",originalGoal(d)+" 原位输入功 "+d.input_j.toPrecision(5)+" J。");
  showIntervals(v);
}

function selectDrawing(i) {
  const time=revealed ? selected().trace.frames[cursor][0] : route.through_us;
  active=i; mark("options",i); showStructure();
  if (revealed) { loadMovie(time); showSelected(); }
}

function showList() {
  const changed=query.finish_by_us!==original.finish_by_us || query.min_duration_us!==original.min_duration_us ||
    query.encounters!==original.encounters;
  $("limitTime").value=ms(query.finish_by_us);
  $("minimumTime").value=ms(query.min_duration_us);
  $("badTime").hidden=true;
  text("evidence",changed?"试读新条件 · 仅重读已有区间，导出后在本机复核":"原题 · 来自本机双步长复算");
  previews=drawings.map(d=>timePreview(d.reading,query));
  const viable=previews.flatMap((p,i)=>p.status==="within_samples"?[nameOf(i)]:[]);
  text("status",viable.length?"样本内满足　"+viable.join("、"):"没有图能确认满足全部条件");
  // A number field can commit on pointer-down, before the chosen row's click.
  // Keep every click target mounted while updating the readings.
  previews.forEach((v,i)=>{
    const cells=$("list").children[i].children;
    [ms(v.last),ms(v.shortest),v.complete?v.peak.toFixed(4):"—",windowText[v.status]]
      .forEach((value,k)=>{ cells[k+1].textContent=value; });
    cells[1].className=v.late?"short":"";
    cells[2].className=v.short?"short":"";
    cells[3].className=v.outside?"short":"";
    cells[4].className="badge "+v.status;
  });
  showSelected();
}

function readInputs() {
  query={...original,finish_by_us:Number($("finish").value),min_duration_us:Number($("minimum").value),
    encounters:Number($("count").value)};
  showList();
}
function editTime(input,range) {
  if (!input.value || !input.validity.valid) {
    text("badTime","未应用，读数与导出仍沿用上一次条件。请输入 "+input.min+" 到 "+input.max+" ms 之间的值，最多三位小数。");
    $("badTime").hidden=false;
    return;
  }
  const us=Math.round(input.valueAsNumber*1000);
  range.value=us;
  readInputs();
}
function reset() {
  query=original;
  $("finish").value=query.finish_by_us;
  $("minimum").value=query.min_duration_us;
  $("count").value=query.encounters;
  showList();
}
function reveal(save) {
  if (save) prior={index:active,note:$("before").value.trim()};
  text("prior",prior?"看读数前，我倾向 "+nameOf(prior.index)+" 图":"直接看了读数");
  text("priorNote",prior?.note||"没有留下事前文字。");
  $("forecast").hidden=true; $("after").hidden=false;
  revealed=true;
  loadMovie(route.through_us); reset();
  $("finish").focus({preventScroll:true});
  if ($("list").getBoundingClientRect().bottom>innerHeight) $("after").scrollIntoView({block:"start"});
}

function savePersonal() {
  const lines=["Genesis · 个人手记",positionList+" / mm","原题　"+brief(original)];
  if (!revealed) lines.push("尚未揭开读数。当前倾向 "+nameOf(active)+" 图。",$("before").value);
  else {
    lines.push($("prior").textContent,prior?.note||"","当前试读　"+brief(query));
    drawings.forEach((d,i)=>lines.push(nameOf(i)+" 图　"+d.trace.experiment_fingerprint+"　原题 "+
      windowText[d.reading.status]+"　当前 "+windowText[previews[i].status]));
  }
  lines.push("当前查看 "+nameOf(active)+" 图　"+selected().trace.experiment_fingerprint,
    "此刻想法",$("change").value,"仅限已记录的样本。本手记不改变试验。");
  download("\ufeff"+lines.join("\r\n"),"text/plain;charset=utf-8","my-choice.txt");
}
function saveQuestion(asTool) {
  const request=asTool?{name:"genesis_inspect",arguments:{source:"selected",window:query}}:query;
  download(JSON.stringify(request,null,2),"application/json",asTool?"ask-window.json":"current-window.json");
}

function setup() {
  const sample=drawings[0].trace.sketch;
  text("class",sample.example?"示例 · 仿真":"项目 · 仿真");
  text("prompt","笔点要穿过 "+route.travel_mm+" mm 的通道，横偏不超过 ±"+route.band_mm/2+
    " mm。看 "+ms(route.through_us)+" ms 之后的"+brief(original)+"。");
  text("where","检查位置（mm）　"+positionList+"。各图输入力矩、输出阻尼和重力相同。");
  text("case",sample.step_us+" / "+sample.step_us/2+" µs　·　"+drawings[0].reading.positions.length+" 个位置");
  text("sample","记录至 "+ms(route.end_us)+" ms");
  text("goals",positionList+" mm。各图用记录中的原笔位。原题与当前试读分别记录。回放只显示原位，横偏计入包围帧。");
  text("rule","通道中心 ("+route.center_mm.join(", ")+") mm，方向 "+route.direction_deg+
    "°。输入力矩 "+route.torque_nm+" N·m，输出阻尼 "+route.damping_nm_s_per_rad+
    " N·m·s/rad，重力分量 "+route.gravity_y_m_s2+" m/s²。位移 "+positionList+" mm。");
  $("options").style.setProperty("--n",drawings.length);
  $("options").style.setProperty("--small",drawings.length===4?2:Math.min(3,drawings.length));
  const resize=new ResizeObserver(entries=>{
    for (const {target} of entries) {
      if (target===$("motion")) { if (revealed) showFrame(cursor); }
      else sketchImage(target,drawings[Number(target.dataset.index)].trace.sketch);
    }
  });
  nodes("options",...drawings.map((d,i)=>{
    const b=button("",()=>selectDrawing(i)), s=d.trace.sketch;
    b.className="drawing";
    const canvas=el("canvas"); canvas.dataset.index=i;
    const caption=s.stack?"通孔 "+s.stack.bore_diameter_mm+" mm":s.bars.length+" 根动杆 · "+d.loops+" 闭环";
    const title=el("b");
    title.append(el("span",nameOf(i),"key"),caption);
    b.append(canvas,title,
      el("small",d.mass_g.toFixed(2)+" g　·　输出 "+char(s.output)));
    resize.observe(canvas);
    return b;
  }));
  nodes("list",...drawings.map((_,i)=>{
    const row=button("",()=>selectDrawing(i)); row.className="listrow";
    row.append(el("span",nameOf(i),"key"),el("span"),el("span"),el("span"),el("span"));
    return row;
  }));
  resize.observe($("motion"));
  selectDrawing(0);
  $("before").autocomplete="off"; $("change").autocomplete="off";
  $("personal").onclick=savePersonal;
  $("back").onclick=()=>$(revealed?"after":"options").scrollIntoView({block:"start"});
  $("windowFile").onclick=()=>saveQuestion(false);
  $("tool").onclick=()=>saveQuestion(true);
  const agrees=drawings.every(({reading})=>{
    const a=timePreview(reading,original);
    return a.status===reading.status && a.positions.every((p,i)=>{
      const row=reading.positions[i];
      return p.status===row.status && p.encounters.every((e,j)=>e.status===row.encounters[j].status);
    });
  });
  if (!agrees) {
    nodes("forecast",el("h2","未检 · 试读与原题不一致"),el("p","请用原始记录和节拍题在本机复查。"));
    return;
  }
  // Keep integer microsecond thresholds exact even for non-grid user files.
  const span=route.end_us-route.through_us;
  $("finish").min=route.through_us+1; $("finish").max=route.end_us;
  $("minimum").max=span;
  for (const [field,slider] of [["limitTime","finish"],["minimumTime","minimum"]]) {
    const input=$(field), range=$(slider);
    range.step=1;
    range.oninput=()=>{
      // Keep a pointer drag legible. Typed values retain microsecond precision.
      const nearest=Math.round(Number(range.value)/1000)*1000;
      range.value=clamp(nearest,Number(range.min),Number(range.max));
      readInputs();
    };
    range.onkeydown=e=>{
      if (!["ArrowLeft","ArrowDown","ArrowRight","ArrowUp"].includes(e.key)) return;
      e.preventDefault();
      const sign=["ArrowRight","ArrowUp"].includes(e.key)?1:-1;
      range.value=clamp(Number(range.value)+sign*(e.shiftKey?10000:1000),Number(range.min),Number(range.max));
      readInputs();
    };
    input.step=.001; input.min=ms(Number(range.min)); input.max=ms(Number(range.max));
    input.onchange=()=>editTime(input,range);
    input.onkeydown=e=>{
      if (e.key==="Enter") { e.preventDefault(); editTime(input,range); }
    };
  }
  for (let i=1;i<=original.encounters;i++) $("count").add(new Option("前 "+i+" 次",i));
  $("guess").onclick=()=>reveal(true); $("skip").onclick=()=>reveal(false);
  $("play").onclick=play; $("prev").onclick=()=>seek(cursor-1); $("next").onclick=()=>seek(cursor+1);
  $("cursor").oninput=()=>seek(Number($("cursor").value));
  $("count").onchange=readInputs;
  $("reset").onclick=reset;
  document.addEventListener("visibilitychange",()=>{ if (document.hidden && revealed) pause(); });
}
setup();
