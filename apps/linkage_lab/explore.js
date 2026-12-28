const {question:q, sketch, route, rows, measured, comparison} = lab;
const refit=lab.pen==="refit";
const kinds={
  within_samples:"样本内满足", missed:"复查未满足", disagreement:"两步分歧",
  unresolved:"时间待定", timing:"原位节拍不足", outside:"原位越界",
  not_checked:"未检全", recheck:"待复查"
};
const reason={
  within_samples:"指定位置的两档步长都满足。", missed:"至少一项在复查中明确未满足。",
  disagreement:"两档读数未给出一致判定。", unresolved:"时间界限落在包围帧内，暂时不能判定。",
  timing:"原位横偏在带内，节拍明确不满足。", outside:"原位有越界采样，包含出入口包围帧。",
  not_checked:"指定的读数不全。", recheck:"原位初筛入选，尚未复查。"
};
const kind=r=>r.review?.status || r.screen;
const coords=r=>r.edits.map(e=>char(e.pin)+" ("+e.xy_mm.join(", ")+")").join("　");
const ms=n=>Number.isFinite(n)?String(n/1000):"—";
const peak=n=>Number.isFinite(n)?n.toFixed(5):"—";
const metrics=r=>[ms(r?.latest_exit_us), ms(r?.shortest_duration_us), peak(r?.max_offset_mm)];
const goal=r=>({passed:"满足",failed:"未满足",not_checked:"未检"})[r.original_evaluation?.target_status]||"未检";
const ordered = [...measured.map(i=>rows[i-1]), ...rows.filter(r=>kind(r)!=="within_samples")];
const cells=[];
let active, highlight=null, grid;

function introduction() {
  text("origin",lab.example?"示例 · 单独计数":"项目 · 所选记录");
  text("problem",ms(route.through_us)+" ms 后连续 "+q.encounters+" 次穿越，每次至少 "+
    ms(q.min_duration_us)+" ms，最晚 "+ms(q.finish_by_us)+" ms 走完。");
  text("route","世界通道长 "+route.travel_mm+" mm，宽 "+route.band_mm+" mm，方向 "+route.direction_deg+
    "°。复查步长 "+sketch.step_us+" / "+sketch.step_us/2+" μs。支座 "+char(q.pin)+" 在原位"+
    q.offsets_mm.map(a=>"、("+a.join(", ")+") mm").join("")+" 分别求解。");
  const counts=[["尝试的布局",rows.length],["进入双步长复查",lab.rechecked],
    ["节拍样本内满足",measured.length],["原目标满足 · 原位",rows.filter(r=>goal(r)==="满足").length]];
  for (const [name,total] of counts) {
    const card=el("div"); card.append(el("b",total),el("span",name)); $("counts").append(card);
  }
  text("proof",(refit?"每张图只用前段给同一根杆重新选笔，试移前锁定。":"全部沿用原笔在杆上的相对位置。")+
    "只读后段的前 "+q.encounters+" 次进入。时间取出口上限和用时下限，偏差取最大绝对横偏。");
  text("breaks",measured.length?
    "如果想多看一会儿，先看第 "+measured[0]+" 张。在所列条件下，它的最短用时下限为 "+
    ms(rows[measured[0]-1].review.limits.shortest_duration_us)+" ms。这里的排序只对这批满足节拍的样本有效。":
    "这批布局没有在全部指定样本中满足节拍的记录。保留原图，先查最早出现的分歧或缺口。");
  if (comparison.length) {
    $("compare").hidden=false;
    text("linkage","运动对照中，甲为起点（"+kinds[lab.baseline]+"），"+
      comparison.map((n,i)=>"乙丙丁戊己"[i]+"为 #"+n).join("，")+"。");
  }
  text("penRule",refit?"本轮允许重新选笔。换回原笔，能检验只改杆件布局的效果。":
    "本轮沿用原笔。允许重新选笔，可以检验新布置的笔位是否影响读数。");
  text("flip",refit?"另试原笔":"另试重新选笔");
}

function layout() {
  const axes=rows[0].edits.map((e,i)=>({
    name:char(e.pin), choices:[...new Set(rows.map(r=>r.edits[i].xy_mm.join(",")))]
  }));
  const [x,y]=axes;
  const pair=axes.length===2 && x.choices.length<=42 && y.choices.length<=48;
  const cols=pair?x.choices.length:Math.min(24,rows.length);
  const height=pair?y.choices.length:Math.ceil(rows.length/cols);
  const container=$("matrix");
  container.style.setProperty("--columns",cols);
  text("axes",pair?"列按 "+x.name+" 的 "+cols+" 个备选位置编号，行标为 "+y.name+" 的坐标（mm）。选中可看两点。":
    "按试验顺序由左至右，行标是该行第一张的序号。");
  container.append(el("span",pair?y.name+" / "+x.name:"序号"));
  for (let i=0;i<cols;i++) {
    const label=el("span",i+1);
    if (pair) label.title=x.name+" ("+x.choices[i]+") mm";
    container.append(label);
  }
  grid=Array.from({length:height},()=>[]);
  for (let j=0;j<height;j++) {
    container.append(el("span",pair?y.choices[j]:"#"+(j*cols+1),"ylabel"));
    for (let i=0;i<cols;i++) {
      const row=rows[pair?i*height+j:j*cols+i];
      if (!row) break;
      const cell=button("",()=>choose(row));
      cell.className="cell";
      cell.dataset.kind=kind(row);
      cell.title="#"+row.number+" · "+coords(row)+" · "+kinds[kind(row)];
      cell.setAttribute("aria-label",cell.title);
      cell.setAttribute("aria-pressed","false");
      cell.tabIndex=-1;
      cell.onkeydown=e=>{
        const dir={ArrowLeft:[-1,0],ArrowRight:[1,0],ArrowDown:[0,1],ArrowUp:[0,-1]}[e.key];
        if (!dir) return;
        e.preventDefault();
        const next=grid[j+dir[1]]?.[i+dir[0]];
        if (next) { choose(next); cells[next.number-1].focus(); }
      };
      container.append(cell); cells[row.number-1]=cell; grid[j][i]=row;
    }
  }
  for (const [code,name] of Object.entries(kinds)) {
    const list=rows.filter(r=>kind(r)===code);
    if (!list.length) continue;
    const entry=button(name+" "+list.length,()=>{
      highlight=highlight===code?null:code;
      for (const b of $("legend").children) b.setAttribute("aria-pressed",String(b.dataset.kind===highlight));
      for (const c of cells) c.classList.toggle("dim",!!highlight && c.dataset.kind!==highlight);
      if (highlight && kind(active)!==highlight) choose(list[0]);
    });
    entry.dataset.kind=code;
    entry.setAttribute("aria-pressed","false");
    $("legend").append(entry);
  }
}

function choose(row) {
  if (active) {
    const old=cells[active.number-1]; old.setAttribute("aria-pressed","false"); old.tabIndex=-1;
  }
  active=row;
  intervals(row);
  const cell=cells[row.number-1];
  cell.setAttribute("aria-pressed","true"); cell.tabIndex=0;
  const pan=cell.parentElement.parentElement, bounds=cell.getBoundingClientRect(), view=pan.getBoundingClientRect();
  if (bounds.left<view.left+4||bounds.right>view.right-4)
    pan.scrollLeft+=bounds.left-view.left-view.width/2;
  const label="#"+row.number;
  text("number",label+" / "+rows.length); text("tag",kinds[kind(row)]);
  $("tag").dataset.kind=kind(row);
  text("edits",coords(row));
  const m=row.marker;
  text("from",m?(refit?"前段选笔":"原笔")+" · "+barName(sketch,m.bar)+" 杆　比例 "+m.fraction+"　法向 "+m.normal_mm+" mm":"没有可复用的笔位");
  const nominal=metrics(row), paired=metrics(row.review?.limits);
  const stats=["","原位初筛","全部复查"];
  ["最晚出口  ms","最短用时  ms","最大横偏  mm"].forEach((title,i)=>stats.push(title,nominal[i],paired[i]));
  nodes("stats",...stats.map(v=>el("span",v)));
  const diagnostic=row.review?.diagnostic || row.diagnostic;
  text("why",reason[kind(row)]+(diagnostic?" "+diagnostic:!row.review?" 未取得全部复查读数。":""));
  const swing=row.original_evaluation?.target_evaluation?.checks?.min_output_swing_deg;
  text("old","原位原目标"+goal(row)+(Number.isFinite(swing?.actual)?" · 摆幅 "+swing.actual.toFixed(2)+"°，要求 ≥ "+swing.required+"°":""));
  text("actionTitle",label+"　"+coords(row));
  text("where","当前问题使用 "+lab.pen+"。改用另一笔位策略时，请同步切换命令里的文件名与输出目录。");
  text("command",".\\.venv\\Scripts\\python.exe scripts\\linkage_lab.py try-"+row.number+"-"+lab.pen+
    ".json --input source.json --out build\\trial-"+row.number+"-"+lab.pen);
}

const range=a=>a?a.map(ms).join(" – "):"—";
function intervals(row) {
  const verified=lab.readings[row.number], data=[];
  text("viewTitle","#"+row.number+"　逐次核查出入口与用时");
  text("scopeNote",verified?"复查原始读数，按支座位置和进入顺序排列。同一次穿越的两个步长分行列出。":
    "仅有原位初筛，未取得完整的双步长复查。缺项和中断不能当作零。");
  if (verified) {
    for (const p of verified.positions) {
      const pos=p.offset_mm.some(Boolean)?p.offset_mm.join(", "):"原位";
      for (const entry of p.encounters) {
        for (const key of wire) {
          const r=entry[key];
          data.push([pos,entry.number,r?.step_us,range(r?.entry_us),range(r?.exit_us),range(r?.duration_us),
            peak(r?.max_offset_mm),meanings[r?.band]||"未检",kinds[r?.status]||"未检"]);
        }
      }
      if (!p.encounters.length) data.push([pos,"—","—","—","—","—","—","—","未检"]);
    }
  } else {
    for (const [i,r] of (row.passes||[]).entries()) {
      const a=r.start_us,b=r.end_us,h=sketch.step_us,ok=["inside","outside"].includes(r.status);
      data.push(["原位",i+1,h,ok?range([a,a+h]):"—",ok?range([b-h,b]):"—",
        ok?range([b-a-2*h,b-a]):"—",peak(r.max_offset_mm),meanings[r.status]||"未检","初筛"]);
    }
  }
  nodes("actual",data.length?makeTable(["位移 · mm","次数","步长 · μs","入口","出口","用时","横偏 · mm","带内外","本步"],data):
    el("p",row.diagnostic||"没有可列的完整行程。"));
}

function step(delta) {
  const list=highlight?rows.filter(r=>kind(r)===highlight):rows;
  const i=list.indexOf(active);
  choose(list[i===-1?0:(i+delta+list.length)%list.length]);
}

function showRows(mode) {
  const list=ordered.filter(r=>mode==="all" || (mode==="verified"?!!r.review:kind(r)==="within_samples"));
  for (const id of ["all","verified","passed"]) $(id).setAttribute("aria-pressed",String(id===mode));
  const table=list.map(r=>{
    const go=button("#"+r.number,()=>{
      choose(r);
      $("selected").scrollIntoView({block:"center"});
      $("prev").focus({preventScroll:true});
    });
    return [go,coords(r),el("span",kinds[kind(r)],"flag "+kind(r)),r.review?"全部位置":"原位",
      ...metrics(r.review?r.review.limits:r),goal(r)];
  });
  nodes("rows",list.length?makeTable(["序号","改动坐标 · mm","判定","取数","出口 ≤ ms","用时 ≥ ms","横偏 mm","原目标"],table):
    el("p","这组没有可列的结果。可切换到全部布局查看初筛。"));
}
function saveQuestion(flip) {
  const pen=flip?(refit?"keep":"refit"):lab.pen;
  const data=lab.requests[active.number-1].replace('"pen":"'+lab.pen+'"','"pen":"'+pen+'"');
  download(data+"\n","application/json","try-"+active.number+"-"+pen+".json");
}
function saveCSV() {
  const head=["number",...active.edits.flatMap(e=>["x_"+char(e.pin)+"_mm","y_"+char(e.pin)+"_mm"]),
    "pen","nominal","nominal_exit_upper_us","nominal_duration_lower_us","nominal_offset_mm",
    "review","review_exit_upper_us","review_duration_lower_us","review_offset_mm","original_target"];
  const raw=m=>[m?.latest_exit_us,m?.shortest_duration_us,m?.max_offset_mm];
  const lines=rows.map(r=>[r.number,...r.edits.flatMap(e=>e.xy_mm),lab.pen,r.screen,...raw(r),
    r.review?.status,...raw(r.review?.limits),r.original_evaluation?.target_status]);
  download("\uFEFF"+[head,...lines].map(r=>r.join(",")+"\r\n").join(""),"text/csv;charset=utf-8","layouts.csv");
}
introduction();
layout();
for (const id of ["all","verified","passed"]) $(id).onclick=()=>showRows(id);
$("prev").onclick=()=>step(-1);
$("next").onclick=()=>step(1);
$("ask").onclick=$("request").onclick=()=>saveQuestion(false);
$("flip").onclick=()=>saveQuestion(true);
$("csv").onclick=saveCSV;
$("inspect").onclick=()=>{ $("sample").open=true; };
function requestedRow() {
  const match=location.hash.match(/^#layout-([1-9]\d*)$/);
  return match && rows[Number(match[1])-1];
}
window.addEventListener("hashchange",()=>{
  const target=requestedRow();
  if (target) { choose(target); $("selected").scrollIntoView({block:"center"}); }
});
choose(requestedRow()||ordered[0]);
showRows(lab.rechecked?"verified":"all");
