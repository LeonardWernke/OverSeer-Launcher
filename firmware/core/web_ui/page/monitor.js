/* ---- screen of a finished app over USB. Built into index.html and app_screen.html by scripts/build_web_page.py,
   tested by tests/test_page_monitor.js. The other side is monitor/monitor.c. ---- */
const MON_BAUD=921600;
/* Finds the packets in the stream. Whatever else the app prints is skipped. */
class MonReader{constructor(row,state){this.b=new Uint8Array(0);this.row=row;this.state=state;this.good=0}
push(d){const b=new Uint8Array(this.b.length+d.length);b.set(this.b);b.set(d,this.b.length);let i=0;for(;;){while(i<b.length&&!(b[i]==0xA5&&(i+1==b.length||b[i+1]==0x5A)))i++;if(b.length-i<8)break;const t=b[i+2],n=b[i+4]|b[i+5]<<8;if((t!=82&&t!=83)||n>1000||!n){i++;continue}if(b.length-i<n+8)break;
let x=0,y=0;for(let k=i+2;k<i+6+n;k++){x=(x+b[k])%255;y=(y+x)%255}if(x!=b[i+6+n]||y!=b[i+7+n]){i++;continue}
const p=b.subarray(i+6,i+6+n);this.good++;if(t==83){if(n>=4)this.state({version:p[0],wide:!!p[2],busy:!!p[3]})}else{const r=monRow(b[i+3],p);if(r)this.row(r)}i+=n+8}this.b=b.slice(i)}}
/* One row as RGBA, or null. The colours are packed in runs, as in live_logic.c. */
function monRow(y,p){const wide=!!(p[0]&1),w=wide?320:240,h=wide?240:320,px=new Uint8ClampedArray(w*4);y|=(p[0]&2)<<7;let i=1,o=0;if(y>=h)return null;while(i<p.length){const k=p[i++],same=k<128,n=same?k+1:k-127;if(o+n*4>px.length||i+(same?2:n*2)>p.length)return null;for(let j=0;j<n;j++){const a=same?i:i+j*2,c=p[a]<<8|p[a+1];px[o++]=(c>>11)*255/31;px[o++]=(c>>5&63)*255/63;px[o++]=(c&31)*255/31;px[o++]=255}i+=same?2:n*2}return o==px.length?{y,w,h,px}:null}
/* Draws on a canvas. say(text) tells how it goes. */
function monView(cv,say){const g=cv.getContext("2d");let w=0;return new MonReader(r=>{if(r.w!=w){w=cv.width=r.w;cv.height=r.h;cv.classList.toggle("up",r.h>r.w)}g.putImageData(new ImageData(r.px,r.w,1),0,r.y)},s=>say(s.busy?"The app keeps the display busy: the picture comes slowly.":"Live."))}
const monWait=ms=>new Promise(r=>setTimeout(r,ms));
/* The port of the board, straight in the browser (Web Serial). Returns {send,close,quiet}, throws if it does not open.
   A silent app is called again and again: it may just start, or start anew. say(text) tells when that lasts long. */
async function monOpen(port,view,ended,say=()=>{}){await port.open({baudRate:MON_BAUD,bufferSize:65536});let on=true,wr,rd,timer,seen=view.good,heard=0,called=performance.now(),tries=0;
const send=c=>wr.write(new TextEncoder().encode(c)).catch(()=>{}),call=async()=>{called=performance.now();await port.setSignals({break:true});await monWait(200);await port.setSignals({break:false});await monWait(20);await send("kf")};
const quiet=()=>view.good==seen&&performance.now()-heard>2500;
const close=async()=>{if(!on)return;on=false;clearInterval(timer);try{await rd.cancel()}catch(e){}};
try{wr=port.writable.getWriter();await call()}catch(e){try{wr&&wr.releaseLock();await port.close()}catch(x){}throw e}
timer=setInterval(()=>{const now=performance.now();if(view.good!=seen){seen=view.good;heard=now;tries=0}if(now-Math.max(heard,called)>2500){if(++tries==5)say("No answer. Is the app running? It answers only if it was installed with the monitor on. Still trying...");else if(tries==1)say("Waiting for the app...");call().catch(()=>{})}else send("k")},1000);
/* Noise on the line ends a stream, but not the port: it has a new one then. A lost port has none. */
(async()=>{let why="";while(on){if(!port.readable){why="The cable was unplugged, or the port failed.";break}rd=port.readable.getReader();try{while(on){const{value,done}=await rd.read();if(done)break;view.push(value)}}catch(e){await monWait(20)}try{rd.releaseLock()}catch(e){}}
on=false;clearInterval(timer);try{wr.releaseLock();await port.close()}catch(e){}ended(why)})();
return{send,close,quiet}}
