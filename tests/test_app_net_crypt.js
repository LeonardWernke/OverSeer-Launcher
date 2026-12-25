/* Tests the encryption in firmware/core/web_ui/page/app_screen.html. Run: node tests/test_app_net_crypt.js */
"use strict";
const assert=require("assert"),fs=require("fs"),path=require("path"),crypto=require("crypto");
const src=fs.readFileSync(path.join(__dirname,"../firmware/core/web_ui/page/app_screen.html"),"utf8");
const part=src.slice(src.indexOf("/* CRYPT:"),src.indexOf("/* CRYPT END */"));
const{chaSession,chaXor,chaTag,chaProof,ChaReader}=new Function(part+";return{chaSession,chaXor,chaTag,chaProof,ChaReader}")();
const words=b=>Array.from({length:b.length/4},(_,i)=>b.readUInt32LE(4*i)),hex=u=>Buffer.from(u).toString("hex");
function seal(k,n,d){const c=crypto.createCipheriv("chacha20-poly1305",k,n,{authTagLength:16});return[Buffer.concat([c.update(d),c.final()]),c.getAuthTag()]}

/* Against the library of node, also with values that carry far */
for(let i=0;i<400;i++){const k=i%5?crypto.randomBytes(32):Buffer.alloc(32,255),n=crypto.randomBytes(12),d=i%3?crypto.randomBytes(i):Buffer.alloc(i,255);
const[c,t]=seal(k,n,d),e=chaXor(words(k),words(n),d);assert.equal(hex(e),hex(c));assert.equal(hex(chaTag(words(k),words(n),e)),hex(t))}
/* HChaCha20: draft-irtf-cfrg-xchacha, 2.2.1 */
const s=chaSession(words(Buffer.from("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f","hex")),words(Buffer.from("000000090000004a0000000031415927","hex")));
assert.equal(hex(new Uint8Array(new Uint32Array(s).buffer)),"82413b4227b27bfed30e42508a877d73a0f9e4d58a74a853c12ec41326d3ecdc");
/* The proofs that tests/test_app_net_module.c expects. The position is 300, 200, down */
const FINGER=new Function(fs.readFileSync(path.join(__dirname,"../firmware/core/web_ui/page/monitor.js"),"utf8")+";return monFinger")()(300,200,1);
const key=Buffer.alloc(32);key.write("ABCDEFGHIJKLMNOPQRSTUV");const salt=Buffer.from([...Array(16).keys()]),ses=chaSession(words(key),words(salt));
const proofs=[["s",0],["w",1],[FINGER,2],["x",3]].map(([c,n])=>chaProof(ses,n,c));
const c=fs.readFileSync(path.join(__dirname,"test_app_net_module.c"),"utf8");for(const p of proofs)assert(c.includes(p),"test_app_net_module.c needs "+p);

/* Pieces in any split. A changed, missing or repeated piece ends it */
const kb=Buffer.from(new Uint32Array(ses).buffer),data=[crypto.randomBytes(512),crypto.randomBytes(1),crypto.randomBytes(77)];
const piece=(d,i)=>{const n=Buffer.alloc(12);n.writeUInt32LE(2,0);n.writeUInt32LE(i,4);const[e,t]=seal(kb,n,d);return Buffer.concat([Buffer.from([d.length&255,d.length>>8]),e,t])};
const all=data.map(piece);
for(const step of[1,7,530,5000]){const out=[],r=new ChaReader(ses,d=>out.push(Buffer.from(d))),b=Buffer.concat(all);for(let i=0;i<b.length;i+=step)r.push(b.subarray(i,i+step));assert.deepStrictEqual(Buffer.concat(out),Buffer.concat(data))}
const bad=Buffer.from(all[0]);bad[100]^=1;
for(const b of[bad,all[1],Buffer.concat([all[0],all[0]])])assert.throws(()=>new ChaReader(ses,()=>{}).push(b),/tag/);
console.log("ALL APP NET CRYPT TESTS PASSED!");
