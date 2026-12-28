// A schematic made directly from the sampled endpoints, in millimetres.
const metal = [
  ["#edb45d", "#ffe3ad", "#f3b454", "#be772e", "#674224"],
  ["#adbcca", "#ecf3f6", "#bfced6", "#829dab", "#365369"],
  ["#58cbb1", "#b1f8da", "#54cfb7", "#29978d", "#105952"],
  ["#a3acf1", "#dde0ff", "#aab6ef", "#7780bc", "#414b79"]
];

function surface(canvas) {
  const {width, height} = canvas.getBoundingClientRect();
  const dpi = Math.min(3, window.devicePixelRatio || 1);
  const w = Math.max(1, Math.round(width * dpi)), h = Math.max(1, Math.round(height * dpi));
  if (canvas.width !== w || canvas.height !== h) { canvas.width = w; canvas.height = h; }
  const c = canvas.getContext("2d");
  c.setTransform(dpi, 0, 0, dpi, 0, 0);
  c.clearRect(0, 0, width, height);
  return {c, width, height};
}

function line(c, x, y, a, b, color, width = 1) {
  c.strokeStyle = color; c.lineWidth = width;
  c.beginPath(); c.moveTo(x, y); c.lineTo(a, b); c.stroke();
}
function disk(c, x, y, r, fill, stroke, width = 1) {
  c.beginPath(); c.arc(x, y, r, 0, 2 * Math.PI);
  if (fill) { c.fillStyle = fill; c.fill(); }
  if (stroke) { c.strokeStyle = stroke; c.lineWidth = width; c.stroke(); }
}
function roundBox(c, x, y, w, h, r, fill, stroke) {
  c.beginPath(); c.roundRect(x, y, w, h, r);
  if (fill) { c.fillStyle = fill; c.fill(); }
  if (stroke) { c.strokeStyle = stroke; c.lineWidth = 1; c.stroke(); }
}
function font(size, weight = 400) { return weight + " " + size + "px Consolas, monospace"; }
function gradient(c, x, y, u, v, stops) {
  const fill = c.createLinearGradient(x, y, u, v);
  for (const [t, color] of stops) fill.addColorStop(t, color);
  return fill;
}

function bounds(trace, tips) {
  const box = [Infinity, Infinity, -Infinity, -Infinity];
  function add(x, y) {
    box[0] = Math.min(box[0], x); box[1] = Math.min(box[1], y);
    box[2] = Math.max(box[2], x); box[3] = Math.max(box[3], y);
  }
  for (const frame of trace.frames) {
    for (let i = 3; i < frame.length; i += 2) add(frame[i], frame[i + 1]);
  }
  if (tips) for (const tip of tips) add(...tip);
  return box;
}

function projection(width, height, box, sketch, compact) {
  const pad = width > 500 ? 45 : 26;
  const upper = compact ? 48 : width > 500 ? 73 : 52;
  const lower = compact ? 37 : width > 500 ? 62 : 43;
  const [a, b, x, y] = box;
  const scale = Math.min(Math.max(1, width - 2*pad)/(x-a+sketch.width_mm),
    Math.max(1, height-upper-lower)/(y-b+sketch.width_mm));
  const left = width/2 - scale*(a+x)/2, top = (height+upper-lower)/2 + scale*(y+b)/2;
  return {
    left, top, scale, screen: (x, y) => [left + x*scale, top - y*scale],
    world: (u, v) => [(u - left)/scale, (top - v)/scale]
  };
}

function background(c, width, height, map) {
  const {left, top, scale} = map;
  c.fillStyle = gradient(c, 0, 0, width, height, [[0, "#123740"], [.55, "#113140"], [1, "#102936"]]);
  c.fillRect(0, 0, width, height);
  const major = 10 ** Math.floor(Math.log10(94/scale));
  const grid = major * scale < 27 ? major * 5 : major * scale < 50 ? major * 2 : major;
  const pitch = grid * scale;
  for (const step of [pitch/4, pitch]) {
    const color = step === pitch ? "#c4e5eb17" : "#d6eef408";
    for (let x = left % step; x < width; x += step) line(c, x, 0, x, height, color);
    for (let y = top % step; y < height; y += step) line(c, 0, y, width, y, color);
  }
  c.save(); c.setLineDash([6, 5]);
  line(c, 0, top, width, top, "#8bb4c442"); line(c, left, 0, left, height, "#8bb4c442"); c.restore();
  const x = width > 500 ? 23 : 14, y = height - 16;
  line(c, x, y, x+pitch, y, "#b5ced1"); line(c, x, y-3, x, y+3, "#b5ced1");
  line(c, x+pitch, y-3, x+pitch, y+3, "#b5ced1");
  c.textAlign = "left"; c.fillStyle = "#b5ced1"; c.font = font(11); c.fillText(+grid.toPrecision(3) + " mm", x, y-7);
}

function anchor(c, x, y, r) {
  c.save(); c.translate(x, y);
  c.fillStyle = "#597281"; c.strokeStyle = "#c2d8df"; c.lineWidth = 1;
  c.beginPath(); c.moveTo(-r*1.5, r*1.65); c.lineTo(0, -r*.7);
  c.lineTo(r*1.5, r*1.65); c.closePath(); c.fill(); c.stroke();
  const floor = r*1.65;
  for (let i=-4; i<=4; i++) line(c, r*.45*i, floor, r*(.45*i-.4), floor+r*.53, "#88a1a9", 1);
  line(c, -r*2.1, floor, r*2.1, floor, "#d9ecee", 2); c.restore();
}

function rod(c, a, b, radius, tone) {
  const [x,y] = a, dx = b[0]-x, dy = b[1]-y, length = Math.hypot(dx, dy);
  const r = radius, edge = Math.min(4, .2*r);
  c.save(); c.translate(x, y); c.rotate(Math.atan2(dy, dx));
  c.shadowBlur = Math.min(12,r); c.shadowOffsetY = 6; c.shadowColor = "#001522bb";
  roundBox(c, -r, -r+edge, length+2*r, 2*r, edge, tone[4]);
  c.shadowColor = "transparent"; c.shadowBlur = 0; c.shadowOffsetY = 0;
  const fill = gradient(c, 0,-r,0,r, [[0,tone[1]],[.07,tone[0]],[.25,tone[1]],[.78,tone[2]],[1,tone[3]]]);
  roundBox(c, -r, -r, length+2*r, 2*r, edge, fill, tone[1]);
  if (length > r*3.8) {
    line(c, r*1.3, -r*.36, length-r*1.3, -r*.36, "#ffffff4f");
    line(c, r*1.3, r*.36, length-r*1.3, r*.36, "#03172135");
    c.setLineDash([4,5]); line(c, r*1.3, 0, length-r*1.3, 0, tone[4]+"88");
  }
  c.restore();
}

function joint(c, x, y, r, fixed) {
  const steel = gradient(c, x-r, y-r, x+r, y+r, [[0,"#f7ffff"],[.43,"#bcccd4"],[.68,"#657e8a"],[1,"#e0ecef"]]);
  disk(c,x,y,r,"#10212b","#ffffff85");
  disk(c,x,y,r*.79,steel,"#253b43");
  disk(c,x,y,r*.54,"#182f3a","#d9e8e8");
  if (fixed) {
    disk(c,x,y,r*.34,steel);
    line(c,x-r*.18,y+r*.14,x+r*.18,y-r*.14,"#324b59",1.5);
  } else disk(c,x-.05*r,y-.08*r,r*.22,"#c5d7da");
}

function tracePath(c, ink, a, b, map, color, width) {
  c.save(); c.lineWidth = width; c.strokeStyle = color; c.lineJoin = "round"; c.lineCap = "round";
  c.beginPath();
  for (let i=a; i<=b; i++) {
    const [x,y] = map.screen(...ink[i]);
    if (i === a) c.moveTo(x,y); else c.lineTo(x,y);
  }
  c.stroke(); c.restore();
}

function mechanism(canvas, trace, cursor, ink, marker, box, frozen, showTrail, compact = false) {
  const {c, width, height} = surface(canvas);
  const s = trace.sketch;
  const map = projection(width,height,box,s,compact);
  background(c,width,height,map);
  const frame = trace.frames[cursor];
  const links = s.bars.map((_,i) => {
    const [x,y,a,b] = endpoints(frame,i);
    return [map.screen(x,y),map.screen(a,b)];
  });
  const pins = [];
  for (const i of s.fixed) pins[i] = map.screen(...s.pins_mm[i]);
  s.bars.forEach(([a,b],i) => {
    pins[a] ??= links[i][0];
    pins[b] ??= links[i][1];
  });
  const r = clamp(map.scale*s.width_mm/2, 3.5, width*.06);
  const bearing = clamp(.75*r,4,18);
  for (const i of s.fixed) anchor(c, ...pins[i], bearing);
  // Overlay the coupler last, so the two ideal hinges remain easy to locate.
  const order = links.map((_,i) => i).sort((i,j) => Number(i === marker.bar) - Number(j === marker.bar));
  for (const i of order) rod(c, ...links[i], r, metal[i % metal.length]);
  if (showTrail) {
    tracePath(c, ink, 0, ink.length-1, map, "#072b38ab", 4);
    tracePath(c, ink, 0, ink.length-1, map, "#ffbf7a", 1.65);
    tracePath(c, ink, Math.max(0,cursor-Math.round(60000/s.step_us)), cursor, map, "#ff8254", 3.2);
  }
  if (frozen) {
    const [x,y] = map.screen(...frozen.center_mm);
    const a = frozen.travel_mm*map.scale/2;
    c.save(); c.translate(x,y); c.rotate(-frozen.direction_deg*Math.PI/180);
    line(c,-a,0,a,0,"#ffedb0",2);
    for (const u of [-a,a]) {
      line(c,u,-9,u,9,"#072d34",3);
      line(c,u,-9,u,9,"#fff0b9",1.7);
    }
    c.restore();
  }
  const tip = map.screen(...ink[cursor]);
  pins.forEach(([x,y], i) => {
    const fixed = s.fixed.includes(i);
    joint(c,x,y,bearing,fixed);
    const side = x < width/2 ? -1 : 1;
    const dx = x+side*(bearing+10), dy = y-bearing*.83;
    roundBox(c,dx-8,dy-11,16,20,4,"#0e2635cc");
    c.textAlign = "center"; c.font = font(13,600); c.fillStyle = fixed ? "#91f1ce" : "#e3f0f3";
    c.fillText(String.fromCharCode(65+i),dx,dy+4);
  });
  const [px,py] = tip;
  const center = map.screen(...penAt(frame,{...marker,normal_mm:0}));
  if (Math.hypot(center[0]-px,center[1]-py) > 10) {
    line(c,...center,px,py,"#132c36cc",2);
    disk(c,...center,2.6,"#142f39","#ffffff");
  }
  disk(c,px,py,12,"#ffb57230","#ffceac77");
  disk(c,px,py,7,"#e95528","#fff9ed",2);
  disk(c,px,py,2,"#fff");
  if (width>480 && px>20 && px<width-60 && py>94) {
    line(c,px+7,py-7,px+24,py-25,"#ffbf8f");
    line(c,px+24,py-25,px+33,py-25,"#ffbf8f");
    c.font = font(13,600); c.textAlign = "left"; c.fillStyle = "#ffd2a1"; c.fillText("P",px+37,py-21);
  }
  return map;
}

// Magnify the measured lateral direction. Never interpolate a crossing or
// promote an off-corridor bracket sample to an in-travel measurement.
function profile(canvas, trace, cursor, pen, frozen, pass, sharedRange = 0) {
  const {c, width, height} = surface(canvas);
  const x0 = 51, w = Math.max(width-x0-12,1), mid = (height-15)/2, amplitude = mid-9;
  const step = trace.sketch.step_us;
  const origin = trace.frames[0][0];
  const start = (pass.start_us-origin)/step, end = (pass.end_us-origin)/step;
  const limit = frozen.band_mm/2, range = Math.max(pass.max_offset_mm*1.04, limit*1.16, sharedRange);
  const a = frozen.direction_deg*Math.PI/180, ca = Math.cos(a), sa = Math.sin(a);
  const samples = [];
  for (let i = start; i <= end; i++) {
    const dx = pen[i][0]-frozen.center_mm[0], dy = pen[i][1]-frozen.center_mm[1];
    const u = ca*dx+sa*dy, v = ca*dy-sa*dx;
    samples.push({x:x0+w*(.5+u/frozen.travel_mm), y:mid-amplitude*v/range, deviation:v,
      inside:Math.abs(u)<=frozen.travel_mm/2, bad:Math.abs(v)>limit, index:i});
  }
  const bound = amplitude*limit/range;
  c.fillStyle="#e2f3ec"; c.fillRect(x0,mid-bound,w,2*bound);
  c.font=font(11); c.fillStyle="#506269"; c.textAlign="right";
  for (const sign of [1,0,-1]) {
    const y = mid-bound*sign;
    const tick = bound < 14 ? range : limit;
    const labelY = bound < 14 ? mid-amplitude*sign : y;
    c.fillText(sign ? (sign>0?"+":"−")+tick.toFixed(2) : "0",x0-11,labelY+4);
    c.setLineDash(sign?[4,3]:[]);
    line(c,x0,y,x0+w,y,sign?"#50867a":"#8bb5ab80");
  }
  c.setLineDash([]);
  for (const x of [x0,x0+w]) line(c,x,mid-bound-5,x,mid+bound+5,"#42766b77");
  c.textAlign="left"; c.fillText("0",x0,height-2);
  c.textAlign="right"; c.fillText(frozen.travel_mm+" mm",x0+w,height-2);
  c.textAlign="center"; c.fillText((pass.start_us/1000)+" – "+(pass.end_us/1000)+" ms",x0+w/2,height-2);
  for (const t of samples) disk(c,t.x,t.y,t.bad?2.15:1.28,t.bad?"#dd4b21":"#00665b");
  const at = samples[cursor-start];
  if (at) {
    line(c,at.x,4,at.x,height-17,"#113b3b77");
    disk(c,at.x,at.y,5,at.bad?"#cd381c":"#0c514d","#fff",2);
    if (!at.inside) disk(c,at.x,at.y,7,null,"#bc5527");
  }
  return samples;
}
