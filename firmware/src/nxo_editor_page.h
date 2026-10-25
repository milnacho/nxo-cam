// nxo_editor_page.h — web photo editor. All processing runs on the phone
// (canvas): the camera only serves the page and the original photo, and receives the edited one.
// The FX are a port of nxo_fx.cpp (same numbers, same order, at half resolution and
// upscaled ×2): what you see here is what the camera would do at that intensity.
// The page reads ?file=NAME or ?ram=1 and saves with POST /upload-edit.
#pragma once
#include <pgmspace.h>

static const char EDITOR_HTML[] PROGMEM = R"NXO(<!DOCTYPE html><html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1,maximum-scale=1">
<title>edit</title>
<style>
:root{--m:#f28c28;--d:#401e08;--t:#8a5a2a;--y:#f2de36}
*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}
html,body{height:100%;overflow:hidden;overscroll-behavior:none;background:#000;color:#c9a27a;font:12px monospace}
body{display:flex;flex-direction:column;height:100dvh}
header{display:flex;align-items:center;gap:10px;padding:8px 10px;border-bottom:1px solid var(--d)}
header a{color:var(--m);text-decoration:none;font-size:16px}
.tag{background:var(--m);color:#000;padding:2px 8px;letter-spacing:3px}
#nm{margin-left:auto;color:var(--t)}
#stage{flex:1;min-height:0;display:flex;align-items:center;justify-content:center;padding:8px}
#cv{max-width:100%;max-height:100%;touch-action:none;border:1px solid var(--d)}
nav{display:flex;gap:3px;padding:0 10px}
nav b,.cell{flex:1;border:1px solid var(--d);color:var(--t);text-align:center;padding:7px 0;font-weight:normal;cursor:pointer;user-select:none}
nav b.on{background:var(--m);color:#000;border-color:var(--m)}
.cell.on{border-color:#fff;color:#fff}
#panel{height:150px;overflow-y:auto;overscroll-behavior:contain;padding:10px}
.pane{display:none}.pane.on{display:block}
.grid{display:grid;grid-template-columns:1fr 1fr;gap:4px}
.grid3{display:grid;grid-template-columns:1fr 1fr 1fr;gap:4px;margin-bottom:8px}
.chips{display:flex;gap:4px;margin-bottom:8px}
.row{display:flex;align-items:center;gap:8px;margin-bottom:10px}
.row span{width:64px}.row i{width:22px;text-align:right;color:#fff;font-style:normal}
input[type=range]{flex:1;-webkit-appearance:none;appearance:none;height:14px;background:transparent;border:1px solid var(--d)}
input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:12px;height:12px;background:var(--m);border:0}
input[type=range]::-moz-range-thumb{width:12px;height:12px;background:var(--m);border:0;border-radius:0}
.hint{color:var(--t);margin-top:10px;text-align:center}
footer{display:flex;justify-content:space-between;padding:8px 10px 12px;border-top:1px solid var(--d)}
footer b{border:1px solid var(--d);color:var(--t);padding:7px 14px;font-weight:normal;cursor:pointer}
footer b.go{background:var(--m);color:#000;border-color:var(--m)}
#msg{color:var(--y);align-self:center}
#out{display:none;position:fixed;inset:0;background:#000;z-index:5;flex-direction:column;align-items:center;justify-content:center;gap:12px;padding:16px}
#out.on{display:flex}
#out img{max-width:100%;max-height:80%;border:1px solid var(--d);-webkit-touch-callout:default}
#out p{color:var(--m);text-align:center}
#out b{border:1px solid var(--d);color:var(--t);padding:7px 14px;font-weight:normal;cursor:pointer}
</style></head><body>
<header><a href="/gallery" aria-label="back">&#8592;</a><span class="tag">EDIT</span><span id="nm"></span></header>
<div id="stage"><canvas id="cv"></canvas></div>
<nav><b data-p="adj" class="on">ADJ</b><b data-p="crop">CROP</b><b data-p="fx">FX</b><b data-p="rot">ROT</b></nav>
<div id="panel">
 <div class="pane on" id="adj"></div>
 <div class="pane" id="crop"><div class="chips"></div><p class="hint">DRAG TO MOVE &middot; PINCH TO ZOOM</p></div>
 <div class="pane" id="fx"><div class="chips" id="sorts"></div><div class="grid3" id="fxs"></div><div class="row"><span>INTENSITY</span><input type="range" min="0" max="100" step="5" id="gf"><i id="v_gf"></i></div></div>
 <div class="pane" id="rot"><div class="grid"><b class="cell" id="rotate">&#8635; ROTATE</b><b class="cell" id="flip">&#8644; FLIP</b></div></div>
</div>
<div id="out"><img id="outImg" alt="edited photo"><p>HOLD THE PHOTO TO SAVE OR SHARE</p><b id="outBack">&#8592; BACK TO EDITOR</b></div>
<footer><b id="reset">RESET</b><span id="msg"></span><b class="go" id="save">SAVE &#8595;</b></footer>
<script>
const $=s=>document.querySelector(s), cv=$('#cv');
const q=new URLSearchParams(location.search), ram=q.has('ram'), file=q.get('file')||'';
const base=ram?'LAST PHOTO':file.replace(/\.jpe?g$/i,'');
$('#nm').textContent=base;

const ADJ=[['exp','LIGHT'],['con','CONTRAST'],['sat','COLOR'],['warm','WARMTH']];
const FX=[['chroma','CHROMA'],['sat','SATURATE'],['eight','8-BIT'],['noir','NOIR'],['invert','INVERT']];
const SORTS=['OFF','H','V','EXP'];
const RATIOS=[['ORIG',0],['1:1',1],['4:5',.8],['16:9',16/9]];
let S, tab='adj', frac=[1,1], pending=false, busy=false, preview=null;
const img=new Image();

function fresh(){S={exp:0,con:0,sat:0,warm:0,ratio:0,zoom:1,cx:.5,cy:.5,rot:0,flip:false,fx:{sort:0},gf:30};}
function mk(w,h){const c=document.createElement('canvas');c.width=w;c.height=h;return c;}
function msg(t){$('#msg').textContent=t;}

// Geometry: rotate and flip, then crop by ratio, zoom and center.
function orient(src){
  const sw=src.naturalWidth||src.width, sh=src.naturalHeight||src.height, side=S.rot&1;
  const c=mk(side?sh:sw, side?sw:sh), g=c.getContext('2d');
  g.translate(c.width/2,c.height/2); g.rotate(S.rot*Math.PI/2);
  if(S.flip) g.scale(-1,1);
  g.drawImage(src,-sw/2,-sh/2);
  return c;
}
function cropRect(w,h){
  const a=S.ratio||w/h;
  let cw=w/a>h?h*a:w, ch=cw/a;
  cw/=S.zoom; ch/=S.zoom;
  const x=Math.min(Math.max(S.cx*w-cw/2,0),w-cw), y=Math.min(Math.max(S.cy*h-ch/2,0),h-ch);
  S.cx=(x+cw/2)/w; S.cy=(y+ch/2)/h;
  frac=[cw/w,ch/h];
  return [x,y,cw,ch];
}

// Per-pixel adjustments, from -5 to 5.
function tone(c,g){
  const W=c.width,H=c.height;
  if(S.exp||S.con||S.sat||S.warm){
    const id=g.getImageData(0,0,W,H), d=id.data;
    const gain=Math.pow(2,S.exp*.25), k=1+S.con*.12, sat=1+S.sat*.2, wm=S.warm*5;
    const curve=new Uint8ClampedArray(256);
    for(let v=0;v<256;v++) curve[v]=(v*gain-128)*k+128;
    for(let i=0;i<d.length;i+=4){
      let r=curve[d[i]]+wm, gr=curve[d[i+1]], b=curve[d[i+2]]-wm;
      const l=.299*r+.587*gr+.114*b;
      d[i]=l+(r-l)*sat; d[i+1]=l+(gr-l)*sat; d[i+2]=l+(b-l)*sat;
    }
    g.putImageData(id,0,0);
  }
  const f=S.fx;
  if(f.sort||f.chroma||f.sat||f.eight||f.noir||f.invert) camFx(c,g);
}

// ── Camera FX (port of nxo_fx.cpp) ──
// As on the camera: processed at half resolution and upscaled ×2 with nearest neighbor.
function camFx(c,g){
  const W=c.width,H=c.height,w=Math.ceil(W/2),h=Math.ceil(H/2),t=mk(w,h),tg=t.getContext('2d');
  tg.drawImage(c,0,0,w,h);
  const id=tg.getImageData(0,0,w,h);
  fxProcess(id.data,w,h,S.fx,S.gf/100);
  tg.putImageData(id,0,0);
  g.imageSmoothingEnabled=false; g.drawImage(t,0,0,W,H); g.imageSmoothingEnabled=true;
}
const clamp8=v=>v<0?0:v>255?255:v;
const lumaAt=(d,i)=>(d[i]*77+d[i+1]*150+d[i+2]*29)>>8;
function fxProcess(d,w,h,s,gf){
  const vertical=s.sort===2||s.sort===3;
  if(s.sort===3) sortExp(d,w,h,gf,vertical);
  if(s.sat&&!s.noir){ blackPoint(d,w,h); grayWorld(d,w,h); }
  grade(d,w,h,s,gf);
  if(s.sort===1||s.sort===2) pixelSort(d,w,h,gf,vertical);
  if(s.eight) eightBit(d,w,h,gf);
  if(s.chroma) chromaAb(d,w,h,gf);
}
function blackPoint(d,w,h){
  const N=w*h, sum=[0,0,0]; let n=0;
  for(let p=0;p<N;p+=4){ const i=p*4, y=lumaAt(d,i); if(y>=8&&y<60){ sum[0]+=d[i]; sum[1]+=d[i+1]; sum[2]+=d[i+2]; n++; } }
  if(n<256) return;
  const m=sum.map(v=>Math.floor(v/n)), lo=Math.min(...m), lut=[];
  let any=false;
  for(let c=0;c<3;c++){
    const o=Math.min(24,m[c]-lo); any=any||o>0;
    lut.push(Uint8Array.from({length:256},(_,v)=>clamp8(Math.trunc((v-o)*255/(255-o)))));
  }
  if(!any) return;
  for(let i=0;i<N*4;i+=4){ d[i]=lut[0][d[i]]; d[i+1]=lut[1][d[i+1]]; d[i+2]=lut[2][d[i+2]]; }
}
function grayWorld(d,w,h){
  const N=w*h; let sr=0,sg=0,sb=0,n=0;
  for(let p=0;p<N;p+=4){ const i=p*4, y=lumaAt(d,i); if(y>30&&y<220){ sr+=d[i]; sg+=d[i+1]; sb+=d[i+2]; n++; } }
  if(n<64) return;
  const mr=sr/n,mg=sg/n,mb=sb/n,m=(mr+mg+mb)/3;
  const gain=c=>{const k=m/c; return Math.trunc((k<.7?.7:k>1.6?1.6:k)*256);};
  const gr=gain(mr),gg=gain(mg),gb=gain(mb);
  for(let i=0;i<N*4;i+=4){ d[i]=clamp8(d[i]*gr>>8); d[i+1]=clamp8(d[i+1]*gg>>8); d[i+2]=clamp8(d[i+2]*gb>>8); }
}
function grade(d,w,h,s,gf){
  if(!s.sat&&!s.noir&&!s.invert) return;
  const S2=Math.trunc((2.4+gf*.6)*256), C=Math.trunc((1.2+gf*.3)*256), gamma=1-gf*.3;
  const lut=Uint8Array.from({length:256},(_,i)=>Math.trunc(255*Math.pow(i/255,gamma)+.5));
  for(let i=0;i<w*h*4;i+=4){
    let r=d[i],g=d[i+1],b=d[i+2];
    if(s.noir){ const y=lumaAt(d,i); r=g=b=clamp8(((y-128)*384>>8)+128); }
    else if(s.sat){
      r=lut[r]; g=lut[g]; b=lut[b];
      const y=(r*77+g*150+b*29)>>8;
      r=y+((r-y)*S2>>8); g=y+((g-y)*S2>>8); b=y+((b-y)*S2>>8);
      r=clamp8(((r-128)*C>>8)+128); g=clamp8(((g-128)*C>>8)+128); b=clamp8(((b-128)*C>>8)+128);
    }
    if(s.invert){ r=255-r; g=255-g; b=255-b; }
    d[i]=r; d[i+1]=g; d[i+2]=b;
  }
}
function chromaAb(d,w,h,gf){
  const k=3+Math.trunc(gf*6), row=new Uint8ClampedArray(w*4);
  for(let y=0;y<h;y++){
    const o=y*w*4; row.set(d.subarray(o,o+w*4));
    for(let x=0;x<w;x++){ d[o+x*4]=row[Math.min(w-1,x+k)*4]; d[o+x*4+2]=row[Math.max(0,x-k)*4+2]; }
  }
}
function eightBit(d,w,h,gf){
  const bsz=3+Math.trunc(gf*5), lvl=5-Math.trunc(gf*2), step=Math.floor(255/(lvl-1)), half=step>>1;
  const q=v=>clamp8(Math.floor((v+half)/step)*step);
  for(let by=0;by<h;by+=bsz) for(let bx=0;bx<w;bx+=bsz){
    const y2=Math.min(h,by+bsz),x2=Math.min(w,bx+bsz); let sr=0,sg=0,sb=0,n=0;
    for(let y=by;y<y2;y++) for(let x=bx;x<x2;x++){ const i=(y*w+x)*4; sr+=d[i]; sg+=d[i+1]; sb+=d[i+2]; n++; }
    const r=q(Math.floor(sr/n)),g=q(Math.floor(sg/n)),b=q(Math.floor(sb/n));
    for(let y=by;y<y2;y++) for(let x=bx;x<x2;x++){ const i=(y*w+x)*4; d[i]=r; d[i+1]=g; d[i+2]=b; }
  }
}
// One line (row or column) as a Uint32 per pixel, so H and V share the same code.
function lineIdx(w,h,vertical,j){ const L=vertical?h:w, base=vertical?j:j*w, step=vertical?w:1; return [L,base,step]; }
function sortSpan(line,key,a,b){                 // stable counting sort by luma
  const hist=new Int32Array(257), out=new Uint32Array(b-a);
  for(let j=a;j<b;j++) hist[key[j]+1]++;
  for(let j=1;j<=256;j++) hist[j]+=hist[j-1];
  for(let j=a;j<b;j++) out[hist[key[j]]++]=line[j];
  line.set(out,a);
}
function pixelSort(d,w,h,gf,vertical){
  const lo=50-Math.trunc(gf*30), hi=205+Math.trunc(gf*30), px=new Uint32Array(d.buffer,d.byteOffset,w*h);
  const lines=vertical?w:h;
  for(let j=0;j<lines;j++){
    const [L,base,step]=lineIdx(w,h,vertical,j), line=new Uint32Array(L), key=new Uint8Array(L);
    for(let i=0;i<L;i++){ const p=base+i*step; line[i]=px[p]; key[i]=lumaAt(d,p*4); }
    for(let i=0;i<L;){
      if(key[i]<lo||key[i]>hi){ i++; continue; }
      const a=i; while(i<L&&key[i]>=lo&&key[i]<=hi) i++;
      if(i-a>=4) sortSpan(line,key,a,i);
    }
    for(let i=0;i<L;i++) px[base+i*step]=line[i];
  }
}
// EXP: adaptive luma band ∩ edge-free zones, cuts shared across blocks of lines.
const OP_MEAN=0,OP_MIN=1,OP_MAX=2;
function filter2d(p,w,h,vertical,across,along,op){
  const rx=vertical?across:along, ry=vertical?along:across, line=new Uint8Array(Math.max(w,h));
  const pass=(base,n,stride,r)=>{
    for(let i=0;i<n;i++) line[i]=p[base+i*stride];
    for(let i=0;i<n;i++){
      const a=Math.max(0,i-r), b=Math.min(n-1,i+r); let v=op===OP_MIN?255:0;
      for(let j=a;j<=b;j++){ const x=line[j]; if(op===OP_MEAN) v+=x; else if(op===OP_MIN?x<v:x>v) v=x; }
      p[base+i*stride]=op===OP_MEAN?Math.floor(v/(b-a+1)):v;
    }
  };
  if(rx) for(let y=0;y<h;y++) pass(y*w,w,1,rx);
  if(ry) for(let x=0;x<w;x++) pass(x,h,w,ry);
}
function percentile(hist,n,q){ const t=Math.floor(q*n); let acc=0; for(let v=0;v<256;v++) if((acc+=hist[v])>t) return v; return 255; }
function sortExp(d,w,h,gf,vertical){
  const N=w*h, Y=new Uint8Array(N), M=new Uint8Array(N), E=new Uint8Array(N);
  let seed=0x9E3779B9;
  for(let i=0;i<N;i++){ Y[i]=lumaAt(d,i*4); seed=(Math.imul(seed,31)+Y[i])>>>0; }
  if(!seed) seed=1;
  const rnd=(a,b)=>{ seed=(seed^(seed<<13))>>>0; seed=(seed^(seed>>>17))>>>0; seed=(seed^(seed<<5))>>>0; return a+seed%(b-a); };
  let S1=Y.slice(); filter2d(S1,w,h,vertical,3,1,OP_MEAN);
  const hist=new Uint32Array(256); for(let i=0;i<N;i++) hist[S1[i]]++;
  const lo=percentile(hist,N,.30-gf*.20), hi=percentile(hist,N,.85+gf*.08);
  for(let i=0;i<N;i++) M[i]=S1[i]>=lo&&S1[i]<=hi?1:0;
  filter2d(M,w,h,vertical,1,3,OP_MIN); filter2d(M,w,h,vertical,1,3,OP_MAX);
  filter2d(M,w,h,vertical,1,3,OP_MAX); filter2d(M,w,h,vertical,1,3,OP_MIN);
  S1=Y.slice(); filter2d(S1,w,h,false,2,2,OP_MEAN);
  const t4=Math.trunc((25+gf*45)*4), t2=t4*t4;
  for(let y=0;y<h;y++){
    const r0=Math.max(0,y-1)*w, r1=y*w, r2=Math.min(h-1,y+1)*w;
    for(let x=0;x<w;x++){
      const xl=Math.max(0,x-1), xr=Math.min(w-1,x+1);
      const gx=(S1[r0+xr]+2*S1[r1+xr]+S1[r2+xr])-(S1[r0+xl]+2*S1[r1+xl]+S1[r2+xl]);
      const gy=(S1[r2+xl]+2*S1[r2+x]+S1[r2+xr])-(S1[r0+xl]+2*S1[r0+x]+S1[r0+xr]);
      E[r1+x]=gx*gx+gy*gy<t2?1:0;
    }
  }
  filter2d(E,w,h,vertical,1,2,OP_MIN); filter2d(E,w,h,vertical,1,2,OP_MAX);
  for(let i=0;i<N;i++) M[i]&=E[i];
  const px=new Uint32Array(d.buffer,d.byteOffset,N), lines=vertical?w:h, MIN_LEN=12;
  const varied=(key,a,b)=>{ const hs=new Uint32Array(256); for(let j=a;j<b;j++) hs[key[j]]++; return percentile(hs,b-a,.9)-percentile(hs,b-a,.1)>=20; };
  for(let n=0;n<lines;){
    const nb=rnd(3,12), cuts=[];
    for(let c=-rnd(0,220);cuts.length<24;){ c+=rnd(48,220); if(c>=(vertical?h:w)) break; if(c>0) cuts.push(c); }
    for(let j=n;j<n+nb&&j<lines;j++){
      const [L,base,step]=lineIdx(w,h,vertical,j), line=new Uint32Array(L), key=new Uint8Array(L);
      for(let i=0;i<L;i++){ line[i]=px[base+i*step]; key[i]=Y[base+i*step]; }
      for(let i=0;i<L;){
        if(!M[base+i*step]){ i++; continue; }
        let a=i; while(i<L&&M[base+i*step]) i++;
        const b=i;
        for(const c of cuts) if(c-a>=MIN_LEN&&b-c>=MIN_LEN){ if(varied(key,a,c)) sortSpan(line,key,a,c); a=c; }
        if(b-a>=MIN_LEN&&varied(key,a,b)) sortSpan(line,key,a,b);
      }
      for(let i=0;i<L;i++) px[base+i*step]=line[i];
    }
    n+=nb;
  }
}
function render(src){
  const o=orient(src), [x,y,w,h]=cropRect(o.width,o.height);
  const c=mk(Math.round(w),Math.round(h)), g=c.getContext('2d');
  g.drawImage(o,x,y,w,h,0,0,c.width,c.height);
  tone(c,g);
  return c;
}

function draw(){
  if(pending||!preview) return;
  pending=true;
  requestAnimationFrame(()=>{
    pending=false;
    const c=render(preview), g=cv.getContext('2d');
    cv.width=c.width; cv.height=c.height; g.drawImage(c,0,0);
    if(tab==='crop'){                       // thirds grid while framing
      g.strokeStyle='rgba(242,140,40,.6)'; g.lineWidth=1; g.beginPath();
      for(let i=1;i<3;i++){const X=c.width*i/3,Y=c.height*i/3;g.moveTo(X,0);g.lineTo(X,c.height);g.moveTo(0,Y);g.lineTo(c.width,Y);}
      g.stroke();
    }
  });
}

// Controls
function build(){
  $('#adj').innerHTML=ADJ.map(([k,n])=>`<div class="row"><span data-k="${k}">${n}</span><input type="range" min="-5" max="5" step="1" value="${S[k]}" data-k="${k}"><i id="v_${k}">${S[k]}</i></div>`).join('');
  $('#crop .chips').innerHTML=RATIOS.map(([n,a],i)=>`<b class="cell${S.ratio===a?' on':''}" data-r="${i}">${n}</b>`).join('');
  $('#sorts').innerHTML=SORTS.map((n,i)=>`<b class="cell${S.fx.sort===i?' on':''}" data-s="${i}">${i?'SORT '+n:'NO SORT'}</b>`).join('');
  $('#fxs').innerHTML=FX.map(([k,n])=>`<b class="cell${S.fx[k]?' on':''}" data-f="${k}">${n}</b>`).join('');
  $('#gf').value=S.gf; $('#v_gf').textContent=S.gf;
}
$('#adj').addEventListener('input',e=>{const k=e.target.dataset.k;S[k]=+e.target.value;$('#v_'+k).textContent=S[k];draw();});
$('#adj').addEventListener('dblclick',e=>{const k=e.target.dataset.k;if(k&&e.target.tagName==='SPAN'){S[k]=0;build();draw();}});
$('#crop').addEventListener('click',e=>{const i=e.target.dataset.r;if(i==null)return;S.ratio=RATIOS[i][1];S.zoom=1;build();draw();});
$('#fx').addEventListener('click',e=>{
  const k=e.target.dataset.f, i=e.target.dataset.s;
  if(k) S.fx[k]=!S.fx[k]; else if(i!=null) S.fx.sort=+i; else return;
  build(); draw();
});
$('#gf').addEventListener('input',e=>{S.gf=+e.target.value;$('#v_gf').textContent=S.gf;draw();});
$('#rotate').onclick=()=>{S.rot=(S.rot+1)%4;draw();};
$('#flip').onclick=()=>{S.flip=!S.flip;draw();};
$('#reset').onclick=()=>{fresh();build();draw();msg('');};
document.querySelector('nav').addEventListener('click',e=>{
  const p=e.target.dataset.p; if(!p) return;
  tab=p;
  document.querySelectorAll('nav b,.pane').forEach(n=>n.classList.toggle('on',n.dataset.p===p||n.id===p));
  draw();
});

// Gesture framing: one finger pans, two fingers zoom (CROP only).
const ptr=new Map(); let lastDist=0;
cv.addEventListener('pointerdown',e=>{if(tab!=='crop')return;cv.setPointerCapture(e.pointerId);ptr.set(e.pointerId,[e.clientX,e.clientY]);lastDist=0;});
cv.addEventListener('pointermove',e=>{
  if(!ptr.has(e.pointerId)) return;
  const [px,py]=ptr.get(e.pointerId); ptr.set(e.pointerId,[e.clientX,e.clientY]);
  if(ptr.size===1){
    S.cx-=(e.clientX-px)/cv.clientWidth*frac[0];
    S.cy-=(e.clientY-py)/cv.clientHeight*frac[1];
  }else{
    const [a,b]=[...ptr.values()], dist=Math.hypot(a[0]-b[0],a[1]-b[1]);
    if(lastDist) S.zoom=Math.min(4,Math.max(1,S.zoom*dist/lastDist));
    lastDist=dist;
  }
  draw();
});
['pointerup','pointercancel'].forEach(t=>cv.addEventListener(t,e=>{ptr.delete(e.pointerId);lastDist=0;}));

// Save: at full resolution, copied to the SD and offered to the phone. Native share
// only exists on https; on http the photo is shown so it can be saved with a long press.
$('#save').onclick=async()=>{
  if(busy) return; busy=true;
  msg('RENDERING...');
  await new Promise(r=>setTimeout(r,30));
  const blob=await new Promise(r=>render(img).toBlob(r,'image/jpeg',.92));
  const name=(ram?'LAST':base)+'_E.JPG', photo=new File([blob],name,{type:'image/jpeg'});
  msg('SAVING...');
  const fd=new FormData(); fd.append('photo',blob,name);
  try{
    const r=await fetch('/upload-edit?'+(ram?'ram=1':'name='+encodeURIComponent(file)),{method:'POST',body:fd});
    msg(r.ok?'SAVED':'CAMERA SAVE FAILED');
  }catch(_){msg('CAMERA SAVE FAILED');}
  busy=false;
  offer(photo);
};
async function offer(photo){
  if(navigator.canShare&&navigator.canShare({files:[photo]})){
    try{await navigator.share({files:[photo]});return;}catch(e){if(e.name==='AbortError')return;}
  }
  const im=$('#outImg'); if(im.src) URL.revokeObjectURL(im.src);
  im.src=URL.createObjectURL(photo);
  $('#out').classList.add('on');
}
$('#outBack').onclick=()=>$('#out').classList.remove('on');

img.onload=()=>{
  const s=Math.min(1,1000/Math.max(img.naturalWidth,img.naturalHeight));
  preview=mk(Math.round(img.naturalWidth*s),Math.round(img.naturalHeight*s));
  preview.getContext('2d').drawImage(img,0,0,preview.width,preview.height);
  fresh(); build(); draw();
};
img.onerror=()=>msg('LOAD ERROR');
img.src=ram?'/photo':'/sd/'+encodeURIComponent(file);
</script></body></html>)NXO";
