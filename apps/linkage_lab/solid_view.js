// GLB vertices are already in the initial world frame. Each snapshot describes
// the part's absolute COM and orientation, in metres and scalar-first order.
function worldPoint([x,y,z], [cx,cy,cz,w,i,j,k]) {
  const u=2*(j*z-k*y), v=2*(k*x-i*z), t=2*(i*y-j*x);
  return [x+w*u+j*t-k*v+1000*cx, y+w*v+k*u-i*t+1000*cy, z+w*t+i*v-j*u+1000*cz];
}

function solidViewer(canvas) {
  const ctx=canvas.getContext("2d");
  const colors=[[98,149,183],[250,181,80],[208,223,231],[73,211,179],[218,149,178],[160,165,221]];
  let parts=[], poses, bounds, pixels, depth, w, h, ratio, drag;
  let yaw=.24, tilt=.67, zoom=1, panX=0, panY=0;
  const clamp=(x,a,b)=>Math.max(a,Math.min(b,x));

  // The envelope is only for framing. Never infer clearance from the display mesh.
  function setModel(model, selected) {
    const lo=[Infinity,Infinity,Infinity], hi=lo.map(v=>-v);
    parts=[];
    model.mesh.forEach(({vertices,indices,id},i)=>{
      if (selected && !selected.includes(id)) return;
      const com=model.frames[0][3][i];
      const local=vertices.map(row=>row.map((x,j)=>x-1000*com[j]));
      parts.push({local, indices, i});
      const ends=[0,1,2].map(j=>{
        const xs=local.map(row=>row[j]);
        return [Math.min(...xs), Math.max(...xs)];
      });
      for (const [,,,frame] of model.frames) {
        for (let mask=0; mask<8; mask++) {
          const corner=ends.map((pair,j)=>pair[(mask>>j)&1]);
          const p=worldPoint(corner,frame[i]);
          for (let j=0;j<3;j++) {
            lo[j]=Math.min(lo[j],p[j]); hi[j]=Math.max(hi[j],p[j]);
          }
        }
      }
    });
    bounds={center:lo.map((x,j)=>(x+hi[j])/2), span:lo.map((x,j)=>hi[j]-x)};
    panX=panY=0; zoom=1;
  }

  // Orthographic depth buffer. Resolve occlusion per pixel so drilled faces,
  // edges and the interiors of bores remain distinguishable on offline clients.
  function drawFace(a,b,c,rgb) {
    const ux=b[0]-a[0], uy=b[1]-a[1], uz=b[2]-a[2];
    const vx=c[0]-a[0], vy=c[1]-a[1], vz=c[2]-a[2];
    const area=ux*vy-uy*vx;
    if (area>=-1e-7) return;
    const x0=Math.max(0,Math.ceil(Math.min(a[0],b[0],c[0])));
    const y0=Math.max(0,Math.ceil(Math.min(a[1],b[1],c[1])));
    const x1=Math.min(w-1,Math.floor(Math.max(a[0],b[0],c[0])));
    const y1=Math.min(h-1,Math.floor(Math.max(a[1],b[1],c[1])));
    // Screen Y points down, so the outward normal is -(u cross v).
    const nx=uz*vy-uy*vz, ny=ux*vz-uz*vx;
    const light=(-.38*nx-.65*ny-.66*area)/Math.hypot(nx,ny,area);
    const shade=.54+.54*Math.max(0,light);
    const red=rgb[0]*shade, green=rgb[1]*shade, blue=rgb[2]*shade;
    const buf=pixels.data;
    for (let y=y0;y<=y1;y++) {
      let s=(x0-a[0])*vy-(y-a[1])*vx, t=ux*(y-a[1])-uy*(x0-a[0]);
      for (let x=x0;x<=x1;x++,s+=vy,t-=uy) {
        if (s>0 || t>0 || s+t<area) continue;
        const p=y*w+x, z=a[2]+(uz*s+vz*t)/area;
        if (z<=depth[p]) continue;
        depth[p]=z;
        buf[p*4]=red; buf[p*4+1]=green; buf[p*4+2]=blue; buf[p*4+3]=255;
      }
    }
  }

  function draw(frame) {
    if (frame) poses=frame;
    if (!poses || !canvas.clientWidth || !canvas.clientHeight) return;
    ratio=Math.min(2,Math.sqrt(1600000/(canvas.clientWidth*canvas.clientHeight)));
    w=Math.round(canvas.clientWidth*ratio); h=Math.round(canvas.clientHeight*ratio);
    if (!pixels || pixels.width!==w || pixels.height!==h) {
      canvas.width=w; canvas.height=h;
      pixels=ctx.createImageData(w,h); depth=new Float64Array(w*h);
    }
    depth.fill(-Infinity); pixels.data.fill(0);
    const ca=Math.cos(yaw), sa=Math.sin(yaw), ct=Math.cos(tilt), st=Math.sin(tilt);
    const {center,span:[sx,sy,sz]}=bounds;
    const fitX=Math.abs(ca)*sx+Math.abs(sa)*sy;
    const fitY=Math.abs(ct)*(Math.abs(sa)*sx+Math.abs(ca)*sy)+Math.abs(st)*sz;
    const scale=zoom*Math.min(.92*w/fitX,.9*h/fitY);
    for (const {local,indices,i} of parts) {
      const projected=local.map(p=>{
        const v=worldPoint(p,poses[i]);
        const x=v[0]-center[0], y=v[1]-center[1], z=v[2]-center[2];
        const u=ca*x-sa*y, t=sa*x+ca*y;
        return [w/2+panX*ratio+scale*u,h/2+panY*ratio-scale*(ct*t+st*z),scale*(ct*z-st*t)];
      });
      for (let j=0;j<indices.length;j+=3) {
        drawFace(projected[indices[j]],projected[indices[j+1]],projected[indices[j+2]],colors[i%colors.length]);
      }
    }
    ctx.putImageData(pixels,0,0);
  }

  function orient(a=.24,t=.67) {
    yaw=a; tilt=t; zoom=1; panX=panY=0;
    draw();
  }
  function magnify(factor,x=0,y=0) {
    const before=zoom;
    zoom=clamp(zoom*factor,.45,12);
    panX=x+(panX-x)*zoom/before; panY=y+(panY-y)*zoom/before;
    draw();
  }
  canvas.onpointerdown=e=>{
    if (!e.isPrimary) return;
    canvas.setPointerCapture(e.pointerId);
    drag={id:e.pointerId,x:e.clientX,y:e.clientY,pan:e.shiftKey||e.button===1};
  };
  canvas.onlostpointercapture=()=>{drag=null;};
  canvas.onpointermove=e=>{
    if (!drag || e.pointerId!==drag.id) return;
    const dx=e.clientX-drag.x, dy=e.clientY-drag.y;
    drag.x=e.clientX; drag.y=e.clientY;
    if (drag.pan) { panX+=dx; panY+=dy; }
    else { yaw+=dx*.009; tilt=clamp(tilt+dy*.009,-Math.PI,Math.PI); }
    draw();
  };
  canvas.onwheel=e=>{
    e.preventDefault();
    magnify(e.deltaY<0?1.14:1/1.14,e.offsetX-canvas.clientWidth/2,e.offsetY-canvas.clientHeight/2);
  };
  canvas.ondblclick=()=>orient();
  new ResizeObserver(()=>draw()).observe(canvas);
  return {setModel,draw,orient,magnify,color:i=>"rgb("+colors[i%colors.length].join(",")+")"};
}
