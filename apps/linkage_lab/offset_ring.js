// Link each measured direction to its original group, exact position, paired
// passage and step. The angular control selects records, never interpolates.
function directionDial(plan) {
  const entries=[];
  for (const [groupIndex,set] of groups.entries()) {
    for (const [site,row] of set.positions.entries()) {
      if (site) entries.push({groupIndex,site,row,angle:entries.length*plan.step_deg});
    }
  }
  if (entries.length*plan.step_deg!==360 || entries.length!==plan.offsets_mm.length ||
      entries.some(({row},i)=>row.offset_mm.some((x,j)=>x!==plan.offsets_mm[i][j]))) {
    throw Error("圆周计划与记录位置不同，不能显示方向分布");
  }
  $("dial").hidden=false;
  $("groups").classList.add("compact");
  text("spin","R "+coord(plan.radius_mm)+" mm　/　每 "+plan.step_deg+"°");
  text("heading","同样的偏移量，哪个方向最吃紧？");
  const problematic=row=>row.status!=="within_samples";
  const first=entries.findIndex(e=>problematic(e.row));
  let shown=-1;
  const ring=$("compass"), ctx=ring.getContext("2d");
  const tone={within_samples:"#65e2b7",missed:"#ff8967",disagreement:"#ffc05c",unresolved:"#ddd1fc",not_checked:"#97a8b1"};
  const count=entries.filter(e=>!problematic(e.row)).length;
  const locationAt=index=>{
    const angle=index*plan.step_deg*Math.PI/180;
    return [315+243*Math.cos(angle),315-243*Math.sin(angle)];
  };
  function paint() {
    ctx.clearRect(0,0,630,630);
    ctx.beginPath(); ctx.arc(315,315,280,0,2*Math.PI);
    ctx.fillStyle="#102e38"; ctx.fill();
    const label=(str,x,y,color,size)=>{
      ctx.textAlign="center"; ctx.textBaseline="middle";
      ctx.fillStyle=color; ctx.font="600 "+size+"px 'Segoe UI', 'Microsoft YaHei UI', sans-serif";
      ctx.fillText(str,x,y);
    };
    ctx.strokeStyle="#4d6974"; ctx.lineWidth=2;
    ctx.beginPath(); ctx.arc(315,315,211,0,Math.PI*2);ctx.stroke();
    for (const [x,y,t] of [[315,14,"90°"],[612,315,"0°"],[315,615,"270°"],[25,315,"180°"]])
      label(t,x,y,"#4f6466",20);
    for (const [i,e] of entries.entries()) {
      const [x,y]=locationAt(i), color=tone[e.row.status]||tone.not_checked;
      if (shown===i) {
        ctx.strokeStyle="#ffffff"; ctx.lineWidth=4;
        ctx.beginPath(); ctx.moveTo(315+(x-315)*.75,315+(y-315)*.75);
        ctx.lineTo(x,y); ctx.stroke();
        ctx.beginPath(); ctx.arc(x,y,13,0,Math.PI*2); ctx.stroke();
      }
      ctx.fillStyle=color;
      if (problematic(e.row)) ctx.fillRect(x-8,y-8,16,16);
      else { ctx.beginPath(); ctx.arc(x,y,6.5,0,2*Math.PI); ctx.fill(); }
    }
    label(count+" / "+entries.length,315,270,"#e9fff7",76);
    label("方向满足",315,340,"#a0d6cd",32);
    label(shown<0?"原位":entries[shown].angle+"°",315,403,shown<0?"white":tone[entries[shown].row.status],39);
  }
  function move(i) {
    const item=entries[(i+entries.length)%entries.length];
    const bad=item.row.encounters.findIndex(problematic);
    const event=item.row.encounters[bad];
    const side=event && event.original_step?.status==="within_samples" && event.smaller_step?.status!=="within_samples"?1:0;
    changeGroup(item.groupIndex,item.site,Math.max(0,bad),side);
  }
  function after(test) {
    for(let d=1;d<=entries.length;d++){
      const i=(shown+d)%entries.length;
      if(test(entries[i].row)){ move(i);return; }
    }
  }
  $("angleRange").max=entries.length-1;
  $("angleRange").oninput=e=>move(Number(e.target.value));
  $("degrees").onchange=e=>move(Number(e.target.value));
  $("prevAngle").onclick=()=>move(shown<0?-1:shown-1);
  $("nextAngle").onclick=()=>move(shown+1);
  $("atOrigin").onclick=()=>changeSite(0);
  $("nextException").disabled=first<0;
  $("nextException").onclick=()=>after(problematic);
  nodes("degrees",...entries.map(({angle},i)=>new Option(angle+"°",String(i))));
  for (const [code,name] of Object.entries(names)) {
    const n=entries.filter(e=>e.row.status===code).length;
    if (!n) continue;
    const b=button(name+" "+n,()=>after(row=>row.status===code));
    b.className="badge "+(klass[code]||"");
    $("directionCounts").append(b);
  }
  ring.onclick=e=>{
    const x=e.offsetX/ring.clientWidth-.5,y=.5-e.offsetY/ring.clientHeight;
    const r=Math.hypot(x,y);
    if (r<.20) {changeSite(0);return;}
    if (r>.48) return;
    move(Math.round((360+Math.atan2(y,x)*180/Math.PI)/plan.step_deg));
  };
  $("detailButton").onclick=()=>{
    if (passage) locate(passage.peak_us);
    $("instrument").scrollIntoView({block:"center"});
  };
  function update() {
    shown=entries.findIndex(e=>e.groupIndex===g && e.site===p);
    paint();
    $("degrees").value=String(shown);
    $("angleRange").value=Math.max(0,shown);
    $("angleRange").setAttribute("aria-valuetext",shown<0?"原位":entries[shown].angle+"°");
    $("atOrigin").disabled=shown<0;
    const row=group.positions[p];
    nodes("angleVerdict",display(row.status));
    text("dirTitle",shown<0?"原位":entries[shown].angle+"° · 第 "+(g+1)+" 组");
    const blocks=row.encounters.map((entry,i)=>{
      const rowNode=el("div",null,"row");
      rowNode.append(el("span","第 "+entry.number+" 次"));
      for (const [j,k] of wire.entries()) {
        const s=entry[k];
        const measured=s && Number.isFinite(s.max_offset_mm);
        const b=button(measured?s.step_us+" μs · "+s.max_offset_mm.toFixed(6):"未检",()=>selectPass(i,j));
        b.disabled=!measured;
        b.className=klass[s?.status]||"";
        b.title=(names[s?.status]||"未检")+"，含入口及出口包围帧";
        b.setAttribute("aria-pressed",String(i===hit && j===method));
        rowNode.append(b);
      }
      return rowNode;
    });
    nodes("dirData",...blocks);
    const sample=row.encounters[hit]?.[wire[method]];
    const status=sample?.status;
    text("dirNote",sample?.max_offset_mm==null?row.diagnostic||sample?.diagnostic||"没有完整读数。":
      "第 "+(hit+1)+" 次 · "+sample.step_us+" μs · "+names[status]+"。含包围帧，限值 "+
      frozen.band_mm/2+" mm。行程内越界 "+sample.travel_outside_count+" 帧。");
    $("detailButton").disabled=!sample?.entry_us;
    $("frameAddress").setAttribute("href","#g"+(g+1)+"-p"+p+"-c"+(hit+1)+"-s"+(method+1));
  }
  return {start:()=>move(Math.max(0,first)),update};
}
