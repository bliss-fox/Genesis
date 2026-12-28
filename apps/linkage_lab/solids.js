const viewer=solidViewer($("view"));
const labels={overlap:"实体重叠", separated:"分离", contact_or_uncertain:"接触或不确定", not_checked:"未检"};
const sizes=lab.models.map(({sketch:{stack}})=>stack?"Ø "+stack.bore_diameter_mm:"共面无孔");
let current, active, index=0, playing=false, clockStart, timer;
const names=()=>current.mesh.map((_,i)=>i?barName(current.sketch,i-1):"底板");
const nameById=id=>names()[current.mesh.findIndex(item=>item.id===id)];
const pairName=pair=>pair.part_ids.map(nameById).join(" · ");
const display=(x,f=3)=>Number.isFinite(x)?x.toFixed(f):"—";
function describe(pair) {
  if (pair.status==="overlap") return "重叠体积 "+display(pair.common_volume_mm3)+" mm³";
  if (pair.status==="separated") return "净距 "+display(pair.distance_mm)+" mm";
  return pair.diagnostic||labels[pair.status];
}

function frame(n) {
  index=Math.max(0,Math.min(n,current.frames.length-1));
  const [time,input,output,poses]=current.frames[index];
  $("cursor").value=index;
  text("time",display(time/1000)+" ms");
  text("sample",(index+1)+" / "+current.frames.length);
  text("reading","输入 "+display(input,2)+"°　输出 "+display(output,2)+"°");
  $("prev").disabled=!index;
  $("next").disabled=index===current.frames.length-1;
  viewer.draw(poses);
}

function pause() {
  cancelAnimationFrame(timer); playing=false;
  text("play","▶"); $("play").setAttribute("aria-label","播放");
}
function tick(now) {
  if (!playing) return;
  const n=Math.floor((now-clockStart)*1000*Number($("rate").value)/current.sketch.step_us);
  if (n!==index) frame(n);
  if (index===current.frames.length-1) pause();
  else timer=requestAnimationFrame(tick);
}
function play() {
  if (index===current.frames.length-1) frame(0);
  playing=true;
  text("play","Ⅱ"); $("play").setAttribute("aria-label","暂停");
  clockStart=performance.now()-current.frames[index][0]/1000/Number($("rate").value);
  timer=requestAnimationFrame(tick);
}
$("rate").onchange=()=>{ if (playing) {pause();play();} };
$("play").onclick=()=>playing?pause():play();
$("cursor").oninput=e=>{pause();frame(Number(e.target.value));};
$("prev").onclick=()=>{pause();frame(index-1);};
$("next").onclick=()=>{pause();frame(index+1);};
$("home").onclick=()=>{pause();frame(0);};
$("orbit").onclick=()=>viewer.orient();
$("side").onclick=()=>viewer.orient(0,Math.PI/2);
$("topView").onclick=()=>viewer.orient(0,0);
$("larger").onclick=()=>viewer.magnify(1.4);
$("smaller").onclick=()=>viewer.magnify(1/1.4);

function focusParts(n,resetTime=true) {
  pause(); active=n;
  const pair=current.initial.pairs[n];
  mark("pairs",n);
  $("restore").disabled=!pair;
  text("active",pair?"初始 "+pairName(pair)+"　"+describe(pair):"当前显示全部零件。选一对可单独查看。");
  nodes("legend",...current.mesh.flatMap(({id,name},i)=>{
    if (pair && !pair.part_ids.includes(id)) return [];
    const item=el("span",name), swatch=el("i");
    swatch.style.backgroundColor=viewer.color(i); item.prepend(swatch);
    return [item];
  }));
  viewer.setModel(current,pair?.part_ids);
  frame(resetTime?0:index);
}
$("restore").onclick=()=>focusParts(-1,false);

function showBounds(report) {
  const data=report.ideal_bounds;
  $("envelopes").hidden=!data;
  if (!data) return;
  if (!data.pairs) {
    text("boundScope","包络未检。"+data.diagnostic);
    nodes("boundPairs"); text("boundResult",""); $("diagram").hidden=true;
    return;
  }
  text("boundScope","理想平面运动下，"+data.pairs.length+" 对中有 "+data.bounded_count+" 对可以确认分离。点一对看理由。");
  const choose=i=>{
    const row=data.pairs[i], canvas=$("diagram");
    mark("boundPairs",i);
    canvas.hidden=row.status!=="bounded_apart";
    if (canvas.hidden) {
      text("boundResult",pairName(row)+"　"+row.diagnostic);
      return;
    }
    const ctx=canvas.getContext("2d"), {width:w,height:h}=canvas;
    const colors=row.part_ids.map(id=>viewer.color(current.mesh.findIndex(part=>part.id===id)));
    const label=(value,x,y)=>{
      ctx.fillStyle="#f3faff"; ctx.font='26px "Cascadia Mono", "Microsoft YaHei UI", monospace';
      ctx.textAlign="center"; ctx.fillText(value,x,y);
    };
    ctx.clearRect(0,0,w,h);
    if (row.method==="fixed_pivot_disks") {
      const span=row.axis_distance_mm, [a,b]=row.radii_mm;
      const k=Math.min((w-75)/(span+a+b),(h-115)/(2*Math.max(a,b)));
      const mid=h/2-22, left=(w-(span+a+b)*k)/2;
      const x=[left+a*k,left+(a+span)*k];
      ctx.fillStyle="#ffffff77"; ctx.fillRect(x[0],mid,x[1]-x[0],2);
      row.radii_mm.forEach((r,j)=>{
        ctx.strokeStyle=colors[j]; ctx.lineWidth=3;
        ctx.beginPath(); ctx.arc(x[j],mid,r*k,0,Math.PI*2); ctx.stroke();
        ctx.globalAlpha=.17; ctx.fillStyle=colors[j]; ctx.fill(); ctx.globalAlpha=1;
        ctx.beginPath(); ctx.arc(x[j],mid,6,0,Math.PI*2); ctx.fill();
        label(nameById(row.part_ids[j]),x[j],mid-14);
      });
      label("轴距 "+display(span)+" − 半径 "+display(a)+" − "+display(b)+" mm",w/2,h-26);
    } else {
      const z=row.intervals_mm.flat(), hi=Math.max(...z), lo=Math.min(...z);
      const k=(h-88)/(hi-lo);
      row.intervals_mm.forEach(([a,b],j)=>{
        const y=30+(hi-b)*k, thick=(b-a)*k;
        ctx.fillStyle=colors[j]; ctx.fillRect(235,y,w-290,thick);
        label(nameById(row.part_ids[j]),122,y+thick/2+9);
      });
      label("Z 向包围区间　/　高度固定",w/2,h-20);
    }
    text("boundResult",pairName(row)+"　间距下界 "+display(row.lower_bound_mm,6)+" mm");
  };
  switcher("boundPairs",data.pairs.map(pairName),choose);
  choose(Math.max(0,data.pairs.findIndex(p=>p.method==="fixed_pivot_disks")));
}

function initialReport(report) {
  const clear=report.status==="separated";
  const closest=report.pairs.filter(p=>p.status==="separated").sort((a,b)=>a.distance_mm-b.distance_mm)[0];
  nodes("count",String(report.overlap_count),el("i"," / "+report.pair_count));
  $("scope").classList.toggle("clear",clear);
  text("scope",clear?"仅限初始位置 · 最小净距 "+display(closest.distance_mm)+" mm":
    "不确定 "+report.contact_or_uncertain_count+" 对 · 未检 "+report.not_checked_count+" 对");
  $("state").className="badge "+(clear?"inside":report.overlap_count?"outside":"disagreement");
  text("state",clear?"初始分离":report.overlap_count?"初始重叠":"需复核");
  text("interpretation",clear?"各件初始分离。选一对看间隙，侧视最容易分清各层。":
    report.overlap_count?"有零件共占同一块空间。即使能回放，这版也不能按图直接装配。":"部分结果尚未确定，请核对逐对诊断。");
  switcher("pairs",report.pairs.map(pairName),i=>focusParts(active===i?-1:i));
  const rows=report.pairs.map((p,i)=>{
    $("pairs").children[i].className=p.status;
    $("pairs").children[i].title=describe(p);
    const choose=button(pairName(p),()=>{
      focusParts(i); $("view").scrollIntoView({block:"center"});
    });
    return [choose,labels[p.status],display(p.common_volume_mm3,6),display(p.distance_mm,6),
      p.diagnostic||"—"];
  });
  nodes("audit",makeTable(["只看这一对","初始状态","交集体积 / mm³","距离 / mm","诊断"],rows));
  const bodies=current.parts_geometry.map((g,i)=>[current.mesh[i].name, g.part_id,
    display(g.com_m[2]*1000,4),display(g.volume_mm3),display(g.mass_kg*1000,6)]);
  nodes("bodies",makeTable(["零件名称","实例编号","Z / mm","体积 / mm³","质量 / g"],bodies));
  showParts(report.bom);
  showBounds(report);
}

function selectModel(n) {
  pause(); current=lab.models[n]; mark("versions",n);
  const s=current.sketch, z=s.stack, base="Evidence/"+(n+1)+"/";
  text("type",s.example?"示例":"项目");
  text("question",lab.models.length>1?"切换草图保留同一时刻。用侧视看层间距，再按播放看各件如何转动。":"拖动实体切换视角，按播放看每一件如何转动。");
  text("material","板厚 "+s.thickness_mm+" mm　密度 "+s.density_kg_m3+" kg/m³　步长 "+s.step_us+" μs");
  text("selection",z?"通孔 Ø "+z.bore_diameter_mm+" mm":"共面无孔");
  text("layout",z?"按底板与杆件顺序，层号 "+z.layers.join(" / ")+"。相邻层设计净距 "+z.gap_mm+" mm。":
    "底板和全部连杆共面，连接只定义运动轴线。");
  const moving=current.parts_geometry.slice(1).reduce((v,g)=>v+g.mass_kg*1000,0);
  number("mass",display(moving),"g");
  number("swing",display(current.travel),"°");
  const target=current.original_evaluation.target_status;
  const requests=[];
  if (s.min_swing_deg) requests.push("输出摆幅 ≥ "+s.min_swing_deg+"°");
  if (s.min_input_rotation_deg) requests.push("输入转角 ≥ "+s.min_input_rotation_deg+"°");
  $("target").classList.toggle("ok",target!=="failed");
  text("target",requests.length?"原目标"+({passed:"已满足",failed:"未达到"}[target]||"未确认")+"　"+requests.join("、"):"未设转角目标。");
  $("cursor").max=current.frames.length-1;
  initialReport(current.initial);
  focusParts(-1,false);
  for (const a of document.querySelectorAll("a[data-file]")) a.setAttribute("href",base+a.dataset.file);
  text("origin","作品 v"+current.archive_version+"　/　"+current.parts_geometry.length+" 件实体　/　"+current.frames.length+" 个样本");
  text("evidence",base+"\n试算 "+current.experiment_fingerprint);
}

function fromAddress() {
  const m=location.hash.match(/^#design-(\d+)$/);
  if (m && lab.models[Number(m[1])-1]) selectModel(Number(m[1])-1);
  else if (!current) selectModel(Math.max(0,lab.models.findIndex(m=>m.sketch.stack?.bore_diameter_mm===6)));
}
switcher("versions",sizes.map((name,i)=>sizes.indexOf(name)===sizes.lastIndexOf(name)?name:(i+1)+" · "+name),i=>{
  const name="#design-"+(i+1);
  if (location.hash!==name) location.hash=name;
  else selectModel(i);
});
window.addEventListener("hashchange",fromAddress);
fromAddress();
