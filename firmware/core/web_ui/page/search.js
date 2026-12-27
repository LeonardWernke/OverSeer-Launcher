/* ---- search. Built into index.html by scripts/build_web_page.py, tested by tests/test_page_search.js.
   Ranking is Okapi BM25 over three fields (name, topic, text), as in Lucene and other search engines. Words
   that are not in a document also match by their beginning or with a typing error, for less points. ---- */
const KINDS={app:"bin uf2 elf hex",image:"img fat spiffs littlefs",radio:"ir sub nfc rfid",look:"vlw bdf ttf otf fnt fon bmp jpg jpeg png gif svg ico raw rgb565",sound:"mp3 wav ogg flac aac mid mod rtttl",script:"js py mpy lua be wasm bas",page:"html htm css",data:"csv json txt md ini cfg conf yaml yml xml log pdf gcode pem crt cer sig",pack:"zip gz tar",code:"ino c h cpp hpp"};
const KIND_NAME={app:"App",image:"Disk image",radio:"Infrared or radio",look:"Picture or font",sound:"Sound",script:"Script",page:"Web page",data:"Data",pack:"Archive",code:"Source code"};
/* How often a file of this kind is what somebody wants on the card */
const KIND_USE={app:1,radio:.8,look:.6,sound:.6,script:.6,page:.6,image:.4,data:.3,pack:.3,code:0};
const EXT_KIND={};for(const k in KINDS)for(const e of KINDS[k].split(" "))EXT_KIND[e]=k;
const ext=n=>{const i=n.lastIndexOf(".");return i>0?n.slice(i+1).toLowerCase():""};
const kindOf=n=>EXT_KIND[ext(n)]||"";
/* A name for what lies at an address. A page without an ending of its own is a web page. */
function urlName(u){let n="";try{const x=new URL(u);n=x.pathname.split("/").pop();try{n=decodeURIComponent(n)}catch(e){}if(!kindOf(n))n=(n||x.hostname)+".html"}catch(e){}return n}
/* "owner/project" from the address of a project on GitHub, or "". The address of one file in it is not a project. */
function projectOf(u){const m=/^https?:\/\/(?:www\.)?github\.com\/([\w-][\w.-]*)\/([\w.-]+?)(?:\.git)?(?:\/(?:tree\/.*|releases(?:\/(?:tag\/.*|latest)?)?)?)?(?:[?#].*)?$/i.exec(u);return m&&!/^\.+$/.test(m[2])?m[1]+"/"+m[2]:""}
/* The page that shows a file on GitHub is not the file. */
const fileOf=u=>u.replace(/^https?:\/\/(?:www\.)?github\.com\/([^\/]+\/[^\/]+)\/(?:blob|raw)\//i,"https://raw.githubusercontent.com/$1/");
/* Other words for the same thing. They count for less than the word itself. */
const SAME=[["ir","infrared","remote"],["wifi","wireless","wlan"],["bt","ble","bluetooth"],["game","games","arcade"],["pic","image","picture","photo"],["sound","audio","music"],["bin","firmware","app"],["html","web","webpage"],["clock","time"],["emulator","emu"],["cyd","2432s028","2432s024","yellow"],["font","fonts"]];
const STOP=new Set("a an and for from in of on or the to with".split(" "));
function words(s){return String(s||"").normalize("NFKD").replace(/[\u0300-\u036f]/g,"").replace(/([a-z])([A-Z])/g,"$1 $2").toLowerCase().replace(/wi-fi/g,"wifi").split(/[^\p{L}\p{N}]+/u).filter(w=>w&&!STOP.has(w)).map(w=>w.length>3&&/[^s]s$/.test(w)?w.slice(0,-1):w)}
/* Changes to get from a to b: letters added, lost, replaced or swapped. Stops above max. */
function typos(a,b,max){if(Math.abs(a.length-b.length)>max)return max+1;let p2=[],p=Array.from({length:b.length+1},(_,i)=>i);for(let i=1;i<=a.length;i++){const c=[i];let low=i;for(let j=1;j<=b.length;j++){c[j]=Math.min(p[j]+1,c[j-1]+1,p[j-1]+(a[i-1]!=b[j-1]));if(i>1&&j>1&&a[i-1]==b[j-2]&&a[i-2]==b[j-1])c[j]=Math.min(c[j],p2[j-2]+1);low=Math.min(low,c[j])}if(low>max)return max+1;p2=p;p=c}return p[b.length]}
/* 1 = the word itself, less = only close to it, 0 = something else. The first letter must be right. */
function near(q,w){if(q==w)return 1;if(q.length>1&&w.startsWith(q))return.5+.3*q.length/w.length;if(q.length>3&&w.includes(q))return.4;const max=q.length>7?2:q.length>3?1:0;if(max&&q[0]==w[0]&&!/^\d+$/.test(q)){const d=typos(q,w,max);if(d<=max)return.45-.12*(d-1)}return 0}
/* "tetris ext:bin -demo" */
function parseQuery(s){const q={words:[],not:[],ext:[],plain:""},rest=[];for(const t of String(s||"").trim().split(/\s+/)){const m=/^(?:ext|type):\.?([\w,.]+)$/i.exec(t);if(m)q.ext.push(...m[1].toLowerCase().split(",").map(x=>x.replace(/^\./,"")).filter(Boolean));else if(/^-./.test(t))q.not.push(...words(t));else if(t)rest.push(t)}
q.plain=rest.join(" ");q.words=[...new Set(words(q.plain))];return q}
/* items: {name,topic,text,boost}. boost is 0 to 1. Returns the ones that match, best first. */
function rank(items,q){const W=[3,1.5,1],K=1.2,B=.75,docs=items.map(it=>{const f=[words(it.name),words(it.topic),words(it.text)],tf=new Map();f.forEach((l,i)=>l.forEach(w=>tf.set(w,(tf.get(w)||0)+W[i])));return{it,tf,len:f[0].length*W[0]+f[1].length*W[1]+f[2].length*W[2]}});
const ok=docs.filter(d=>!q.not.some(w=>d.tf.has(w))&&(!q.ext.length||q.ext.includes(ext(d.it.name))));const boost=d=>d.it.boost||0,name=(a,b)=>a.it.name<b.it.name?-1:a.it.name>b.it.name?1:0;
if(!q.words.length)return ok.sort((a,b)=>boost(b)-boost(a)||name(a,b)).map(d=>d.it);
const N=docs.length,avg=docs.reduce((s,d)=>s+d.len,0)/N||1,all=new Set();docs.forEach(d=>d.tf.forEach((_,w)=>all.add(w)));
const terms=q.words.map(w=>{const hit=new Map(),put=(v,s)=>{if(s>(hit.get(v)||0))hit.set(v,s)},alt=SAME.filter(g=>g.includes(w)).flat();const known=all.has(w);for(const v of all){const n=near(w,v);if(!known||n>=.5)put(v,n);if(v!=w&&alt.includes(v))put(v,.6)}
let df=0;docs.forEach(d=>{for(const v of hit.keys())if(d.tf.has(v)){df++;break}});return{hit,idf:Math.log(1+(N-df+.5)/(df+.5))}});
const joined=q.words.join(" ");ok.forEach(d=>{let s=0,found=0;for(const t of terms){let tf=0,best=0;for(const[v,n]of d.tf){const h=t.hit.get(v);if(h){tf=Math.max(tf,n*h);best=Math.max(best,h)}}if(tf){found++;s+=t.idf*best*tf*(K+1)/(tf+K*(1-B+B*d.len/avg))}}
/* All words together say much more than one common word */
s*=(found/terms.length)**2;if(words(d.it.name).join(" ").includes(joined))s*=1.3;d.found=found;d.s=s*(1+.5*boost(d))});
const need=terms.length>2?terms.length-1:terms.length;let r=ok.filter(d=>d.found>=need);if(!r.length)r=ok.filter(d=>d.found);
return r.sort((a,b)=>b.s-a.s||name(a,b)).map(d=>d.it)}
/* The same words with typing errors corrected from the words of the items, or "" */
function guess(items,q){const n=new Map();for(const it of items)for(const w of words(it.name+" "+(it.topic||"")+" "+(it.text||"")))n.set(w,(n.get(w)||0)+1);let any=false;const out=q.words.map(w=>{if(n.has(w)||w.length<4||/^\d+$/.test(w))return w;let best=w,top=0;for(const[v,c]of n){if(v[0]!=w[0]||v.length<4)continue;const max=w.length>7?2:1,d=typos(w,v,max);if(d<=max&&10-d*4+Math.min(3,c)>top){top=10-d*4+Math.min(3,c);best=v}}if(best!=w)any=true;return best});return any?out.join(" "):""}
/* A name that the card takes and the board accepts (rlp_dll_file_ok) */
function cardName(n){const i=n.lastIndexOf("."),e=n.slice(i),s=n.slice(0,i).replace(/[^\x20-\x7e]|[\/\\:*?"<>|]/g,"_").replace(/^[. ]+/,"").slice(0,76-e.length);return(s||"file")+e}
