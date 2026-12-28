const $ = id => document.getElementById(id);
const lab = JSON.parse($("data").textContent);
$("data").remove();
const wire = ["original_step", "smaller_step"];
const names = ["原笔位", "只看首段", "两端多看一帧"];
const descriptions = ["前半程找直线", "比较首段峰值", "入口、出口各扩一帧"];
const meanings = {inside:"带内", outside:"越界", reversed:"反向", not_checked:"未检", disagreement:"分歧"};
const char = index => String.fromCharCode(65 + index);
const steps = lab.traces.slice(0,2).map(t => t.sketch.step_us);
const shifts = lab.options[0].positions.map(row => row.offset_mm[0]);
const shiftText = n => n === 0 ? "原位" : (n>0 ? "+" : "−") + Math.abs(n).toFixed(2);
const mm = n => n.toFixed(6);
const pct = marker => (100*marker.fraction).toFixed(2) + "%";
const barName = (sketch,i) => sketch.bars[i].map(char).join("");
const text = (id,value) => { $(id).textContent = value; };
const mono = n => String(Number(n.toFixed(2)));
const printable = v => (typeof v === "string" && v.trim()) || Number.isFinite(v) ? String(v) : "待确认";
const nodes = (target,...items) => $(target).replaceChildren(...items);
function el(tag, value, cls) {
  const node = document.createElement(tag);
  if (value != null) node.textContent = value;
  if (cls) node.className = cls;
  return node;
}
function button(value, fn) {
  const node = el("button",value);
  node.onclick = fn;
  return node;
}
function switcher(id, values, select) {
  nodes(id, ...values.map((v,i) => button(v, () => select(i))));
}
function mark(id, index) {
  Array.from($(id).children).forEach((b,i) => b.setAttribute("aria-pressed", String(i === index)));
}
function number(id, value, unit) {
  nodes(id,document.createTextNode(value),el("small"," "+unit));
}
function reportWarning(message = "") {
  text("warning",message);
  $("warning").hidden = !message;
}

let trace, marker, selected, cursor=0, pen=[], map, box, points=[];
let option=0, shift=0, resolution=0, encounter=0, guess="", imported=false, loose=false;
let trail=true, animation=0, playEnd=0;
const chosen = () => lab.options[option];
const frozen = () => chosen().frozen;
const position = () => chosen().positions[shift];
const checks = () => position()[wire[resolution]].passes;
const pairStatus = () => position().pairs[encounter];
const badge = code => el("span",meanings[code],"badge "+code);
const title = () => shift === 0 ? "原支点 D" : "D "+shiftText(shifts[shift])+" mm";
const penTitle = () => barName(trace.sketch,marker.bar)+" · "+pct(marker)+" · 偏距 "+(+marker.normal_mm.toFixed(4))+" mm";

function prepareTrace(fit) {
  pen = trace.frames.map(f => penAt(f,marker));
  if (fit) box = bounds(trace,pen);
}
function draw() {
  map = mechanism($("view"), trace, cursor, pen, marker, box, loose ? null : frozen(), trail);
  const [us, angle, output] = trace.frames[cursor];
  $("cursor").value = cursor;
  text("time", (us/1000).toFixed(2)+" ms");
  text("index",(cursor+1)+" / "+trace.frames.length);
  text("reading","输入 "+angle.toFixed(2)+"°　输出 "+output.toFixed(2)+"°");
  if (!loose) {
    points = profile($("plot"),trace,cursor,pen,frozen(),selected);
    const at=points[cursor-points[0].index];
    text("deviation",at ? (at.inside?"此帧横偏 ":"边界帧横偏 ")+mm(at.deviation)+" mm" : "横偏放大 · 当前帧在段外");
    $("deviation").style.color=at?.bad?"var(--red)":"";
  } else {
    text("px",+pen[cursor][0].toFixed(5)); text("py",+pen[cursor][1].toFixed(5));
  }
  text("queryText","杆 "+penTitle()+"。在 "+mono(us/1000)+" ms 读取笔尖和输出角。");
}
function stop() {
  cancelAnimationFrame(animation); animation=0;
  text("play","▶"); $("play").setAttribute("aria-label","播放");
}
function seek(index) {
  stop(); cursor=clamp(index,0,trace.frames.length-1); draw();
}
function play(start, end, rate) {
  stop();
  cursor=start;
  const time = performance.now(), step = trace.sketch.step_us;
  playEnd=end;
  text("play","Ⅱ"); $("play").setAttribute("aria-label","暂停");
  function tick(now) {
    const elapsed = Math.max(0,now-time);
    cursor = Math.min(playEnd,start+Math.floor(elapsed*1000*rate/step));
    draw();
    if (cursor >= playEnd) stop(); else animation=requestAnimationFrame(tick);
  }
  animation=requestAnimationFrame(tick);
}
function toggleRun() {
  if (animation) { stop(); return; }
  const last = trace.frames.length-1;
  play(cursor>=last ? 0 : cursor,last,Number($("speed").value));
}
function showResult() {
  const s=trace.sketch;
  const swing=el("strong");
  if (imported) {
    swing.textContent=String(trace.frames.length)+" 帧";
    nodes("target",el("small","本地文件"),swing,el("span","仅查看 · 尚未复算"));
  } else {
    swing.textContent=trace.output.swing_deg.toFixed(2)+"°";
    swing.append(el("i"," / "+s.min_swing_deg+"°"));
    const status=trace.original_evaluation.target_status;
    nodes("target",el("small","实际输出角跨度 / 原目标"),swing,
      el("span",status==="failed"?"原目标未达到":status==="passed"?"原目标已达到":"原目标未检"));
  }
  text("signal",(s.example?"示例":"项目")+(imported?" · 未复算":" · 试算记录"));
  text("scope",s.bars.length+" 杆　/　"+(s.step_us*s.steps/1e6)+" s");
  $("cursor").max=trace.frames.length-1;
  text("evidenceTag",(imported?"本地记录 · 未复算":"Chrono "+trace.backend.version+" · 逐帧回放")+
    "　/　"+s.step_us+" µs　/　"+(s.example?"示例 ":"项目 ")+printable(trace.bom.bom_version));
  text("facts","输入 "+char(s.input)+"　"+s.torque_nm+" N·m，输出 "+char(s.output)+"　"+s.damping_nm_s_per_rad+
    " N·m·s/rad，重力 "+s.gravity_y_m_s2+" m/s²。杆宽 "+s.width_mm+" mm，厚度 "+s.thickness_mm+" mm。");
  $("controlled").hidden=loose; $("free").hidden=!loose;
  $("compare").hidden=imported; $("window").hidden=imported;
  $("downloads").hidden=imported; $("history").hidden=imported; $("private").hidden=!imported;
  document.querySelectorAll("nav a[href='#compare'],nav a[href='#window']").forEach(a=>a.hidden=imported);
  text("serial",imported?"01":"03");
  text("slug",imported?"我的记录　/　"+(s.example?"示例":"项目"):"手画机构　/　示例 01");
  text("title",imported?"换个位置，再看一次。":"没摆够 90°，换个问题呢？");
  text("subtitle",imported?"选择一根杆，拖动虚拟笔，留下自己的观察。这里只读取样本，尚未用引擎复算。":
    "把一支笔放在连杆上。它能走完 30 mm，始终留在 0.50 mm 宽的通道里吗？");
  if (!imported) $("motion").href=trace.file;
  showParts(trace.bom);
}

function refreshPanel() {
  const r=selected, other=position()[wire[1-resolution]].passes[encounter];
  const result=pairStatus(), incomplete=r.status==="not_checked";
  const atEdge=!r.peak_in_travel;
  text("position",title()); text("marker",penTitle());
  const state=result==="disagreement"?"分歧 · 本步"+meanings[r.status]:meanings[result];
  text("label",state); $("label").className="badge "+result;
  number("peak",mm(r.max_offset_mm),"mm");
  $("margin").style.color=incomplete?"var(--muted)":r.margin_mm<0?"var(--red)":"var(--teal)";
  text("marginLabel",incomplete?"行程未完成":r.margin_mm>=0?"本步剩余宽度（单侧）":"本步超出");
  if (incomplete) text("margin","未检");
  else number("margin",Math.abs(r.margin_mm*1000).toFixed(3),"µm");
  const inside = r.travel_outside_count+" 帧越界";
  let detail=(atEdge?"峰值在边界包围帧。":"允许 ±"+(frozen().band_mm/2)+" mm。")+
    "行程内 "+r.travel_sample_count+" 帧，"+inside+"。";
  if (incomplete) detail="记录结束时尚未越过出口。本段未检，图上只显示已记录的位置。";
  else if (result==="disagreement") detail+=(steps[1-resolution])+" µs 下为"+meanings[other.status]+"，峰值 "+mm(other.max_offset_mm)+" mm。";
  else detail+="两步长一致。";
  text("detail",detail);
  text("segment",encounter?"返回完整行程":"看未走完的一段");
  $("segment").hidden=checks().length<2;
  const ask=!guess && option===0 && shift===0 && encounter===0;
  $("guess").hidden=!ask; $("finding").hidden=ask;
  let answer, next, label;
  if (incomplete) {
    answer="这次进入通道后，1.3 秒的记录就结束了。把观察窗延长，才能检查更多完整行程。";
    next=()=>{ $("audit").open=true; $("audit").scrollIntoView(); };
    label="查看 2.6 秒的对照";
  } else if (result==="disagreement") {
    answer="两种步长给出了不同判断。入口外侧多包住一帧，就可能改变结果。行程内的读数另列。";
    label="两端各多看一帧，再选笔";
    next=()=>select(2,2,resolution);
  } else if (shift===3) {
    answer="把位移加大到 +0.20 mm，三支笔在后段第一次完整经过时都越界。这条结果限定了刚才的发现。";
    label="把支点和笔放回原位"; next=()=>select(0,0,resolution);
  } else if (option===2) {
    answer="原位和 ±0.05 mm 的三次完整经过都在带内。末尾各有一次没走完。这还不足以给出加工公差。";
    label="再挪远一点　D +0.20 mm"; next=()=>select(2,3,resolution);
  } else if (option===0 && shift===1) {
    const pre=guess==="inside"?"你猜还在带内。":guess==="outside"?"你猜会越界。":"";
    answer=pre+"D 向右挪了 0.05 mm，偏差越过边界。试着只挪笔，不再改动机构。";
    label="沿杆换到 65.03%"; next=()=>select(1,1,resolution);
  } else if (option===1) {
    answer="从原稿首次行程选出的笔位在这里留在带内。把支点往相反方向挪，还能复现吗？";
    label="换个方向　D −0.05 mm"; next=()=>select(1,2,0);
  } else {
    answer="同一个笔位，换一个支点位置。观察每一段的最大偏差，注意剩余空间只有多少。";
    label="向右挪 0.05 mm"; next=()=>select(0,1,resolution);
  }
  text("answer",answer); text("advance",label); $("advance").onclick=next;
  mark("moves",shift); mark("step",resolution); mark("pens",option);
  text("changeNote",penTitle()+"。支点"+(shift?"移至 ("+trace.sketch.pins_mm[lab.pin].join(", ")+") mm":"保持原位")+
    "，其余条件相同。"+(shift?"相邻杆的尺寸和惯量也随之改变。":""));
}

function select(penIndex, support, fine, pass=0) {
  stop(); reportWarning();
  imported=false; loose=false; option=penIndex; shift=support; resolution=fine; encounter=pass;
  trace=lab.traces[2*shift+resolution];
  marker={...frozen().marker}; selected=checks()[encounter];
  cursor=(selected.first_outside_us??selected.peak_us)/trace.sketch.step_us;
  prepareTrace(true);
  showResult(); refreshPanel(); draw();
}

function setFree() {
  stop(); loose=true; showResult();
  nodes("bar", ...trace.sketch.bars.map((_,i) => {
    const opt=el("option",barName(trace.sketch,i)); opt.value=i; return opt;
  }));
  text("back",imported?"回到示例 ↗":"恢复原笔位 ↗");
  mark("pens",-1);
  if (!imported) text("changeNote","当前为自由换笔。选择任一笔位或支点，回到原始对照。");
}
function freePen(target, fit=false) {
  if (!loose) setFree();
  marker=target;
  $("bar").value=marker.bar;
  $("fraction").value=marker.fraction;
  $("normal").value=marker.normal_mm;
  prepareTrace(fit); draw();
}
function numberChanged() {
  const f=$("fraction"), n=$("normal");
  for (const box of [f,n]) if (!Number.isFinite(box.valueAsNumber) || !box.reportValidity()) {
    box.value=box===f ? marker.fraction : marker.normal_mm;
    return;
  }
  freePen({bar:Number($("bar").value),fraction:f.valueAsNumber,normal_mm:n.valueAsNumber},true);
}
function screenPoint(evt, canvas) {
  const r=canvas.getBoundingClientRect();
  return [evt.clientX-r.left, evt.clientY-r.top];
}
function penDrag(e) {
  const canvas=$("view"), pos=screenPoint(e,canvas), xy=map.world(...pos);
  const frame=trace.frames[cursor];
  if (e.type==="pointerdown") {
    if (e.button!==0) return;
    const [x,y]=map.screen(...pen[cursor]);
    const onPen=Math.hypot(pos[0]-x,pos[1]-y)<15;
    const near=nearestBar(frame,trace.sketch.bars.length,...xy);
    if (!onPen && near.distance>trace.sketch.width_mm/2+10/map.scale) return;
    stop(); canvas.setPointerCapture(e.pointerId);
    if (onPen) return;
    const m=pickPen(frame,near.bar,...xy);
    freePen({...m,fraction:clamp(m.fraction,0,1),normal_mm:0});
  } else if (canvas.hasPointerCapture(e.pointerId)) {
    const pos=pickPen(frame,marker.bar,...xy);
    freePen({bar:pos.bar, fraction:+pos.fraction.toFixed(6), normal_mm:+pos.normal_mm.toFixed(5)});
  }
}

function makeTable(headers,rows) {
  const wrap=el("div",null,"scroll"), table=el("table");
  const line=(tag,values)=>{
    const row=el("tr");
    for (const value of values) {
      const cell=el(tag);
      cell.append(value instanceof Node?value:printable(value));
      row.append(cell);
    }
    return row;
  };
  const head=el("thead"), body=el("tbody");
  head.append(line("th",headers));
  for (const row of rows) body.append(line("td",row));
  table.append(head,body); wrap.append(table); return wrap;
}

function showParts(bom) {
  const body=$("parts");
  body.replaceChildren();
  $("bom").querySelector("summary").textContent="同版物料清单　/　"+printable(bom.bom_version);
  for (const key of ["project","example"]) {
    const groups=bom[key].groups, label=key==="example"?"示例":"项目";
    if (!groups.length) continue;
    const rows=[];
    for (const group of groups) {
      const category=printable(group.category);
      for (const r of group.rows)
        rows.push([category,r.name,r.part_number,r.planned_qty,r.instance_count]);
      rows.push([el("strong",category+"小计"),group.kind_count+" 种","—",
        group.has_unknown_planned_qty?"待确认":group.planned_qty_total,group.instance_count]);
    }
    body.append(el("h3",label+" · "+printable(bom.bom_version)),
      makeTable(["类别","名称","编号","计划用量","所选装配实例"],rows));
  }
}

function showMatrix() {
  const body=$("matrix");
  for (const [i,options] of [lab.options,lab.long].entries()) {
    const rows=[];
    options.forEach((o,k)=>{
      o.positions.forEach((p,j)=>{
        const label=pct(o.frozen.marker)+"　/　D "+shiftText(shifts[j]);
        const left=i===0 ? button(label,()=>{select(k,j,0); $("top").scrollIntoView();}):label;
        rows.push([left,...["inside","outside","disagreement","reversed","not_checked"].map(code=>
          p.pairs ? p.pairs.filter(x=>x===code).length : "未配对")]);
      });
    });
    body.append(el("h3",(i?"2.6":"1.3")+" 秒 · 分界之后的配对行程"),
      makeTable(["笔位 / 水平位移 · mm","带内","越界","分歧","反向","未检"],rows));
  }
}
function duration(index) {
  const data=lab.shift.windows[index], move=data.moves[0];
  const target=$("delta"); target.replaceChildren();
  mark("durations",index);
  const damping=[lab.traces[0].sketch.damping_nm_s_per_rad,lab.shift.probe.test_damping_nm_s_per_rad];
  for (const [i,key] of ["reference","alternate"].entries()) {
    const before=data[key], after=move[key], d=after.delta_deg;
    const row=el("div"), title=el("div",null,"row");
    title.append(el("span","阻尼 "+damping[i]+" N·m·s/rad"),
      el("span",(d>=0?"+":"−")+Math.abs(d).toFixed(2)+"°","delta-value"));
    const meter=el("div",null,"delta-base"), span=el("span");
    const scale=Math.min(50,50*Math.abs(d)/8);
    span.style.width=scale+"%"; span.style.left=(d<0?50-scale:50)+"%";
    span.style.background=d<0?"var(--ember)":"var(--teal)";
    meter.append(span);
    row.append(title,meter,el("p","角跨度 "+before.span_deg.toFixed(2)+"° → "+after.span_deg.toFixed(2)+
      "°　·　输入终角 "+before.input_deg.toFixed(1)+"° → "+after.input_deg.toFixed(1)+"°","caption"));
    target.append(row);
  }
  const flip=move.finding==="reversal";
  text("shiftTitle",flip?"换了阻尼，变化方向相反。":"多看一倍时间，两个角跨度都增大。");
  text("shiftNote",flip?"高阻尼下，改稿在这段时间里摆得更小。注意它的输入终角，再切到 2.6 秒。":
    "早先看到的减小只发生在较短的观察窗里。这里比较一段时间的角跨度，仍无法推断稳态。");
}
function download(content,type,name) {
  const url=URL.createObjectURL(new Blob([content],{type}));
  const link=el("a"); link.href=url; link.download=name; document.body.append(link); link.click();
  link.remove(); setTimeout(()=>URL.revokeObjectURL(url),30000);
}
function csv() {
  const rows=["time_us,input_deg,output_deg,bar_index,fraction,normal_mm,pen_x_mm,pen_y_mm"];
  trace.frames.forEach(([us,a,b],i)=>rows.push([us,a,b,marker.bar,marker.fraction,marker.normal_mm,...pen[i]].join(",")));
  download(rows.join("\r\n")+"\r\n","text/csv;charset=utf-8","pen-trajectory.csv");
}
async function loadFile() {
  const file=$("input").files[0];
  if (!file) return;
  $("input").value="";
  try {
    if (file.size>64*1024*1024) throw new Error("记录超过 64 MiB。");
    const source=new TextDecoder("utf-8",{fatal:true}).decode(await file.arrayBuffer());
    const doc=JSON.parse(source);
    const local=readRecording(doc);
    local.sketch_text=sketchSource(source, local.sketch);
    reportWarning(); stop();
    imported=true; trace=local; cursor=0;
    setFree(); freePen({bar:0,fraction:.5,normal_mm:0},true);
  } catch(error) {
    const reason=error instanceof SyntaxError || error instanceof TypeError ? "无法读取，请使用完整的 UTF-8 试验记录。" : error.message;
    reportWarning(reason+" 没有加载新记录。");
  }
  $("top").scrollIntoView();
}

function start() {
  switcher("step",steps.map(s=>s+" µs"),i=>select(option,shift,i,encounter));
  switcher("moves",shifts.map(shiftText),i=>select(option,i,resolution));
  switcher("durations",lab.shift.windows.map(w=>w.duration_us/1e6+" 秒"),duration);
  const cards=lab.options.map((o,i)=>{
    const item=button("",()=>select(i,shift,resolution));
    item.append(el("b",names[i]),el("strong",pct(o.frozen.marker)),el("span",descriptions[i]),
      el("span","前段峰值 "+o.prefix_peak_mm.toFixed(5)+" mm"));
    return item;
  });
  nodes("pens",...cards); text("split",lab.search.through_us/1000+" ms");
  const ratio=lab.again.timing.first_pairs[0].increasing_over_decreasing;
  text("againText","同一份原稿也可以换个问题。650 ms 以后，从 10° 去到 35° 的时间是回程的 "+
    ratio[0].toFixed(2)+" 至 "+ratio[1].toFixed(2)+" 倍。这里只观察到一组完整往返。");
  showMatrix(); duration(0); select(0,0,0);
  for (const b of document.querySelectorAll("[data-guess]"))
    b.onclick=()=>{guess=b.dataset.guess; select(0,1,resolution);};
  $("reset").onclick=()=>{guess=""; select(0,0,0); $("top").scrollIntoView();};
  $("jump").onclick=()=>$("top").scrollIntoView();
  $("prev").onclick=()=>seek(cursor-1); $("next").onclick=()=>seek(cursor+1);
  $("play").onclick=toggleRun;
  $("speed").onchange=()=>{if(animation) play(cursor,playEnd,Number($("speed").value));};
  $("cursor").oninput=e=>seek(Number(e.target.value));
  $("atPeak").onclick=()=>seek(selected.peak_us/trace.sketch.step_us);
  $("magnify").onclick=()=>play(selected.start_us/trace.sketch.step_us,selected.end_us/trace.sketch.step_us,.025);
  $("segment").onclick=()=>select(option,shift,resolution,1-encounter);
  $("trail").onclick=()=>{trail=!trail; $("trail").setAttribute("aria-pressed",String(trail)); draw();};
  $("fit").onclick=()=>{box=bounds(trace,pen); draw();};
  $("back").onclick=()=>select(option,shift,resolution);
  $("choose").onclick=()=>$("input").click();
  $("input").onchange=loadFile;
  $("showBOM").onclick=()=>{$("bom").open=true; $("bom").scrollIntoView();};
  $("csv").onclick=$("recordPen").onclick=csv;
  $("question").onclick=()=>download(exportQuestion(trace,marker,cursor),
    "application/json;charset=utf-8","my-question.json");
  for (const id of ["bar","normal","fraction"]) $(id).onchange=numberChanged;
  $("view").onpointerdown=$("view").onpointermove=penDrag;
  const plot=$("plot");
  plot.onpointerdown=plot.onpointermove=e=>{
    if (e.type==="pointerdown" && e.button===0) plot.setPointerCapture(e.pointerId);
    if (!plot.hasPointerCapture(e.pointerId)) return;
    const [u,v]=screenPoint(e,plot);
    const dist=p=>Math.hypot(u-p.x,v-p.y);
    seek(points.reduce((a,b)=>dist(a)<=dist(b)?a:b).index);
  };
  document.addEventListener("keydown",e=>{
    if (e.ctrlKey || e.metaKey || e.altKey || e.target.closest("input,select,button,summary,a")) return;
    if (e.key==="ArrowRight") seek(cursor+1);
    else if (e.key==="ArrowLeft") seek(cursor-1);
    else if (e.code==="Space") toggleRun();
    else return;
    e.preventDefault();
  });
  new ResizeObserver(draw).observe($("view"));
  document.addEventListener("visibilitychange",()=>{if(document.hidden) stop();});
}
start();
