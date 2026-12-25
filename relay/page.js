/* The other side of firmware/core/network_manager/relay.c: gives the page a fetch() that goes through the relay.
   scripts/build_web_page.py puts it before the script of the board's page and makes relay/page.html. */
"use strict";
const RELAY=(()=>{
const PART=4000,WINDOW=49152,CREDIT=8192,te=new TextEncoder(),td=new TextDecoder();
let ws=null,room="",at="",secret=null,tx=null,rx=null,txNo=0,rxNo=0,ours=null,chain=Promise.resolve(),job=null,id=0,ready=[],flying=0,room4=[],stopped=true,again=1,timer=0,say=()=>{};
const hex=b=>[...new Uint8Array(b)].map(x=>x.toString(16).padStart(2,"0")).join("");
async function mac(what,a,b){const m=new Uint8Array(40);m.set(te.encode(what));if(a)m.set(a,8);if(b)m.set(b,24);const k=await crypto.subtle.importKey("raw",secret,{name:"HMAC",hash:"SHA-256"},false,["sign"]);return new Uint8Array(await crypto.subtle.sign("HMAC",k,m))}
const aes=(k,use)=>crypto.subtle.importKey("raw",k,"AES-GCM",false,[use]);
const iv=n=>{const b=new Uint8Array(12);new DataView(b.buffer).setUint32(0,n,true);return b};
/* "https://relay.example.org/#k=..." or only the part after it, on a page of the relay itself */
function parse(link){link=String(link).trim();const m=/#?k=([\w-]{43})$/.exec(link);if(!m)return null;let base=link.slice(0,m.index);if(!base&&typeof location!="undefined"&&/^http/.test(location.protocol))base=location.origin;const h=/^(https?|wss?):\/\/([a-z0-9.-]+(?::\d+)?)\/?/i.exec(base)||(/^[a-z0-9.-]+(?::\d+)?\/?$/i.test(base)&&["","https",base.replace(/\/$/,"")]);if(!h)return null;
const raw=atob(m[1].replace(/-/g,"+").replace(/_/g,"/")+"=");return{at:(/^(http|ws)$/i.test(h[1])?"ws://":"wss://")+h[2],secret:Uint8Array.from(raw,c=>c.charCodeAt(0))}}
function broken(why){tx=rx=null;flying=0;const j=job;job=null;if(j)j.fail(Object.assign(Error(why),{again:true}));room4.splice(0).forEach(f=>f())}
function hello(){clearTimeout(timer);broken("New visit");ours=crypto.getRandomValues(new Uint8Array(16));const m=new Uint8Array(17);m[0]=72;m.set(ours,1);ws.send(m);timer=setTimeout(()=>{if(ws&&!tx)hello()},4000)}
function open(){if(stopped)return;clearTimeout(timer);say("Calling the relay...");const w=ws=new WebSocket(at+"/v1/page/"+room);w.binaryType="arraybuffer";
w.onmessage=e=>{chain=chain.then(()=>ws==w?take(e.data):0).catch(()=>{if(ws==w)hello()})};
w.onclose=e=>{if(ws!=w)return;ws=null;broken("The connection broke");if(e.code==4001){stopped=true;say("This board is open on another page. Connect again to use it here.",true);return}say("The relay does not answer. Trying again...");again=Math.min(again*2,30);timer=setTimeout(open,again*1000)}}
async function take(d){if(typeof d=="string"){if(d=="none"){broken("The board is offline");say("The board is not connected to the relay now. Waiting...")}else if(d=="board"){say("The board is there. Checking the key...");hello()}return}
const b=new Uint8Array(d);if(b.length==33&&b[0]==72){if(tx||!ours)return;const mine=ours,t=b.slice(1,17),proof=await mac("reply",mine,t);if(mine!=ours||b.slice(17).some((x,i)=>x!=proof[i]))return;const[p,q]=[await mac("page",ours,t),await mac("board",ours,t)];const a=await aes(p,"encrypt"),c=await aes(q,"decrypt");txNo=rxNo=0;tx=a;rx=c;again=1;clearTimeout(timer);say("");ready.splice(0).forEach(f=>f());return}
if(b.length==1){if(b[0]==88&&tx)hello();return}
if(!rx)return;const m=new Uint8Array(await crypto.subtle.decrypt({name:"AES-GCM",iv:iv(rxNo++)},rx,b));
if(m[0]==75){flying=Math.max(0,flying-CREDIT);room4.splice(0).forEach(f=>f());return}
if(!job||m[1]!=job.id)return;if(m[0]==68)job.got(m.subarray(2));else if(m[0]==69)job.end()}
let sending=Promise.resolve();
/* One after the other: the number of a message is part of its encryption */
function put(kind,n,bytes){const p=sending.then(async()=>{if(!tx||!ws)throw Error("Not connected");const m=new Uint8Array(2+bytes.length);m[0]=kind.charCodeAt(0);m[1]=n;m.set(bytes,2);const k=tx,no=txNo++,c=await crypto.subtle.encrypt({name:"AES-GCM",iv:iv(no)},k,m);if(k!=tx||!ws)throw Error("The connection broke");ws.send(c);flying+=m.length});sending=p.catch(()=>{});return p}
/* Collects an HTTP answer. done(head,body) as soon as it is complete. */
function reader(done,fail){let buf=new Uint8Array(0),head=null,parts=[],have=0,need=-1,over=false;const finish=()=>{over=true;const o=new Uint8Array(have);let i=0;for(const p of parts){o.set(p,i);i+=p.length}done(head,o)};
const line=()=>{for(let i=0;i+1<buf.length;i++)if(buf[i]==13&&buf[i+1]==10){const s=td.decode(buf.subarray(0,i));buf=buf.slice(i+2);return s}return null};
const body=p=>{parts.push(p);have+=p.length};let chunk=-1;
return{add(d){if(over)return;const n=new Uint8Array(buf.length+d.length);n.set(buf);n.set(d,buf.length);buf=n;
while(!head||!head.end){const s=line();if(s==null)return;if(!head){const m=/^HTTP\/1\.\d (\d+)/.exec(s);if(!m){over=true;fail(Error("Bad answer"));return}head={status:+m[1],h:new Headers(),end:false}}else if(s=="")head.end=true;else{const i=s.indexOf(":");if(i>0)try{head.h.append(s.slice(0,i).trim(),s.slice(i+1).trim())}catch(e){}}}
if(/chunked/i.test(head.h.get("transfer-encoding")||"")){for(;;){if(chunk<0){const s=line();if(s==null)return;if(s=="")continue;chunk=parseInt(s,16);if(!(chunk>=0)){over=true;fail(Error("Bad answer"));return}if(!chunk)return finish()}
const t=Math.min(chunk,buf.length);if(t){body(buf.slice(0,t));buf=buf.slice(t);chunk-=t}if(chunk)return;chunk=-1}}
if(need<0)need=+(head.h.get("content-length")||0);if(buf.length){body(buf.slice(0,need-have));buf=new Uint8Array(0)}if(have>=need)finish()},
end(){if(!over){over=true;fail(Error("The answer broke off"))}}}}
const online=sig=>tx?Promise.resolve():new Promise((ok,no)=>{if(stopped)no(Error("Offline"));ready.push(ok);if(sig)sig.addEventListener("abort",()=>no(Error("Offline")),{once:true})});
/* A picture or a list is simply asked for again when the line broke. Never an order: the board may have it already. */
async function request(url,o={}){try{return await once(url,o)}catch(e){if((o.method||"GET")!="GET"||!e.again||(o.signal&&o.signal.aborted))throw e;return once(url,o)}}
async function once(url,o){const sig=o.signal,body=o.body==null?null:o.body instanceof Blob?o.body:new Blob([o.body]);await online(sig);if(sig&&sig.aborted)throw Error("Stopped");
id=id%255+1;const n=id;const answer=new Promise((ok,no)=>{const r=reader((h,b)=>{if(job==j)job=null;ok(new Response(h.status==204||h.status==304?null:b,{status:h.status,headers:h.h}))},e=>{if(job==j)job=null;no(e)}),j={id:n,got:r.add,end:r.end,fail:no};job=j;if(sig)sig.addEventListener("abort",()=>{if(job==j)job=null;no(Error("Stopped"));room4.splice(0).forEach(f=>f())},{once:true})});answer.catch(()=>{});
let head=(o.method||"GET")+" "+url+" HTTP/1.1\r\nHost: board\r\n";for(const[k,v]of Object.entries(o.headers||{}))head+=k+": "+String(v).replace(/[\r\n]/g,"")+"\r\n";if(body||o.method=="POST")head+="Content-Length: "+(body?body.size:0)+"\r\n";
await put("D",n,te.encode(head+"\r\n"));
for(let i=0;body&&i<body.size;){while(flying>WINDOW&&job&&job.id==n)await new Promise(f=>room4.push(f));if(!job||job.id!=n)break;const p=new Uint8Array(await body.slice(i,i+PART).arrayBuffer());await put("D",n,p);i+=p.length;if(o.progress)o.progress(Math.max(0,i-flying),body.size)}
return answer}
/* The part of XMLHttpRequest that the page uses for uploads */
class XHR{constructor(){this.h={};this.upload={};this.status=0;this.responseText=""}open(m,u){this.m=m;this.u=u}setRequestHeader(k,v){this.h[k]=v}send(b){request(this.u,{method:this.m,headers:this.h,body:b,progress:(l,t)=>this.upload.onprogress&&this.upload.onprogress({loaded:l,total:t})}).then(async r=>{this.status=r.status;this.responseText=await r.text();this.onload()},()=>this.onerror())}}
return{parse,fetch:request,XHR,reader,async connect(link,tell){const p=parse(link);if(!p)return false;say=tell;at=p.at;secret=p.secret;room=hex((await mac("room")).slice(0,16));stopped=false;again=1;if(ws){const w=ws;ws=null;w.close()}broken("New link");open();return true},stop(){stopped=true;clearTimeout(timer);if(ws){const w=ws;ws=null;w.close()}broken("Stopped")}}})();
if(typeof module!="undefined")module.exports=RELAY;
