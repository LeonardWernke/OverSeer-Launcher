/* Tests firmware/core/web_ui/page/monitor.js. Run: node tests/test_page_monitor.js [recorded stream]... */
"use strict";
const assert=require("assert"),fs=require("fs"),path=require("path");
const src=fs.readFileSync(path.join(__dirname,"../firmware/core/web_ui/page/monitor.js"),"utf8");
const{MonReader,monRow,monOpen,monTouch,monFinger}=new Function("performance",src+";return{MonReader,monRow,monOpen,monTouch,monFinger}")(performance);
function packet(type,row,data){const b=[type.charCodeAt(0),row&255,data.length&255,data.length>>8,...data];let x=0,y=0;for(const c of b){x=(x+c)%255;y=(y+x)%255}return[0xA5,0x5A,...b,x,y]}
function row(y,wide,c){const d=[(wide?1:0)|(y>>8)<<1];for(let left=wide?320:240;left;){const n=Math.min(left,128);d.push(n-1,c>>8,c&255);left-=n}return packet("R",y,d)}

const rows=[],states=[],rd=new MonReader(r=>rows.push(r),s=>states.push(s));
const bad=row(9,1,0x1234);bad[8]^=1;
const all=Uint8Array.from([0x41,0xA5,0xA5,...row(5,1,0xF800),0xA5,0x5A,0x52,...bad,...packet("S",0,[1,0x28,1,1]),...row(300,0,0x07E0)]);
for(const b of all)rd.push(Uint8Array.of(b));
assert.deepStrictEqual(rows.map(r=>[r.y,r.w,r.h]),[[5,320,240],[300,240,320]]);
assert.deepStrictEqual([...rows[0].px.slice(-4)],[255,0,0,255]);assert.deepStrictEqual([...rows[1].px.slice(0,4)],[0,255,0,255]);
assert.deepStrictEqual(states,[{version:1,wide:true,busy:true,touch:false}]);assert.equal(rd.touch,false);rd.push(Uint8Array.from(packet("S",0,[1,0x28,1,0,1])));assert.equal(rd.touch,true);
rows.length=0;rd.push(all);assert.equal(rows.length,2);assert.equal(rd.b.length,0);
/* Literal pixels, and rows that do not add up */
const lit=[1];for(let i=0;i<320;i+=128){const n=Math.min(128,320-i);lit.push(127+n);for(let j=0;j<n;j++)lit.push(0,31)}
assert.deepStrictEqual([...monRow(0,Uint8Array.from(lit)).px.slice(0,4)],[0,0,255,255]);
assert.equal(monRow(0,Uint8Array.from([1,127,0,0])),null);assert.equal(monRow(240,Uint8Array.from(lit)),null);
assert.equal(monRow(0,Uint8Array.from([...lit,0,0,0])),null);assert.equal(monRow(0,Uint8Array.from([1,255,0])),null);
for(let k=0;k<20000;k++){const d=Uint8Array.from({length:1+Math.random()*40|0},()=>Math.random()*256);monRow(d[0],d)}
/* Streams recorded from a real run */
for(const f of process.argv.slice(2)){const seen=new Set();let n=0;const r=new MonReader(x=>{seen.add(x.y);n++},()=>{});const d=fs.readFileSync(f);for(let i=0;i<d.length;i+=777)r.push(d.subarray(i,i+777));console.log(path.basename(f)+": "+n+" rows, "+seen.size+" different")}

/* The port: a long break calls the app, 'k' keeps it awake, and the port is closed at the end */
(async()=>{let down=0,on=0,out="",ctl,closed=0,ended=null;const port={async open(o){assert.equal(o.baudRate,921600);this.readable=new ReadableStream({start(c){ctl=c}});this.writable=new WritableStream({write(d){out+=new TextDecoder().decode(d);if(on)ctl.enqueue(Uint8Array.from(row(3,1,0xFFFF)))}})},async setSignals(s){assert.deepStrictEqual(Object.keys(s),["break"]);if(s.break)down=performance.now();else on=performance.now()-down>=50},async close(){assert(!this.readable.locked&&!this.writable.locked);closed++}};
let n=0;const link=await monOpen(port,new MonReader(()=>n++,()=>{}),w=>ended=w);await new Promise(r=>setTimeout(r,1300));assert(n>=2&&/^kfk+$/.test(out));await link.send("x");assert(out.endsWith("x"));await link.close();await new Promise(r=>setTimeout(r,50));assert.equal(closed,1);assert.strictEqual(ended,"");

/* Noise ends the stream, the app starts anew and forgets the caller: the same port must show it again */
let calls=0,ctl2,awake=0,lost=0,gone="";const mk=()=>new ReadableStream({start(c){ctl2=c}});let cur=mk(),err=0;
const port2={get readable(){if(lost)return null;if(err){err=0;cur=mk()}return cur},async open(){this.writable=new WritableStream({write(){if(awake)ctl2.enqueue(Uint8Array.from(row(3,1,0xFFFF)))}})},async setSignals(s){if(s.break)calls++;else awake=1},async close(){}};
let m=0;const l2=await monOpen(port2,new MonReader(()=>m++,()=>{}),w=>gone=w);const pause=t=>new Promise(r=>setTimeout(r,t));await pause(1200);assert(m>=2);assert.equal(calls,1);
err=1;ctl2.error(new Error("FramingError"));await pause(1300);const before=m;assert(before>=3);assert.equal(gone,"");
awake=0;await pause(4800);assert(calls>=2,"called again");assert(m>before);assert.equal(l2.quiet(),false);
lost=1;ctl2.error(new Error("NetworkError"));await pause(100);assert(gone.includes("unplugged"));

/* A finger: a short tap reaches the app, moves are joined while the way is slow, and a resting finger is repeated */
assert.deepStrictEqual(monFinger(319,239,1),[116,191,226,155].map((v,i)=>[116,128|319&127,128|(319|239<<9)>>7&127,128|(319|239<<9|1<<18)>>14][i]));
const evs={},cvs={width:320,height:240,clientWidth:640,clientHeight:480,clientLeft:1,clientTop:1,getBoundingClientRect:()=>({left:10,top:20}),setPointerCapture(){},addEventListener(k,f){evs[k]=f}};
let sent=[],ways={view:{touch:true},send:async c=>{await pause(20);const v=c[1]&127|(c[2]&127)<<7|(c[3]&127)<<14;sent.push([v&511,v>>9&511,v>>18,performance.now()])}},way=ways;
monTouch(cvs,()=>way);const ev=(x,y,id=1)=>({clientX:x,clientY:y,pointerId:id,button:0,preventDefault(){}});
evs.pointerdown(ev(11,21));evs.pointerup(ev(11,21));await pause(250);
assert.deepStrictEqual(sent.map(s=>s.slice(0,3)),[[0,0,1],[0,0,0]]);assert(sent[1][3]-sent[0][3]>=95);sent=[];
evs.pointerdown(ev(111,221));evs.pointerdown(ev(300,300,2));for(let i=1;i<=50;i++)evs.pointermove(ev(111+i*20,221));evs.pointermove(ev(0,0,2));await pause(600);
assert(sent.length>=3&&sent.length<=5,String(sent.length));assert.deepStrictEqual(sent[0].slice(0,3),[50,100,1]);assert.deepStrictEqual(sent[1].slice(0,3),[319,100,1]);
evs.pointerup(ev(0,0,2));evs.pointercancel(ev(0,0));await pause(200);assert.equal(sent[sent.length-1][2],0);const count=sent.length;await pause(500);assert.equal(sent.length,count);
sent=[];ways.view.touch=false;evs.pointerdown(ev(11,21));evs.pointerup(ev(11,21));way=null;evs.pointerdown(ev(11,21));await pause(150);assert.equal(sent.length,0);
/* A way that fails does not block the next one */
way={view:{touch:true},send(){throw Error("closed")}};evs.pointerdown(ev(11,21));evs.pointerup(ev(11,21));await pause(250);
/* A finger comes as touch events. The pointer events of the same finger do not count twice, and Safari may not take it over. */
sent=[];way=ways;ways.view.touch=true;let stopped=0;const fing=(x,y,id=0)=>({changedTouches:[{identifier:id,clientX:x,clientY:y}],cancelable:true,preventDefault(){stopped++}}),same=(x,y)=>Object.assign(ev(x,y,9),{pointerType:"touch"});
evs.pointerdown(same(11,21));evs.touchstart(fing(11,21));evs.touchstart(fing(200,200,1));evs.touchmove(fing(211,221));evs.pointercancel(same(11,21));await pause(150);
assert.equal(sent[0][2],1);assert.notEqual(sent[sent.length-1][2],0,"the browser's pointercancel does not end the touch");
evs.touchend(fing(200,200,1));evs.touchend(fing(211,221));await pause(250);assert.equal(sent[sent.length-1][2],0);assert(stopped>=4);
{const n=sent.length;evs.pointerdown(ev(11,21));evs.pointerup(ev(11,21));await pause(250);assert.equal(sent.length,n+2,"the mouse works after a finger")}
sent=[];ways.view.touch=false;stopped=0;evs.touchstart(fing(11,21));evs.touchmove(fing(11,90));assert.equal(stopped,0,"without control the page scrolls");
/* Full screen: the picture is in the middle */
sent=[];way=ways;ways.view.touch=true;cvs.clientWidth=1000;evs.pointerdown(ev(11+180+2,21));evs.pointerup(ev(0,0));await pause(200);assert.deepStrictEqual(sent[0].slice(0,3),[1,0,1]);
console.log("ALL PAGE MONITOR TESTS PASSED!")})().catch(e=>{console.error(e);process.exit(1)});
