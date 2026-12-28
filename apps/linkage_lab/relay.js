// Both drawings use the same camera, physical time and deviation scale.
// The only mode with two clocks is explicitly labelled "各看峰值".
const {route, designs} = lab;
const labels = ["甲", "乙"];
const shifts = designs[0].option.positions.map(r=>r.offset_mm[0]);
const steps = designs[0].recordings.slice(0,2).map(t=>t.sketch.step_us);
const penLabel = m => "BC "+(100*m.fraction).toFixed(3)+"%　"+(m.normal_mm>=0?"+":"")+m.normal_mm+" mm";
const clock = us => (us/1000).toFixed(1)+" ms";
const fitTime = us => Math.round(us/steps[resolution]);
const side = value => value > 0 ? "右移" : "左移";
let shift=1, policy=0, resolution=0, encounter=0;
let cursor=0, animation=0, separate=false, sheets=[], box=[], scale;
let last=0;
const cards = designs.map((_,i)=>{
  const node=$("pair").content.firstElementChild.cloneNode(true);
  const part=name=>node.querySelector("."+name);
  part("machine").setAttribute("aria-label",labels[i]+"图的机构和笔迹");
  part("plot").setAttribute("aria-label",labels[i]+"图放大的横向偏差");
  part("plot").onpointerdown=e=>{
    const x=e.clientX-e.currentTarget.getBoundingClientRect().x;
    const pick=sheets[i].points.reduce((a,b)=>Math.abs(b.x-x)<Math.abs(a.x-x)?b:a);
    seek(pick.index);
  };
  part("focus").onclick=()=>seek(fitTime(sheets[i].pass.peak_us));
  $("desks").append(node);
  return part;
});

function draw(){
  for (const [i,s] of sheets.entries()){
    const t=separate ? fitTime(s.pass.peak_us) : cursor;
    const part=cards[i];
    mechanism(part("machine"),s.trace,t,s.ink,s.marker,box,route,true,true);
    s.points=profile(part("plot"),s.trace,t,s.ink,route,s.pass,scale);
    part("stamp").textContent=clock(s.trace.frames[t][0]);
    const at=s.points[t-s.points[0].index];
    const v=part("excess");
    v.textContent=at ? (at.inside?"此帧 ":"边界帧 ")+at.deviation.toFixed(5)+" mm" : "此帧在选段外";
    v.classList.toggle("bad",Boolean(at?.bad));
  }
  $("cursor").disabled=separate;
  $("cursor").value=cursor;
  text("clock",separate ? "各自峰值" : clock(cursor*steps[resolution]));
  $("together").setAttribute("aria-pressed",String(!separate));
  $("separate").setAttribute("aria-pressed",String(separate));
  $("prev").disabled=$("next").disabled=separate;
}

function stop(){
  cancelAnimationFrame(animation); animation=0;
  text("play","▶"); $("play").setAttribute("aria-label","播放");
}

function seek(i){
  stop(); separate=false;
  cursor=clamp(i,0,last); draw();
}

function startTime(){
  return fitTime(Math.min(...sheets.map(s=>s.pass.start_us)));
}

function play(){
  if(animation){ stop(); return; }
  if(separate) cursor=startTime();
  separate=false;
  if(cursor===last) cursor=0;
  const from=cursor, begin=performance.now(), speed=Number($("rate").value);
  text("play","Ⅱ"); $("play").setAttribute("aria-label","暂停");
  const tick=now=>{
    const elapsed=Math.max(0,now-begin)*1000*speed;
    cursor=Math.min(last,from+Math.floor(elapsed/steps[resolution]));
    draw();
    if(cursor===last) stop(); else animation=requestAnimationFrame(tick);
  };
  animation=requestAnimationFrame(tick);
}

function readings(){
  const rows=[];
  for (const [i,s] of sheets.entries()){
    const part=cards[i];
    const pass=s.pass, sk=s.trace.sketch;
    part("label").textContent=labels[i]+"　"+(i?"改稿":"原稿");
    part("location").textContent="C ("+sk.pins_mm[2].join(", ")+") mm";
    part("stylus").textContent=penLabel(s.marker);
    part("measure").replaceChildren(badge(pass.status),pass.status==="not_checked"?"已见":"峰值",
      el("b",pass.max_offset_mm.toFixed(5)),"mm");
    part("flags").replaceChildren(...s.passes.map((p,k)=>{
      const flag=badge(p.status);
      flag.textContent="第"+(k+1)+"次 "+flag.textContent;
      return flag;
    }));
    part("focus").textContent="定位 "+clock(pass.peak_us)+" ↑";
    $("record"+i).href=s.trace.file;
    $("trial"+i).href="Evidence/"+(s.exchanged?"cross-":"route-")+(i?"relay":"ink")+"/study.json";
    showParts(s.trace.bom,"parts"+i,"bom"+i);
    for (const [k,p] of s.passes.entries()){
      const jump=button(clock(p.peak_us),()=>{
        if(k!==encounter){ encounter=k; refresh(); }
        seek(fitTime(p.peak_us)); $("desks").scrollIntoView({block:"center"});
      });
      const status=p.diagnostic|| (p.peak_in_travel?"行程内":"包围帧");
      rows.push([labels[i]+" · "+(k+1),clock(p.start_us)+" – "+clock(p.end_us),badge(p.status),
        p.max_offset_mm.toFixed(6),p.travel_peak_mm==null?"未检":p.travel_peak_mm.toFixed(6),
        status,jump,badge(s.row.pairs[k]||"not_checked")]);
    }
  }
  nodes("history",makeTable(["图 / 次","经过时段","本步长","含包围帧 mm","行程内 mm","峰值位置或诊断","峰值时刻","两步长合看"],rows));
  const d=shifts[shift];
  const where=d ? "D "+side(d)+" "+Math.abs(d).toFixed(2)+" mm" : "D 保持原位";
  const names=sheets.map((s,i)=>labels[i]+(s.pass.status==="not_checked"?"没走完":meanings[s.pass.status]));
  text("summary",where+"，第"+(encounter+1)+"次经过　·　"+names.join("，")+"。");
  let why;
  if (policy) {
    const receiver=policy===1?"乙":"甲";
    why=receiver+"图沿用另一张图的笔位，在 D 不动时也越界了。这一组保留读数，无法把越界归因于支座位移。";
  } else if (d && Math.abs(d)<1){
    why="两图各自在原支座位置选笔，再锁住笔位挪 D。乙图在这里有两次完整经过留在带内。试试把位移加到 1 mm。";
  } else if(d){
    why="位移加大后，乙图也越界了。这里仅检查几个离散位置，不能据此确定支座的允许公差。";
  } else {
    why="甲图第二次经过时记录结束了。乙图已完整走完两次。换成相同笔位，看看只改机构还会得到怎样的笔迹。";
  }
  if(sheets.some(s=>s.pass.status==="not_checked")) why+=" 未完成段的数字只表示截至当前记录末尾的最大读数。";
  text("interpretation",why);
  const goals=sheets.map((s,i)=>{
    const e=s.trace.original_evaluation;
    return labels[i]+" "+s.trace.output.swing_deg.toFixed(3)+"°"+(e.target_status==="failed"?" 未达标":" 目标状态 "+e.target_status);
  });
  text("goal","原目标为输出角跨度至少 90°。当前整段试算　"+goals.join("　/　")+"。");
}

function refresh(keepTime){
  stop();
  mark("shift",shift); mark("policy",policy); mark("step",resolution); mark("encounter",encounter);
  sheets=designs.map((d,i)=>{
    const trace=d.recordings[2*shift+resolution];
    const exchanged=policy!==0 && policy!==i+1;
    const opt=exchanged?d.cross:d.option;
    const marker=opt.frozen.marker, row=opt.positions[shift];
    const passes=row[wire[resolution]].passes;
    const ink=trace.frames.map(f=>penAt(f,marker));
    return {trace,marker,row,exchanged,ink,passes,pass:passes[encounter],bounds:bounds(trace,ink)};
  });
  box=sheets[0].bounds.map((a,j)=> (j<2?Math.min:Math.max)(a,sheets[1].bounds[j]));
  scale=Math.max(...sheets.map(s=>s.pass.max_offset_mm))*1.06;
  last=sheets[0].trace.frames.length-1;
  $("cursor").max=last;
  if(keepTime!=null) cursor=clamp(fitTime(keepTime),0,last);
  else {
    const start=Math.max(...sheets.map(s=>s.pass.start_us));
    const end=Math.min(...sheets.map(s=>s.pass.end_us));
    cursor=start<end ? fitTime((start+end)/2) : startTime();
  }
  readings(); draw();
}

function setup(){
  for (const i of [0,1]){
    const label=el("h3",labels[i]+"图　/　当前支座位置");
    const section=el("div"), body=el("div");
    section.id="bom"+i; body.id="parts"+i;
    const details=el("details");
    details.open=true; details.append(el("summary"),body);
    section.append(label,details); $("boms").append(section);
  }
  const rows=designs.map(({fit},i)=>[labels[i],penLabel(fit.marker),fit.evaluations,
    clock(fit.start_us)+" – "+clock(fit.end_us),fit.prefix_peak_mm.toFixed(6)+" mm"]);
  nodes("fit",makeTable(["图","固定笔位","候选次数","用于选笔的区间","含两侧帧峰值"],rows));
  text("conditions","通道中心 ("+route.center_mm.map(v=>v.toFixed(8)).join(", ")+") mm。扭矩 "+
    route.torque_nm+" N·m，输出阻尼 "+route.damping_nm_s_per_rad+" N·m·s/rad，重力 "+
    route.gravity_y_m_s2+" m/s²。各记录均从静止起算，观察到 "+clock(route.end_us)+"。");
  switcher("shift",shifts.map(shiftText),i=>{ shift=i; refresh(); });
  switcher("policy",["各自选笔","都用甲笔位","都用乙笔位"],i=>{ policy=i; refresh(); });
  switcher("step",steps.map(s=>s+" µs"),i=>{
    const us=cursor*steps[resolution]; resolution=i; refresh(us);
  });
  switcher("encounter",["后段第 1 次","后段第 2 次"],i=>{ encounter=i; refresh(); });
  $("play").onclick=play;
  $("rate").onchange=()=>{if(animation){ stop(); play(); }};
  $("together").onclick=()=>seek(cursor);
  $("separate").onclick=()=>{stop(); separate=true; draw();};
  $("prev").onclick=()=>seek(cursor-1);
  $("next").onclick=()=>seek(cursor+1);
  $("cursor").oninput=e=>seek(Number(e.target.value));
  $("reset").onclick=()=>{
    shift=1; policy=resolution=encounter=0; separate=false; $("rate").value=".2"; refresh();
  };
  window.addEventListener("keydown",e=>{
    if(e.target.matches("input,select,button,a,summary")||e.altKey||e.ctrlKey||e.metaKey) return;
    if(e.key==="ArrowRight"||e.key==="ArrowLeft"){
      e.preventDefault();
      if(!separate) seek(cursor+(e.key==="ArrowRight"?1:-1));
    } else if(e.code==="Space"){ e.preventDefault(); play(); }
  });
  document.addEventListener("visibilitychange",()=>{if(document.hidden) stop();});
  refresh();
  new ResizeObserver(draw).observe($("desks"));
}
setup();
