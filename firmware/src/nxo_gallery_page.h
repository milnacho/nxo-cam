// nxo_gallery_page.h — web gallery. The page is static and requests the list from /api/photos
// (JSON); the camera doesn't build HTML per photo. Full-screen viewer with swipe or arrows,
// with edit, rotate (POST /api/rotate) and delete (POST /api/delete) with undo.
// An HD photo with effects has its 5 MP original beside it (PHOTO_NNNN_O.JPG): it doesn't get
// its own card; it's downloaded with ORIGINAL from the viewer and deleted and rotated with the photo.
#pragma once
#include <pgmspace.h>

static const char GALLERY_HTML[] PROGMEM = R"NXO(<!DOCTYPE html><html><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1">
<title>gallery</title>
<style>
:root{--m:#f28c28;--d:#401e08;--t:#8a5a2a;--y:#f2de36}
*{box-sizing:border-box;margin:0;padding:0;-webkit-tap-highlight-color:transparent}
body{background:#0a0a0a;color:#c9a27a;font:12px monospace;padding:12px}
header{text-align:center;border-bottom:1px solid var(--d);padding-bottom:8px;margin-bottom:10px}
h1{color:var(--m);font-size:15px;letter-spacing:3px;font-weight:normal}
#count{color:var(--t);font-size:10px;margin-top:3px}
.note{color:var(--m);border:1px solid var(--d);background:#1a0c03;padding:8px;margin-bottom:10px;text-align:center;font-size:11px}
#grid{display:grid;grid-template-columns:repeat(auto-fill,minmax(150px,1fr));gap:8px}
.card{background:#111;border:1px solid var(--d);border-radius:4px;overflow:hidden}
.card.ram{grid-column:1/-1}
.card img{display:block;width:100%;aspect-ratio:4/3;object-fit:contain;background:#000;cursor:pointer}
.card.ram img{max-height:50vh}
.bar{display:flex;border-top:1px solid var(--d)}
.bar a{width:36px;padding:6px 0;text-align:center;font-size:15px;line-height:1;color:var(--m);text-decoration:none;cursor:pointer}
.bar a:active{background:var(--d)}
.bar .del{margin-left:auto;color:var(--y)}
.empty{grid-column:1/-1;text-align:center;color:var(--t);padding:30px 0}
#view{display:none;position:fixed;inset:0;background:#000;z-index:9;flex-direction:column}
#view.on{display:flex}
#stage{flex:1;min-height:0;display:flex;align-items:center;justify-content:center}
#view img{max-width:100%;max-height:100%;object-fit:contain;-webkit-touch-callout:default}
#pos{position:fixed;top:16px;left:12px;color:var(--m);font-size:11px}
#close{position:fixed;top:6px;right:8px;color:var(--m);font-size:22px;padding:8px;cursor:pointer}
#tools{display:flex;justify-content:center;gap:6px;padding:8px 10px 12px;border-top:1px solid var(--d)}
#tools b,#tools a{border:1px solid var(--d);color:var(--m);padding:7px 14px;font-weight:normal;cursor:pointer;user-select:none;text-decoration:none;white-space:nowrap}
@media (max-width:420px){#tools{gap:4px}#tools b,#tools a{padding:7px 6px}}
#tools b:active,#tools a:active{background:var(--d)}
.note a{color:var(--y)}
#tools .del{color:var(--y)}
#hold{color:var(--t);font-size:11px;text-align:center;padding-top:8px}
@media (hover:hover){#hold{display:none}}
#toast{position:fixed;left:50%;bottom:70px;transform:translateX(-50%);background:#1a0c03;border:1px solid var(--m);color:var(--m);padding:8px 12px;z-index:10;display:none;gap:14px;align-items:center}
#toast.on{display:flex}
#toast b{color:var(--y);font-weight:normal;cursor:pointer}
</style></head><body>
<header><h1>GALLERY</h1><div id="count"></div></header>
<div class="note" id="portal" hidden>If SAVE does nothing here, open <b>192.168.4.1/gallery</b> in your browser<span id="chrome"> &mdash; <a href="intent://192.168.4.1/gallery#Intent;scheme=http;end">OPEN IN BROWSER</a></span></div>
<div id="grid"></div>
<div id="view"><span id="pos"></span><span id="close">&#10005;</span>
 <div id="hold">HOLD THE PHOTO OR TAP SAVE</div>
 <div id="stage"><img id="big" alt=""></div>
 <div id="tools"><a id="tSave" class="save">&#8595; SAVE</a><a id="tOrig" class="save">&#8595; ORIGINAL</a><b id="tEdit">&#9998; EDIT</b><b id="tRot">&#8635; ROTATE</b><b id="tDel" class="del">&#10005; DELETE</b></div>
</div>
<div id="toast"><span id="toastMsg"></span><b id="undo">UNDO</b></div>
<script>
const $=s=>document.querySelector(s);
// The system "sign-in" window (captive portal) may not be able to save photos:
// there, offer to open the gallery in the browser (on Android, with one tap).
const ua=navigator.userAgent;
const portal=new URLSearchParams(location.search).has('portal')||(/iPhone|iPad/.test(ua)&&!/Safari/.test(ua));
if(portal){ $('#portal').hidden=false; $('#chrome').hidden=!/Android/.test(ua); }

let shots=[], at=0, x0=null, total=0;
const ver={};                                   // name -> version, to bypass the cache after rotating
const UNDO_MS=4000;
const isSd=src=>src.startsWith('/sd/'), nameOf=src=>src.slice(4);
const url=src=>ver[src]?src+'?v='+ver[src]:src;
const ORIG=/_O\.JPG$/i, origs=new Set();      // names of the originals present on the SD
const origName=name=>name.replace(/\.JPG$/i,'_O.JPG');
const origOf=src=>isSd(src)&&origs.has(origName(nameOf(src)))?'/sd/'+origName(nameOf(src)):null;
const dlUrl=src=>url(src)+(ver[src]?'&':'?')+'dl=1';

function card(src,label,edit,removable){
  return `<div class="card${removable?'':' ram'}" data-src="${src}">`+
    `<img src="${src}" loading="lazy" alt="${label}">`+
    `<div class="bar"><a href="${edit}" aria-label="edit">&#9998;</a>`+
    `<a class="save" href="${dlUrl(src)}" download="${dlName(src)}" aria-label="save">&#8595;</a>`+
    (removable?`<a class="del" data-act="del" aria-label="delete">&#10005;</a>`:'')+
    `</div></div>`;
}
const dlName=src=>isSd(src)?nameOf(src):'LAST.JPG';
const editUrl=src=>isSd(src)?'/editor?file='+encodeURIComponent(nameOf(src)):'/editor?ram=1';
function setCount(){ $('#count').textContent=total+' photos on SD'; }

async function load(){
  let list;
  try{ list=await (await fetch('/api/photos')).json(); }
  catch(_){ $('#grid').innerHTML='<div class="empty">CAMERA NOT RESPONDING</div>'; return; }
  origs.clear(); list.photos.filter(n=>ORIG.test(n)).forEach(n=>origs.add(n));
  const photos=list.photos.filter(n=>!ORIG.test(n));
  total=photos.length;
  if(list.sd) setCount(); else $('#count').textContent='no SD card';
  let html=list.ram?card('/photo','last photo','/editor?ram=1',false):'';
  html+=photos.map(n=>card('/sd/'+n,n,editUrl('/sd/'+n),true)).join('');
  $('#grid').innerHTML=html||'<div class="empty">NO PHOTOS YET</div>';
}
const cardOf=src=>[...document.querySelectorAll('.card')].find(c=>c.dataset.src===src);

// Viewer: swipe or arrows to move, phone back button or the X to close
function show(){
  const src=shots[at];
  $('#big').src=url(src);
  $('#pos').textContent=(at+1)+'/'+shots.length;
  $('#tRot').hidden=$('#tDel').hidden=!isSd(src);
  $('#tSave').href=dlUrl(src); $('#tSave').download=dlName(src);
  const o=origOf(src); $('#tOrig').hidden=!o;
  if(o){ $('#tOrig').href=dlUrl(o); $('#tOrig').download=dlName(o); }
  if(shots[at+1]) new Image().src=url(shots[at+1]);
}
function openView(src){
  shots=[...document.querySelectorAll('.card')].map(c=>c.dataset.src);
  at=Math.max(0,shots.indexOf(src));
  $('#view').classList.add('on'); document.body.style.overflow='hidden';
  history.pushState({view:1},''); show();
}
const viewing=()=>$('#view').classList.contains('on');
function step(d){ const n=at+d; if(n>=0&&n<shots.length){ at=n; show(); } }
function closeView(){ $('#view').classList.remove('on'); document.body.style.overflow=''; $('#big').removeAttribute('src'); }
window.addEventListener("popstate",closeView);
$('#close').onclick=()=>history.back();
$('#view').addEventListener('touchstart',e=>{x0=e.touches[0].clientX;},{passive:true});
$('#view').addEventListener('touchend',e=>{
  if(x0===null) return;
  const dx=e.changedTouches[0].clientX-x0; x0=null;
  if(Math.abs(dx)>40) step(dx<0?1:-1);
});
document.addEventListener('keydown',e=>{
  if(!viewing()) return;
  if(e.key==='ArrowRight') step(1); else if(e.key==='ArrowLeft') step(-1);
  else if(e.key==='Escape') history.back();
  else if(e.key==='Delete'||e.key==='Backspace'){ e.preventDefault(); delCurrent(); }
  else if(e.key==='r'||e.key==='R') rotCurrent();
});
$('#tEdit').onclick=()=>{ location.href=editUrl(shots[at]); };
$('#tRot').onclick=()=>rotCurrent();
$('#tDel').onclick=()=>delCurrent();

// Delete: the photo disappears instantly and is deleted from the SD after UNDO_MS, one at a time
// (the camera serves one request at a time). UNDO puts it back in place.
let queue=Promise.resolve(), last=null, toastTimer=0;
const pending=new Map();                        // name -> timer
function send(name){ queue=queue.then(()=>fetch('/api/delete?name='+encodeURIComponent(name),{method:'POST'})).then(r=>{ if(!r.ok) throw 0; }).catch(()=>{ toast('DELETE FAILED: '+name,false); }); }
const withOrig=name=>origs.has(origName(name))?[name,origName(name)]:[name];
function remove(src){
  const c=cardOf(src); if(!c) return;
  const name=nameOf(src);
  last={src,card:c,next:c.nextSibling};
  c.remove(); total--; setCount();
  pending.set(name,setTimeout(()=>{ pending.delete(name); withOrig(name).forEach(send); },UNDO_MS));
  toast('DELETED '+name,true);
}
function undo(){
  if(!last) return;
  const name=nameOf(last.src);
  clearTimeout(pending.get(name)); pending.delete(name);
  $('#grid').insertBefore(last.card,last.next&&last.next.parentNode?last.next:null);
  total++; setCount();
  if(viewing()){ shots=[...document.querySelectorAll('.card')].map(c=>c.dataset.src); at=Math.max(0,shots.indexOf(last.src)); show(); }
  last=null; $('#toast').classList.remove('on');
}
function toast(t,canUndo){
  $('#toastMsg').textContent=t; $('#undo').hidden=!canUndo;
  $('#toast').classList.add('on');
  clearTimeout(toastTimer); toastTimer=setTimeout(()=>{ $('#toast').classList.remove('on'); },UNDO_MS);
}
$('#undo').onclick=undo;
function delCurrent(){
  const src=shots[at]; if(!isSd(src)) return;
  remove(src);
  shots.splice(at,1);
  if(!shots.length){ history.back(); return; }
  if(at>=shots.length) at=shots.length-1;
  show();
}
// If the page is closed early, pending deletions still go through.
window.addEventListener('pagehide',()=>{ for(const [name,t] of pending){ clearTimeout(t); withOrig(name).forEach(n=>navigator.sendBeacon('/api/delete?name='+encodeURIComponent(n))); } pending.clear(); });

// Rotate: the camera marks the orientation in the JPEG (no recompression); here we just reload.
let rotating=false;
async function rotCurrent(){
  const src=shots[at]; if(!isSd(src)||rotating) return;
  rotating=true; $('#tRot').textContent='...';
  try{
    const r=await fetch('/api/rotate?name='+encodeURIComponent(nameOf(src)),{method:'POST'});
    if(!r.ok) throw 0;
    ver[src]=Date.now();
    const c=cardOf(src); if(c) c.querySelector('img').src=url(src);
    if(shots[at]===src) $('#big').src=url(src);
    const o=origOf(src);
    if(o){
      const ro=await fetch('/api/rotate?name='+encodeURIComponent(nameOf(o)),{method:'POST'});
      if(!ro.ok) throw 0;
      ver[o]=ver[src];
      if(shots[at]===src) $('#tOrig').href=url(o);
    }
  }catch(_){ toast('ROTATE FAILED',false); }
  rotating=false; $('#tRot').innerHTML='&#8635; ROTATE';
}

$('#grid').addEventListener('click',e=>{
  const c=e.target.closest('.card'); if(!c) return;
  const act=e.target.dataset.act;
  if(e.target.tagName==='IMG'){ openView(c.dataset.src); return; }
  if(act==='del') remove(c.dataset.src);
});

load();
</script></body></html>)NXO";
