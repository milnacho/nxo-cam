// nxo_editor_page.h — web photo editor. All processing runs on the phone
// (canvas): the camera only serves the page and the original photo, and receives the edited one.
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
.chips{display:flex;gap:4px}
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
 <div class="pane" id="fx"><div class="grid"></div></div>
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
const FX=[['sort','PIXEL SORT'],['chroma','CHROMA'],['eight','8-BIT'],['noir','NOIR'],['invert','INVERT']];
const RATIOS=[['ORIG',0],['1:1',1],['4:5',.8],['16:9',16/9]];
let S, tab='adj', frac=[1,1], pending=false, busy=false, preview=null;
const img=new Image();

function fresh(){S={exp:0,con:0,sat:0,warm:0,ratio:0,zoom:1,cx:.5,cy:.5,rot:0,flip:false,fx:{}};}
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

// Per-pixel color. Adjustments go from -5 to 5; the FX are the same as the camera's.
function tone(c,g){
  const W=c.width,H=c.height,f=S.fx;
  if(f.eight){
    const b=Math.max(2,Math.round(Math.max(W,H)/160)), t=mk(Math.ceil(W/b),Math.ceil(H/b));
    t.getContext('2d').drawImage(c,0,0,t.width,t.height);
    g.imageSmoothingEnabled=false; g.drawImage(t,0,0,W,H); g.imageSmoothingEnabled=true;
  }
  const id=g.getImageData(0,0,W,H), d=id.data;
  const gain=Math.pow(2,S.exp*.25), k=1+S.con*.12, sat=f.noir?0:1+S.sat*.2, wm=S.warm*5;
  const curve=new Uint8ClampedArray(256);
  for(let v=0;v<256;v++) curve[v]=(v*gain-128)*k+128;
  for(let i=0;i<d.length;i+=4){
    let r=curve[d[i]]+wm, gr=curve[d[i+1]], b=curve[d[i+2]]-wm;
    const l=.299*r+.587*gr+.114*b;
    r=l+(r-l)*sat; gr=l+(gr-l)*sat; b=l+(b-l)*sat;
    if(f.noir) r=gr=b=(l-128)*1.35+128;
    if(f.eight){r=Math.round(r/85)*85; gr=Math.round(gr/85)*85; b=Math.round(b/85)*85;}
    if(f.invert){r=255-r; gr=255-gr; b=255-b;}
    d[i]=r; d[i+1]=gr; d[i+2]=b;
  }
  if(f.chroma) split(d,W,H,Math.max(2,Math.round(W/150)));
  if(f.sort) sortRows(d,W,H);
  g.putImageData(id,0,0);
}
// Red towards one side and blue towards the other.
function split(d,W,H,n){
  const s=d.slice();
  for(let y=0;y<H;y++){
    const row=y*W*4;
    for(let x=0;x<W;x++){
      const i=row+x*4;
      d[i]=s[row+Math.min(W-1,x+n)*4];
      d[i+2]=s[row+Math.max(0,x-n)*4+2];
    }
  }
}
// In each row, runs of midtones are sorted by luminance.
function sortRows(d,W,H){
  const px=new Uint32Array(d.buffer), lum=v=>(v&255)*.3+(v>>8&255)*.59+(v>>16&255)*.11;
  const mid=v=>{const l=lum(v);return l>60&&l<200;};
  for(let y=0;y<H;y++){
    const row=y*W;
    for(let x=0;x<W;){
      while(x<W&&!mid(px[row+x])) x++;
      let e=x; while(e<W&&mid(px[row+e])) e++;
      if(e-x>1) px.set(Array.from(px.subarray(row+x,row+e)).sort((a,b)=>lum(a)-lum(b)),row+x);
      x=e;
    }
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
  $('#fx .grid').innerHTML=FX.map(([k,n])=>`<b class="cell${S.fx[k]?' on':''}" data-f="${k}">${n}</b>`).join('');
}
$('#adj').addEventListener('input',e=>{const k=e.target.dataset.k;S[k]=+e.target.value;$('#v_'+k).textContent=S[k];draw();});
$('#adj').addEventListener('dblclick',e=>{const k=e.target.dataset.k;if(k&&e.target.tagName==='SPAN'){S[k]=0;build();draw();}});
$('#crop').addEventListener('click',e=>{const i=e.target.dataset.r;if(i==null)return;S.ratio=RATIOS[i][1];S.zoom=1;build();draw();});
$('#fx').addEventListener('click',e=>{const k=e.target.dataset.f;if(!k)return;S.fx[k]=!S.fx[k];build();draw();});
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
