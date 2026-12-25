/* ---- screen of a finished app over USB. Built into index.html and app_screen.html by scripts/build_web_page.py,
   tested by tests/test_page_monitor.js. The other side is monitor/monitor.c. ---- */
const MON_BAUD=921600;
/* Finds the packets in the stream. Whatever else the app prints is skipped. */
class MonReader{constructor(row,state){this.touch=false;this.b=new Uint8Array(0);this.row=row;this.state=state;this.good=0}
push(d){const b=new Uint8Array(this.b.length+d.length);b.set(this.b);b.set(d,this.b.length);let i=0;for(;;){while(i<b.length&&!(b[i]==0xA5&&(i+1==b.length||b[i+1]==0x5A)))i++;if(b.length-i<8)break;const t=b[i+2],n=b[i+4]|b[i+5]<<8;if((t!=82&&t!=83)||n>1000||!n){i++;continue}if(b.length-i<n+8)break;
let x=0,y=0;for(let k=i+2;k<i+6+n;k++){x=(x+b[k])%255;y=(y+x)%255}if(x!=b[i+6+n]||y!=b[i+7+n]){i++;continue}
const p=b.subarray(i+6,i+6+n);this.good++;if(t==83){if(n>=4){this.touch=!!p[4];this.state({version:p[0],wide:!!p[2],busy:!!p[3],touch:this.touch})}}else{const r=monRow(b[i+3],p);if(r)this.row(r)}i+=n+8}this.b=b.slice(i)}}
/* One row as RGBA, or null. The colours are packed in runs, as in live_logic.c. */
function monRow(y,p){const wide=!!(p[0]&1),w=wide?320:240,h=wide?240:320,px=new Uint8ClampedArray(w*4);y|=(p[0]&2)<<7;let i=1,o=0;if(y>=h)return null;while(i<p.length){const k=p[i++],same=k<128,n=same?k+1:k-127;if(o+n*4>px.length||i+(same?2:n*2)>p.length)return null;for(let j=0;j<n;j++){const a=same?i:i+j*2,c=p[a]<<8|p[a+1];px[o++]=(c>>11)*255/31;px[o++]=(c>>5&63)*255/63;px[o++]=(c&31)*255/31;px[o++]=255}i+=same?2:n*2}return o==px.length?{y,w,h,px}:null}
/* Draws on a canvas. say(text) tells how it goes. */
function monView(cv,say){const g=cv.getContext("2d");let w=0;return new MonReader(r=>{if(r.w!=w){w=cv.width=r.w;cv.height=r.h;cv.classList.toggle("up",r.h>r.w)}g.putImageData(new ImageData(r.px,r.w,1),0,r.y)},s=>{cv.classList.toggle("on",s.touch);say(s.busy?"The app keeps the display busy: the picture comes slowly.":s.touch?"Live. Tap the picture to use the app.":"Live.")})}
/* A finger or the mouse on the picture. link() gives {send,view} or null. send() may take a while: only the newest
   position waits meanwhile, but no tap gets lost. The app looks from time to time, so a tap lasts 100 ms at least.
   While the finger rests, the position goes out again and again: without that the monitor lifts it. */
const monFinger=(x,y,down)=>{const v=x|y<<9|down<<18;return[116,128|v&127,128|v>>7&127,128|v>>14]};
/* Where on the picture? In full screen it is in the middle, with black beside it. */
function monAt(cv,e){const r=cv.getBoundingClientRect(),W=cv.clientWidth,H=cv.clientHeight,s=Math.min(W/cv.width,H/cv.height),f=(v,o,len,m)=>Math.max(0,Math.min(m-1,Math.floor((v-o-(len-m*s)/2)/s)));return[f(e.clientX,r.left+cv.clientLeft,W,cv.width),f(e.clientY,r.top+cv.clientTop,H,cv.height)]}
/* One finger or the mouse on a picture: down(pos) says whether it wants the touch, then move(pos) and up().
   Fingers come as touch events: Safari on the iPhone takes a pointer away for its zoom, magnifier and text selection,
   unless the touch itself is stopped. */
function monPress(cv,down,move,up){let id=null,touch=false;const at=e=>monAt(cv,e),mine=e=>[...e.changedTouches].find(t=>t.identifier===id),end=()=>{if(id===null)return;id=null;up()};
cv.addEventListener("touchstart",e=>{if(id!==null){if(e.cancelable)e.preventDefault();return}const t=e.changedTouches[0];if(!down(at(t)))return;if(e.cancelable)e.preventDefault();touch=true;id=t.identifier},{passive:false});
cv.addEventListener("touchmove",e=>{if(id===null||!touch)return;if(e.cancelable)e.preventDefault();const t=mine(e);if(t)move(at(t))},{passive:false});
for(const n of["touchend","touchcancel"])cv.addEventListener(n,e=>{if(!touch||!mine(e))return;if(e.cancelable)e.preventDefault();end()},{passive:false});
cv.addEventListener("pointerdown",e=>{if(e.pointerType=="touch"||e.button||id!==null||!down(at(e)))return;touch=false;id=e.pointerId;try{cv.setPointerCapture(id)}catch(x){}});
cv.addEventListener("pointermove",e=>{if(!touch&&id!==null&&e.pointerId===id)move(at(e))});
for(const n of["pointerup","pointercancel"])cv.addEventListener(n,e=>{if(!touch&&e.pointerId===id)end()});
cv.addEventListener("contextmenu",e=>{if(id!==null)e.preventDefault()})}
function monTouch(cv,link){let at=null,timer,busy=false,q=[],free=0;
const run=async()=>{if(busy)return;busy=true;while(q.length){const n=q[0];if(n[0]!=1){const w=free-performance.now();if(w>0)await monWait(w)}q.shift();const l=link();if(!l){q=[];break}try{await l.send(monFinger(n[1],n[2],n[0]?1:0))}catch(e){}if(n[0]!=1)free=performance.now()+(n[0]?100:60)}busy=false};
/* 2: down, 1: still down, 0: up */
const push=k=>{const l=q[q.length-1];if(k==1&&l&&l[0]==1)q.pop();q.push([k,...at]);run()};
monPress(cv,p=>{const l=link();if(!l||!l.view.touch)return false;at=p;push(2);timer=setInterval(()=>push(1),400);return true},p=>{if(p[0]!=at[0]||p[1]!=at[1]){at=p;push(1)}},()=>{clearInterval(timer);push(0);at=null})}
const monWait=ms=>new Promise(r=>setTimeout(r,ms));
/* The port of the board, straight in the browser (Web Serial). Returns {send,close,quiet,view}, throws if it does not open.
   A silent app is called again and again: it may just start, or start anew. say(text) tells when that lasts long. */
async function monOpen(port,view,ended,say=()=>{}){await port.open({baudRate:MON_BAUD,bufferSize:65536});let on=true,wr,rd,timer,seen=view.good,heard=0,called=performance.now(),tries=0;
const send=c=>wr.write(typeof c=="string"?new TextEncoder().encode(c):Uint8Array.from(c)).catch(()=>{}),call=async()=>{called=performance.now();await port.setSignals({break:true});await monWait(200);await port.setSignals({break:false});await monWait(20);await send("kf")};
const quiet=()=>view.good==seen&&performance.now()-heard>2500;
const close=async()=>{if(!on)return;on=false;clearInterval(timer);try{await rd.cancel()}catch(e){}};
try{wr=port.writable.getWriter();await call()}catch(e){try{wr&&wr.releaseLock();await port.close()}catch(x){}throw e}
timer=setInterval(()=>{const now=performance.now();if(view.good!=seen){seen=view.good;heard=now;tries=0}if(now-Math.max(heard,called)>2500){if(++tries==5)say("No answer. Is the app running? It answers only if it was installed with the monitor on. Still trying...");else if(tries==1)say("Waiting for the app...");call().catch(()=>{})}else send("k")},1000);
/* Noise on the line ends a stream, but not the port: it has a new one then. A lost port has none. */
(async()=>{let why="";while(on){if(!port.readable){why="The cable was unplugged, or the port failed.";break}rd=port.readable.getReader();try{while(on){const{value,done}=await rd.read();if(done)break;view.push(value)}}catch(e){await monWait(20)}try{rd.releaseLock()}catch(e){}}
on=false;clearInterval(timer);try{wr.releaseLock();await port.close()}catch(e){}ended(why)})();
return{send,close,quiet,view}}
