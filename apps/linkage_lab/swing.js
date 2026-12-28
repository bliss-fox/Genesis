const fixed=(x,n=3)=>x.toFixed(n);
const ms=us=>+(us/1000).toFixed(3)+" ms";
const deg=x=>fixed(x,4)+"°";
const designs=lab.designs;
const original=designs[0][0].sketch;
const labels=designs.map(([caseData],i)=>{
  const s=caseData.sketch;
  const points=s.pins_mm.flatMap(([x,y],j)=>{
    const [a,b]=original.pins_mm[j];
    return a===x && b===y ? [] : [char(j)];
  });
  return (i+1)+"　"+Number((1000*s.torque_nm).toPrecision(8))+" mN·m"+(points.length?"　改 "+points.join("/"):"");
});
const stepName=r=>r.sketch.step_us+" μs";
let design,step,run,frames,width,spans,box,begin,end,low,high,at,speed=.5,loop=0;
const goal=()=>run.swing.min_swing_deg;
const worst=()=>run.swing.rolling.worst.from_us/run.sketch.step_us;
const color=(pass)=>pass?"#007468":"#c4542a";
const description=key=>({passed:"达到",failed:"未达",not_checked:"未检"})[key]||"未设";
const total=()=>frames.length-1;

function canvas(id) {
  const c=$(id), w=c.clientWidth, h=c.clientHeight, scale=Math.min(2,window.devicePixelRatio||1);
  const width=Math.round(w*scale),height=Math.round(h*scale);
  if(c.width!==width || c.height!==height){c.width=width;c.height=height}
  const g=c.getContext("2d");
  g.setTransform(scale,0,0,scale,0,0);
  g.clearRect(0,0,w,h);
  return {g,w,h};
}

function limits(frames) {
  const out={x1:Infinity,x2:-Infinity,y1:Infinity,y2:-Infinity,lo:Infinity,hi:-Infinity};
  for(const f of frames) {
    out.lo=Math.min(out.lo,f[2]); out.hi=Math.max(out.hi,f[2]);
    for(const line of f[3]) for(const [x,y] of line) {
      out.x1=Math.min(out.x1,x); out.x2=Math.max(out.x2,x);
      out.y1=Math.min(out.y1,y); out.y2=Math.max(out.y2,y);
    }
  }
  return out;
}

// Independent block minima/maxima for drawing the curve. Match the native
// summary before displaying any movable window. Both endpoints are included.
function allSpans() {
  const n=frames.length,d=width+1;
  const a=new Float64Array(n), b=new Float64Array(n), c=new Float64Array(n), e=new Float64Array(n);
  for(let i=0;i<n;i++) {
    const j=n-1-i,x=frames[i][2],y=frames[j][2],tail=(j+1)%d && j<n-1;
    a[i]=i%d?Math.min(x,a[i-1]):x; b[i]=i%d?Math.max(x,b[i-1]):x;
    c[j]=tail?Math.min(y,c[j+1]):y; e[j]=tail?Math.max(y,e[j+1]):y;
  }
  const values=Array.from({length:n-width},(_,i)=>Math.max(e[i],b[i+width])-Math.min(c[i],a[i+width]));
  const rec=run.swing.rolling;
  if(values.length!==rec.start_count || values.filter(v=>v<goal()).length!==rec.below_count ||
     Math.min(...values)!==rec.worst.span_deg || values[worst()]!==rec.worst.span_deg)
    throw Error("采样帧与原生摆幅读数不一致");
  return values;
}

function segment(g,x,y,u,v,stroke,size=1) {
  g.beginPath();g.moveTo(x,y);g.lineTo(u,v);g.strokeStyle=stroke;g.lineWidth=size;g.stroke();
}
function dot(g,x,y,r,color) {
  g.beginPath();g.arc(x,y,r,0,2*Math.PI);g.fillStyle=color;g.fill();
}

function drawMachine() {
  const {g,w,h}=canvas("view"), s=run.sketch;
  const k=Math.min((w-72)/(box.x2-box.x1||1),(h-118)/(box.y2-box.y1||1));
  const pos=([x,y])=>[w*.5+(x-(box.x1+box.x2)/2)*k,h*.53-(y-(box.y1+box.y2)/2)*k];
  const joint=Math.min(8,Math.max(5,k*s.width_mm/4));
  g.fillStyle="#ffffff21";
  for(let y=10;y<h;y+=22) for(let x=11;x<w;x+=22)g.fillRect(x,y,1.2,1.2);
  g.lineCap="round";
  for(const t of [low,high]) {
    g.setLineDash([4,6]);
    for(const [a,b] of frames[t][3]) segment(g,...pos(a),...pos(b),"#bae4e46e",1.7);
    g.setLineDash([]);
  }
  const points=new Map(), colors=["#ffbd70","#dce8fa","#67dfc0","#cab6ef"];
  for(const [i,[a,b]] of frames[at][3].entries()) {
    const [u,v]=s.bars[i];
    const p=pos(a),q=pos(b);
    const tone=colors[i%colors.length];
    segment(g,...p,...q,tone+"36",joint*2.8);
    segment(g,...p,...q,tone,2.6);
    points.set(u,p);points.set(v,q);
  }
  g.font="bold 13px Segoe UI, sans-serif";
  for(const [i,[x,y]] of points) {
    if(s.fixed.includes(i)) {
      g.fillStyle="#d0f4ee33";g.beginPath();g.moveTo(x,y);g.lineTo(x-13,y+19);g.lineTo(x+13,y+19);g.fill();
      segment(g,x-14,y+19,x+14,y+19,"#96c6cc",1.5);
    }
    dot(g,x,y,joint+1.6,"#edf8fc");dot(g,x,y,joint-1.4,"#122831");
    if(i===s.input)dot(g,x,y,2.3,"#ffb85b");
    g.strokeStyle="#102935";g.lineWidth=4;g.strokeText(char(i),x+10,y-10);
    g.fillStyle="#f5ffff";g.fillText(char(i),x+10,y-10);
  }
}

function drawTime() {
  const {g,w,h}=canvas("plot");
  const x=i=>i*w/total(), y=a=>10+(h-20)*(box.hi-a)/(box.hi-box.lo||1);
  g.fillStyle="#ffbc6427";g.fillRect(x(begin),1,x(end)-x(begin),h-2);
  for(let i=width;i<total();i+=width)segment(g,x(i),0,x(i),h,"#ffffff38");
  for(const i of [begin,end])segment(g,x(i),0,x(i),h,"#efbc73",1.3);
  g.beginPath();
  for(let i=0;i<frames.length;i++)g.lineTo(x(i),y(frames[i][2]));
  g.strokeStyle="#8fdfd1";g.lineWidth=1.6;g.stroke();
  for(const i of [low,high])dot(g,x(i),y(frames[i][2]),4,"#ffb968");
  segment(g,x(at),0,x(at),h,"#e1f3f1",1.6);
  dot(g,x(at),y(frames[at][2]),3.6,"#f2ffff");
}

function drawSpans() {
  const {g,w,h}=canvas("variation");
  const top=Math.max(...spans,goal()), bottom=Math.min(...spans,...(goal()?[goal()]:[]));
  const x=i=>3+(w-6)*i/Math.max(1,spans.length-1);
  const y=v=>7+(h-14)*(top-v)/(top-bottom||1);
  const line=goal()?y(goal()):h;
  if(goal()){
    g.fillStyle="#e8784114";g.fillRect(0,line,w,h-line);
    g.setLineDash([3,4]);segment(g,0,line,w,line,"#c67e5b");g.setLineDash([]);
  }
  g.beginPath();
  spans.forEach((s,i)=>g.lineTo(x(i),y(s)));
  g.lineWidth=1.8;g.strokeStyle="#067768";g.stroke();
  dot(g,x(worst()),y(spans[worst()]),3.6,"#cf6030");
  if(begin<spans.length) {
    segment(g,x(begin),0,x(begin),h,"#183a3f",1.4);
    dot(g,x(begin),y(spans[begin]),4,"#183a3f");
  }
}

function paint() {
  const [time,input,output]=frames[at];
  text("time",ms(time));text("reading","输入 "+fixed(input,2)+"°　输出 "+fixed(output,2)+"°");
  $("cursor").value=at;$("prev").disabled=at===begin;$("next").disabled=at===end;
  drawMachine();drawTime();
}

function pause() {
  if(loop)cancelAnimationFrame(loop);
  loop=0;text("play","▶");$("play").setAttribute("aria-label","播放所选时段");
}
function seek(i) {
  pause();at=Math.min(end,Math.max(begin,i));paint();
}
function play() {
  if(loop){pause();return}
  if(at===end)at=begin;
  const initial=at,stamp=performance.now();
  text("play","Ⅱ");$("play").setAttribute("aria-label","暂停");
  const advance=time=>{
    at=Math.min(end,initial+Math.floor(Math.max(0,time-stamp)*1000*speed/run.sketch.step_us));
    paint();
    if(at===end)pause();else loop=requestAnimationFrame(advance);
  };
  loop=requestAnimationFrame(advance);
}

function show(i,keep=false) {
  pause();
  begin=Math.min(i,total()-1);end=Math.min(total(),begin+width);
  low=high=begin;
  for(let j=begin+1;j<=end;j++) {
    if(frames[j][2]<frames[low][2])low=j;
    if(frames[j][2]>frames[high][2])high=j;
  }
  const span=frames[high][2]-frames[low][2], full=end-begin===width;
  const status=!full?"末段不完整":!goal()?"未设要求":span>=goal()?"样本内达到":"不足";
  text("scopeTitle",full?"所选时段的摆幅":"末段已记录的摆幅");
  text("span",deg(span)); text("verdict",status);
  $("verdict").className=!full||!goal()?"":span>=goal()?"met":"short";
  text("margin",goal()&&full?"要求 ≥ "+goal()+"°":"仅列出读数");
  for(const [id,name,j] of [["low","最低",low],["high","最高",high]]) {
    nodes(id,document.createTextNode(name+"  "+deg(frames[j][2])),el("span",ms(frames[j][0])+"  ↗"));
    $(id).onclick=()=>seek(j);
  }
  text("when",ms(frames[begin][0])+" — "+ms(frames[end][0]));
  $("ask").disabled=!full;
  text("exportInfo",full?"复算问题 · JSON":"末段不完整，无法带走整段");
  $("start").value=Math.min(begin,total()-width);
  $("cursor").min=begin;$("cursor").max=end;
  mark("slices",begin%width?-1:begin/width);
  at=keep&&at>=begin&&at<=end?at:begin;
  paint();drawSpans();
}

function table() {
  const counts=r=>r.finding==="no_target"?"仅列读数":
    r.windows.filter(s=>s.finding==="within_samples").length+" / "+r.windows.length+(r.status==="not_checked"?"（含未检）":"");
  const rows=designs.flatMap((pair,i)=>pair.map((r,j)=>{
    const roll=r.swing.rolling;
    const link=button(labels[i],()=>{select(i,j);$("top").scrollIntoView()});
    link.className="text";
    return [link,stepName(r),description(r.evaluation.target_status),counts(r.swing),
            r.swing.min_swing_deg?roll.below_count+" / "+roll.start_count:"未设要求",deg(roll.worst.span_deg),
            ms(roll.worst.from_us)];
  }));
  const m=makeTable(["草图","步长","全程原目标","从零分段达到","不足的起点","最小摆幅","对应起点"],rows);
  m.querySelectorAll("tbody tr")[design*designs[0].length+step].className="active";
  nodes("matrix",m);
}

function select(i,j,initial) {
  pause();design=i;step=j;run=designs[i][j];frames=run.frames;
  const {swing:s,sketch:d}=run;
  width=s.window_us/d.step_us;box=limits(frames);spans=allSpans();
  mark("designs",i);mark("step",j);
  text("origin","GENESIS　／　逐段摆幅　·　"+(d.example?"示例仿真":"项目仿真"));
  text("lead","连续运行 "+ms(frames.at(-1)[0])+"。每次量 "+ms(s.window_us)+"，先看从零开始的几段，再拖动起点，找出摆幅最小的时段。");
  text("source",(d.example?"示例":"项目")+"　/　"+d.bars.length+" 杆　/　平面投影");
  text("end",ms(frames.at(-1)[0]));$("start").max=total()-width;$("start").disabled=total()===width;
  nodes("slices",...s.windows.map((r,k)=>{
    const b=button("第 "+(k+1)+" 段"+(r.finding==="not_checked"?" · 未检":""),()=>show(k*width));
    const val=el("b",fixed(r.span_deg,3)+"°");
    if(goal()&&r.finding!=="not_checked")val.style.color=color(r.span_deg>=goal());
    b.append(val);return b;
  }));
  const r=s.rolling;
  text("summary","最小摆幅 "+deg(r.worst.span_deg)+"。"+(goal()?r.start_count+" 个起点中，"+r.below_count+" 个不足 "+goal()+"°。":"只读数，未设最低摆幅。"));
  text("hint",goal()?"横轴为起点，虚线为要求。橙点标最小值，深色点跟随选择。":"横轴为起点，纵轴为摆幅。点击曲线选择起点。");
  text("specs","驱动 "+d.torque_nm+" N·m，阻尼 "+d.damping_nm_s_per_rad+" N·m·s/rad，重力 Y "+d.gravity_y_m_s2+" m/s²。"+(d.stack?"板厚 "+d.thickness_mm+" mm，孔径 "+d.stack.bore_diameter_mm+" mm。":"共面草图。"));
  text("drawing",d.pins_mm.map(([x,y],k)=>char(k)+" ("+x+", "+y+")").join("　")+" mm");
  text("caseId",run.experiment_fingerprint.slice(0,16)+" · "+stepName(run));
  $("sketch").href="Evidence/"+run.folder+"/sketch.json";
  $("record").href="Evidence/"+run.folder+"/study.json";
  showParts(run.bom);table();
  // A short tail remains a short tail at both step sizes.
  const tail=Math.floor(total()/width)*width;
  if(initial!==undefined && (initial<0 || initial>=total() || (initial>total()-width && initial!==tail))) {
    show(worst());
    text("exportInfo","链接中的起点无效，已定位到最小摆幅。");
  } else show(initial===undefined?worst():initial);
}
function draggable(id,fn) {
  const c=$(id);
  const move=e=>{
    const r=c.getBoundingClientRect();
    fn(Math.min(1,Math.max(0,(e.clientX-r.left)/r.width)));
  };
  c.onpointerdown=e=>{c.setPointerCapture(e.pointerId);move(e)};
  c.onpointermove=e=>{if(c.hasPointerCapture(e.pointerId))move(e)};
}

switcher("designs",labels,i=>select(i,step));
switcher("step",designs[0].map(stepName),j=>{
  const from=frames[begin][0], dt=designs[design][j].sketch.step_us;
  if(from%dt) {
    mark("step",step);
    text("exportInfo",ms(from)+" 不在 "+dt+" μs 的采样帧上。请先移动起点。");
    return;
  }
  select(design,j,from/dt);
});
$("ask").onclick=()=>{
  if(end-begin!==width)return;
  const name="ask-swing-"+run.folder+"-"+frames[begin][0]+".json";
  download(exportSwingQuestion(run,begin,end,low,high),"application/json",name);
};
$("cursor").oninput=e=>seek(+e.target.value);
$("start").oninput=e=>show(+e.target.value);
$("prev").onclick=()=>seek(at-1);$("next").onclick=()=>seek(at+1);
$("weak").onclick=()=>show(worst());$("play").onclick=play;
$("speed").onclick=()=>{
  pause();speed=speed===1 ? .125 : speed*2;text("speed",speed+" ×");
};
let grab=0;
$("plot").addEventListener("pointerdown",e=>{
  const r=$("plot").getBoundingClientRect(), t=total()*(e.clientX-r.left)/r.width;
  grab=t>=begin&&t<=end?t-begin:width/2;
});
draggable("plot",t=>show(Math.max(0,Math.min(total()-width,Math.round(t*total()-grab)))));
draggable("variation",t=>show(Math.round((total()-width)*t)));
const openHash=()=>{
  const args=location.hash.match(/^#m(\d+)(?:-s(\d+))?(?:-f(\d+))?$/);
  if(!args)return false;
  const a=Number(args[1])-1,b=Number(args[2]||1)-1;
  if(!designs[a]?.[b])return false;
  select(a,b,args[3]===undefined?undefined:Number(args[3]));return true;
};
if(!openHash())select(0,0);
addEventListener("hashchange",openHash);
addEventListener("resize",()=>{paint();drawSpans()});
document.addEventListener("visibilitychange",()=>{if(document.hidden)pause()});
