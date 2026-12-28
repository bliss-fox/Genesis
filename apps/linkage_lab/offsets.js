const {groups, records, frozen, route}=lab;
const names={within_samples:"样本内满足",missed:"未满足",disagreement:"步长分歧",not_checked:"未检全",unresolved:"待定"};
const symbols={within_samples:"●",missed:"×",disagreement:"±",not_checked:"·",unresolved:"?"};
const klass={within_samples:"inside",missed:"outside",disagreement:"disagreement",unresolved:"reversed"};
const q=groups[0].question;
const coord=v=>String(Number(v.toPrecision(7)));
const offsets=o=>o.some(Boolean)?"("+o.map(coord).join(", ")+")":"原位";
const time=v=>v/1000+" ms";
const msRange=v=>v?v.map(t=>t/1000).join(" – "):"—";
const rangeText=r=>Number.isFinite(r)?r.toFixed(6)+" mm":"—";
const display=(s)=>el("span",names[s]||names.not_checked,"badge "+(klass[s]||""));
let g=0,p=0,hit=0,method=0,dial;
let group,locationRow,passage,trace,ink,box,points,cursor=0,timer=0,trail=true;
function init() {
  text("type",lab.example?"示例 · 单独计数":"项目 · 所选原稿");
  text("support",char(q.pin)+" 往哪边移？");
  text("question",time(route.through_us)+" 之后，前 "+q.encounters+" 次穿越各需至少 "+
    time(q.min_duration_us)+"，并在 "+time(q.finish_by_us)+" 内走完。");
  text("limit","允许 ±"+frozen.band_mm/2+" mm");
  for (const [i,set] of groups.entries()) {
    const entry=button("",()=>changeGroup(i));
    const count=set.positions.length-1;
    const name=lab.circle?"第 "+(i+1)+" 组":"第 "+(i+1)+" 组 · 原位"+(count?" + "+count+" 个位置":"");
    entry.append(el("span",name),display(set.status));
    $("groups").append(entry);
  }
  if(lab.circle) dial=directionDial(lab.circle);
  window.addEventListener("hashchange",restoreAddress);
  if(!restoreAddress()) {
    if(dial) dial.start();
    else changeGroup(0);
  }
}

function restoreAddress() {
  const match=location.hash.match(/^#g(\d+)-p(\d+)-c(\d+)-s([12])$/);
  if (match) {
    const [a,b,c,d]=match.slice(1).map(Number);
    if (groups[a-1]?.positions[b]&&c>=1&&c<=q.encounters) {
      changeGroup(a-1,b,c-1,d-1); return true;
    }
  }
  return false;
}

function changeGroup(i,site=null,entry=0,phase=0) {
  g=i; group=groups[g]; mark("groups",g);
  const rows=group.positions;
  const first=rows.findIndex(r=>r.status!=="within_samples");
  const index=site??(first<0?Math.min(1,rows.length-1):first);
  const marks=rows.filter(r=>r.status==="within_samples").length;
  const prefix=lab.circle?"第 "+(g+1)+" 组 · ":"";
  nodes("summary",el("strong",marks+" / "+rows.length),el("p",prefix+"样本内满足的位置，含原位"));
  const scale=Math.max(...rows.map(r=>Math.hypot(...r.offset_mm)))||1;
  const sites=[], options=[];
  for (const [j,r] of rows.entries()) {
    const o=r.offset_mm;
    const label=offsets(o)+" · "+names[r.status];
    const spot=button(symbols[r.status]||"?",()=>changeSite(j));
    const gaps=rows.filter(v=>v!==r).map(v=>Math.hypot(o[0]-v.offset_mm[0],o[1]-v.offset_mm[1]));
    const distance=Math.min(...gaps)/scale;
    spot.className="spot "+(klass[r.status]||"");
    if (distance<.47) {
      spot.classList.add("tight");
      spot.style.setProperty("--diameter",Math.max(2.8,Math.min(8,distance*25))+"%");
    }
    spot.title=label; spot.setAttribute("aria-label",label);
    spot.style.left=(50+37*o[0]/scale)+"%"; spot.style.top=(50-37*o[1]/scale)+"%";
    sites.push(spot); options.push(new Option(offsets(o),String(j)));
  }
  nodes("sites",...sites); nodes("positions",...options);
  for (const key of ["study","window","reading"])
    $(key+"File").setAttribute("href","Evidence/"+(g+1)+"/"+key+".json");
  text("which","第 "+(g+1)+" 组 · "+names[group.status]);
  text("command",".\\.venv\\Scripts\\python.exe scripts\\linkage_lab.py ask-shift-"+(g+1)+".json --input "+
    (g+1)+"-study.json --out build\\next-shift-"+(g+1));
  const list=rows.map((r,j)=>{
    const move=button(offsets(r.offset_mm),()=>{
      changeSite(j); $("instrument").scrollIntoView({block:"center"});
    });
    const results=r.encounters.map(c=>names[c.status]).join(" · ");
    return [move,coord(Math.hypot(...r.offset_mm)),display(r.status),results||r.diagnostic||"未检"];
  });
  nodes("allSites",el("h3","本组全部位置"),makeTable(["位移 · mm","距离 · mm","判定","依次进入"],list));
  changeSite(index,entry,phase);
}

function changeSite(index,entry=null,phase=0) {
  p=index; locationRow=group.positions[p];
  mark("sites",p);
  const dist=Math.hypot(...locationRow.offset_mm);
  const scale=Math.max(...group.positions.map(r=>Math.hypot(...r.offset_mm)))||1;
  $("circle").hidden=dist===0; $("circle").style.width=74*dist/scale+"%";
  $("positions").value=String(p);
  text("magnitude","距原位 "+coord(dist)+" mm　·　"+names[locationRow.status]);
  const [x,y]=locationRow.offset_mm;
  $("dx").value=x; $("dy").value=y; text("message","");
  const entries=locationRow.encounters;
  const first=entries.findIndex(r=>r.status!=="within_samples");
  const focused=entry??(first<0?0:first);
  nodes("pass",...entries.map((r,i)=>new Option("第 "+r.number+" 次",String(i))));
  $("pass").disabled=!entries.length;
  const lines=[];
  for (const [i,r] of entries.entries()) {
    for (const [j,key] of wire.entries()) {
      const step=r[key];
      const see=button("第 "+r.number+" 次",()=>{
        selectPass(i,j); $("instrument").scrollIntoView({block:"center"});
      });
      lines.push([see,step?.step_us,msRange(step?.entry_us),msRange(step?.exit_us),msRange(step?.duration_us),
        rangeText(step?.max_offset_mm),step?.travel_outside_count,display(step?.status),display(r.status)]);
    }
  }
  nodes("compare",el("h3",offsets(locationRow.offset_mm)+"　"+names[locationRow.status]),
    lines.length?makeTable(["进入","步长 · μs","入口","出口","用时","横偏峰值","行程内越界帧","本步","配对"],lines):
      el("p",locationRow.diagnostic||"未覆盖该位置。"));
  selectPass(entries[focused]?focused:0,phase);
}

function selectPass(i,j) {
  pause();
  hit=i; method=j;
  dial?.update();
  const entry=locationRow.encounters[i], reading=entry?.[wire[j]];
  $("pass").value=String(i);
  switcher("method",wire.map((k,n)=>entry?.[k]?.step_us?entry[k].step_us+" μs":n?"小步长":"原步长"),
    index=>selectPass(hit,index));
  mark("method",j);
  const raw=records[locationRow.traces[j]];
  const clip=raw?.clips[i];
  const code=reading?.status||"not_checked";
  text("status",names[code]); $("status").className="badge "+(klass[code]||"");
  $("blocked").hidden=!!clip;
  for (const id of ["cursor","play","back","forw","speed","trail","highest","inTravel","firstBad","csv"])
    $(id).disabled=!clip;
  $("bom").hidden=!clip;
  if (!clip) {
    trace=passage=points=null;
    for (const id of ["view","plot"]) surface($(id));
    for (const id of ["old","original","tipXY","extent","sampleTime","where"]) text(id,"");
    for (const id of ["peak","outside"]) text(id,"—");
    text("live","此段没有回放"); text("blocked","没有完整配对的采样段");
    text("why",reading?.diagnostic||entry?.diagnostic||locationRow.diagnostic||"这一次没有完整读数。");
    nodes("parts"); return;
  }
  trace={...raw,frames:clip.frames}; passage=clip.passage;
  ink=trace.frames.map(frame=>penAt(frame,frozen.marker));
  box=bounds(trace,ink);
  text("live","第 "+(hit+1)+" 次 · "+reading.step_us+" μs");
  text("peak",rangeText(passage.max_offset_mm)); text("outside",passage.travel_outside_count+" 帧");
  $("firstBad").disabled=!Number.isFinite(passage.first_outside_us);
  $("inTravel").disabled=!Number.isFinite(passage.travel_peak_us);
  const what=passage.status==="inside"?"含出入口包围帧，横偏在带内。":
    passage.travel_outside_count?"行程内有越界帧。":"仅包围帧越界，行程内没有越界采样。";
  text("why",what+" 该次两档合看"+names[entry.status]+"。");
  const old=raw.original_evaluation;
  const swing=old.target_evaluation?.checks?.min_output_swing_deg;
  const label=({failed:"未达到",passed:"达到"})[old.target_status]||"未检";
  text("old","本位置本步长的原目标"+label+(Number.isFinite(swing?.actual)?
    " · 摆幅 "+swing.actual.toFixed(4)+"°，要求 ≥ "+swing.required+"°":""));
  text("original","当前显示第 "+(g+1)+" 组，"+offsets(locationRow.offset_mm)+"，步长 "+reading.step_us+
    " μs 的装配。"+(raw.sketch.stack?"通孔直径 "+raw.sketch.stack.bore_diameter_mm+" mm，层号 "+
      raw.sketch.stack.layers.join("、")+"。未建模销轴或孔壁接触。":"")+
    "虚拟笔不增加实物零件。原始采样文件为 Evidence/"+raw.path+"。");
  showParts(raw.bom);
  $("cursor").max=String(clip.frames.length-1);
  locate(passage.peak_us);
}

function refresh() {
  if (!trace) return;
  mechanism($("view"),trace,cursor,ink,frozen.marker,box,frozen,trail,true);
  points=profile($("plot"),trace,cursor,ink,frozen,passage);
  const sample=points[cursor];
  text("sampleTime",time(trace.frames[cursor][0]));
  text("tipXY","偏 "+sample.deviation.toFixed(5)+" mm");
  text("extent",(cursor+1)+" / "+trace.frames.length+" 帧");
  text("where","当前 "+(sample.inside?"行程内":"行程外的包围帧")+" · "+
    (sample.bad?"横偏超限":"横偏带内")+"。行程内峰值 "+rangeText(passage.travel_peak_mm)+"。");
  $("cursor").value=String(cursor);
  $("back").disabled=cursor===0;
  $("forw").disabled=cursor===trace.frames.length-1;
}
function pause() {
  cancelAnimationFrame(timer); timer=0;
  text("play","▶"); $("play").setAttribute("aria-label","播放");
}
function seek(i) {
  if (!trace) return;
  pause(); cursor=clamp(i,0,trace.frames.length-1); refresh();
}
function locate(us) {
  if (Number.isFinite(us)) seek((us-passage.start_us)/trace.sketch.step_us);
}
function play() {
  if (timer || !trace) return pause();
  if (cursor===trace.frames.length-1) seek(0);
  const start=performance.now(), origin=cursor;
  text("play","Ⅱ"); $("play").setAttribute("aria-label","暂停");
  const tick=now=>{
    const frame=origin+Math.floor(Math.max(0,now-start)*1000*Number($("speed").value)/trace.sketch.step_us);
    cursor=Math.min(frame,trace.frames.length-1); refresh();
    if (cursor===trace.frames.length-1) pause();
    else timer=requestAnimationFrame(tick);
  };
  timer=requestAnimationFrame(tick);
}
function ask() {
  const offset=[$("dx").valueAsNumber,$("dy").valueAsNumber];
  if (!offset.every(v=>Number.isFinite(v)&&Math.abs(v)<=20000)||!offset.some(Boolean)) {
    text("message","请给出非零位移，两项均在 ±20000 mm 内。原位会自动计入。"); return;
  }
  const query={name:"genesis_try_layout",arguments:{source:"selected",edits:[],pen:"keep",
    window:{...group.question,offsets_mm:[offset]}}};
  const name="ask-shift-"+(g+1)+".json";
  download(JSON.stringify(query,null,2)+"\n","application/json",name);
  text("message","已请求保存 "+name+"。仅包含原位和指定的一个相对位移，尚未执行。");
}
function csv() {
  const header=["time_us","input_deg","output_deg","tip_x_mm","tip_y_mm","lateral_mm","in_travel","outside",
    ...trace.sketch.bars.flatMap((_,i)=>["x0","y0","x1","y1"].map(k=>"bar_"+i+"_"+k+"_mm"))];
  const rows=trace.frames.map(([t,u,v,...ends],i)=>[t,u,v,...ink[i],points[i].deviation,
    Number(points[i].inside),Number(points[i].bad),...ends]);
  const name="g"+(g+1)+"-p"+p+"-c"+(hit+1)+"-s"+(method+1)+".csv";
  download([header,...rows].map(r=>r.join(",")+"\r\n").join(""),"text/csv;charset=utf-8",name);
}
$("positions").onchange=e=>changeSite(Number(e.target.value));
$("pass").onchange=e=>selectPass(Number(e.target.value),method);
$("trail").onclick=()=>{
  trail=!trail; $("trail").setAttribute("aria-pressed",String(trail)); refresh();
};
$("cursor").oninput=e=>seek(Number(e.target.value));
$("back").onclick=()=>seek(cursor-1);
$("forw").onclick=()=>seek(cursor+1);
$("play").onclick=play;
$("speed").onchange=()=>{ if (timer) { pause(); play(); } };
$("firstBad").onclick=()=>locate(passage.first_outside_us);
$("highest").onclick=()=>locate(passage.peak_us);
$("inTravel").onclick=()=>locate(passage.travel_peak_us);
$("propose").onclick=ask;
$("csv").onclick=csv;
$("plot").onpointerdown=e=>{
  if (!trace) return;
  const near=t=>Math.hypot(t.x-e.offsetX,t.y-e.offsetY);
  seek(points.reduce((best,t)=>near(t)<near(best)?t:best).index);
};
new ResizeObserver(refresh).observe($("view"));
new ResizeObserver(refresh).observe($("plot"));
document.addEventListener("visibilitychange",()=>{if (document.hidden) pause();});
init();
