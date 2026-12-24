#pragma once
/* The whole page. Same picture format as the Screen tab of OverSeer (live_view.h). */
static const char LINK_PAGE[] = R"LINK(<!doctype html><html lang="en"><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>App on the board</title>
<style>body{margin:0;padding:16px;background:#0b0f14;color:#f1f5f9;font:16px/1.5 system-ui,sans-serif}main{max-width:660px;margin:auto}h1{font-size:18px;margin:0 0 10px}h1:before{content:"// ";font-family:monospace;color:#22d3ee}
input,button{font:inherit;min-height:44px;padding:6px 14px;background:#151c26;color:inherit;border:1px solid #2b3748}button{cursor:pointer;font-weight:600}button.a{background:#22d3ee;border-color:#22d3ee;color:#0b0f14}
canvas{display:block;width:100%;height:auto;margin:0 0 12px;background:#000;border:1px solid #2b3748;image-rendering:pixelated;touch-action:none;cursor:pointer}canvas.up{max-width:360px}p{color:#94a3b8;margin:0 0 12px}[hidden]{display:none!important}</style>
<main><h1>App on the board</h1><p id="m" role="status"></p>
<form id="f" hidden><label>PIN <input id="p" inputmode="numeric" maxlength="12" autocomplete="off" required></label> <button class="a">Open</button> <button type="button" id="w">Show the PIN on the screen</button></form>
<div id="v" hidden><canvas id="c" width="320" height="240" tabindex="0" role="img" aria-label="Live screen of the app"></canvas><button id="h">Back to OverSeer</button></div></main>
<script>"use strict";
const $=i=>document.getElementById(i),c=$("c"),g=c.getContext("2d");let tok=sessionStorage.getItem("t")||"",all=1,q=[],down=null,wake=()=>{};
const say=x=>{if($("m").textContent!=x)$("m").textContent=x},view=()=>{$("f").hidden=!!tok;$("v").hidden=!tok;say(tok?"Connecting...":"Enter the PIN of the app. It is not the PIN of OverSeer.")};
async function rq(u,b){const r=await fetch(u,{method:b==null?"GET":"POST",body:b,headers:{"X-Link":tok},signal:AbortSignal.timeout(15000)});if(r.status==401&&tok){tok="";sessionStorage.removeItem("t");all=1;q=[];down=null;view()}return r}
$("w").onclick=()=>rq("/pin","").then(()=>say("Look at the board: the PIN is in the top left corner for 10 seconds."),()=>say("No answer."));
$("f").onsubmit=async e=>{e.preventDefault();try{const r=await rq("/login",$("p").value.trim()),t=await r.text();if(r.ok){tok=t;sessionStorage.setItem("t",t);$("p").value="";all=1;view();wake();ask()}else say(t)}catch(x){say("No answer.")}};
const home=async()=>{if(!confirm("Stop the app and go back to OverSeer?"))return;try{const r=await rq("/home","");say(r.ok?"OverSeer starts. Its page is back in about 10 seconds.":await r.text())}catch(x){}};$("h").onclick=home;
let back=location.hash=="#home";const ask=()=>{if(back&&tok){back=false;home()}}; /* From the button on OverSeer's page */
function put(...v){const n=q.length;if(v[0]==1&&n>1&&q[n-1][0]==1&&q[n-2][0]==1)q[n-1]=v;else if(n<200||!v[0])q.push(v);wake()}
function at(e){const r=c.getBoundingClientRect(),l=(v,m)=>Math.max(0,Math.min(m-1,Math.floor(v)));return[l((e.clientX-r.left-1)*c.width/(r.width-2),c.width),l((e.clientY-r.top-1)*c.height/(r.height-2),c.height)]}
c.onpointerdown=e=>{if(e.button)return;c.setPointerCapture(e.pointerId);down=at(e);put(1,...down)};c.onpointermove=e=>{if(!down)return;const p=at(e);if(p+""!=down+""){down=p;put(1,...p)}};
c.onpointerup=c.onpointercancel=()=>{if(down){put(0,...down);down=null}};setInterval(()=>{if(down)put(1,...down)},1000);
c.onkeydown=e=>{if(e.ctrlKey||e.metaKey||e.altKey)return;const k={Enter:13,Backspace:8,Escape:27}[e.key]||(e.key.length==1?e.key.charCodeAt(0):0);if(k>126||k<32&&k!=8&&k!=13&&k!=27)return;e.preventDefault();put(2,k)};
function draw(b){const v=new DataView(b),w=v.getUint16(2,true),h=v.getUint16(4,true);if(!w||!h||w>1024||h>1024)throw 0;if(c.width!=w||c.height!=h){c.width=w;c.height=h;c.classList.toggle("up",h>w);if(!all){all=1;return 1}}
let i=8,n=0;while(i<b.byteLength){const y=v.getUint8(i)*8,l=v.getUint8(i+1),z=i+4+v.getUint16(i+2,true);if(z>b.byteLength||!l||l>8)throw 0;i+=4;const m=g.createImageData(w,l),d=m.data;let o=0;
while(i<z){const k=v.getUint8(i++),s=k<128,t=s?k+1:k-127;for(let j=0;j<t;j++){const p=v.getUint16(s?i:i+j*2);d[o++]=(p>>11)*255/31;d[o++]=(p>>5&63)*255/63;d[o++]=(p&31)*255/31;d[o++]=255}i+=s?2:t*2}
if(i!=z||o!=d.length)throw 0;g.putImageData(m,0,y);n++}all=0;return n}
async function live(){if(!tok||document.hidden)return 500;try{if(q.length){await rq("/input",q.splice(0,24).map(e=>e.join(" ")).join(";"));if(q.length)return 0}
const r=await rq("/screen"+(all?"?all=1":""));if(!r.ok)return 500;const n=draw(await r.arrayBuffer());say("Click or drag on the picture to touch the app.");return n?20:150}catch(e){all=1;q=[];if(tok)say("No answer. If OverSeer runs again, use its own page.");return 1500}}
view();ask();(async function run(){const t=await live();if(t&&!q.length)await new Promise(r=>{wake=r;setTimeout(r,t)});wake=()=>{};setTimeout(run,0)})();
</script></html>)LINK";
