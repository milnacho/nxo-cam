// nxo_gallery_page.h — web gallery. The page is static and requests the list from /api/photos
// (JSON); the camera doesn't build HTML per photo. Full-screen viewer with swipe.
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
#grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.card{background:#111;border:1px solid var(--d);border-radius:4px;overflow:hidden}
.card.ram{grid-column:1/-1}
.card img{display:block;width:100%;height:110px;object-fit:cover;cursor:pointer}
.card.ram img{height:160px}
.bar{display:flex;border-top:1px solid var(--d)}
.bar a{width:36px;padding:6px 0;text-align:center;font-size:15px;line-height:1;color:var(--m);text-decoration:none;cursor:pointer}
.bar a:active{background:var(--d)}
.bar .del{margin-left:auto;color:var(--y)}
.empty{grid-column:1/-1;text-align:center;color:var(--t);padding:30px 0}
#view{display:none;position:fixed;inset:0;background:#000;z-index:9;align-items:center;justify-content:center}
#view.on{display:flex}
#view img{max-width:100%;max-height:100%;object-fit:contain;-webkit-touch-callout:default}
#pos{position:fixed;top:16px;left:12px;color:var(--m);font-size:11px}
#close{position:fixed;top:6px;right:8px;color:var(--m);font-size:22px;padding:8px;cursor:pointer}
#hold{position:fixed;bottom:14px;left:0;right:0;text-align:center;color:var(--t);font-size:11px}
</style></head><body>
<header><h1>GALLERY</h1><div id="count"></div></header>
<div class="note" id="portal" hidden>To save photos, close this window and open <b>192.168.4.1/gallery</b> in your browser</div>
<div id="grid"></div>
<div id="view"><span id="pos"></span><span id="close">&#10005;</span><img id="big" alt=""><span id="hold">HOLD THE PHOTO TO SAVE OR SHARE</span></div>
<script>
const $=s=>document.querySelector(s);
if(new URLSearchParams(location.search).has('portal')) $('#portal').hidden=false;

let shots=[], at=0, x0=null;

function card(src,label,edit,removable){
  return `<div class="card${removable?'':' ram'}" data-src="${src}">`+
    `<img src="${src}" loading="lazy" alt="${label}">`+
    `<div class="bar"><a href="${edit}" aria-label="edit">&#9998;</a>`+
    `<a data-act="save" aria-label="save">&#8595;</a>`+
    (removable?`<a class="del" data-act="del" aria-label="delete">&#10005;</a>`:'')+
    `</div></div>`;
}

async function load(){
  let list;
  try{ list=await (await fetch('/api/photos')).json(); }
  catch(_){ $('#grid').innerHTML='<div class="empty">CAMERA NOT RESPONDING</div>'; return; }
  $('#count').textContent=list.sd?list.photos.length+' photos on SD':'no SD card';
  let html=list.ram?card('/photo','last photo','/editor?ram=1',false):'';
  html+=list.photos.map(n=>card('/sd/'+n,n,'/editor?file='+encodeURIComponent(n),true)).join('');
  $('#grid').innerHTML=html||'<div class="empty">NO PHOTOS YET</div>';
}

// Viewer: swipe or arrows to move, phone back button or the X to close
function show(){
  $('#big').src=shots[at];
  $('#pos').textContent=(at+1)+'/'+shots.length;
  if(shots[at+1]) new Image().src=shots[at+1];
}
function openView(src){
  shots=[...document.querySelectorAll('.card')].map(c=>c.dataset.src);
  at=Math.max(0,shots.indexOf(src));
  $('#view').classList.add('on'); document.body.style.overflow='hidden';
  history.pushState({view:1},''); show();
}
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
  if(!$('#view').classList.contains('on')) return;
  if(e.key==='ArrowRight') step(1); else if(e.key==='ArrowLeft') step(-1); else if(e.key==='Escape') history.back();
});

$('#grid').addEventListener('click',async e=>{
  const c=e.target.closest('.card'); if(!c) return;
  const act=e.target.dataset.act;
  if(e.target.tagName==='IMG'||act==='save'){ openView(c.dataset.src); return; }
  if(act==='del'){
    const name=c.dataset.src.slice(4);
    if(!confirm('Delete '+name+'?')) return;
    const r=await fetch('/api/delete?name='+encodeURIComponent(name),{method:'POST'});
    if(r.ok){ c.remove(); load(); } else alert('delete error');
  }
});

load();
</script></body></html>)NXO";
