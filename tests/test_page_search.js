/* Tests firmware/core/web_ui/page/search.js. Run: node tests/test_page_search.js */
"use strict";
const assert=require("assert"),fs=require("fs"),path=require("path"),root=path.join(__dirname,"..");
const src=fs.readFileSync(path.join(root,"firmware/core/web_ui/page/search.js"),"utf8");
const s=new Function(src+";return{guess,words,typos,near,parseQuery,rank,cardName,kindOf,ext,EXT_KIND,urlName,projectOf,fileOf}")();
const find=(items,q)=>s.rank(items,s.parseQuery(q)).map(i=>i.name);

/* The board accepts exactly the endings that the page offers */
const c=fs.readFileSync(path.join(root,"firmware/core/app_manager/app_download_logic.c"),"utf8");
const types=[.../kTypes\[\] =([^;]*);/.exec(c)[1].matchAll(/"([^"]*)"/g)].map(m=>m[1]).join("").trim().split(/\s+/);
assert.deepStrictEqual(Object.keys(s.EXT_KIND).sort(),types.sort());

assert.deepStrictEqual(s.words("MyTetris_v2.bin for the Wi-Fi games"),["my","tetri","v2","bin","wifi","game"]);
assert.equal(s.typos("clock","clcok",2),1);assert.equal(s.typos("abc","xyz",2),3);
assert(s.near("tetris","tetris")==1&&s.near("tetr","tetris")<1&&s.near("tetr","tetris")>s.near("tertis","tetris")&&s.near("tertis","tetris")>0);
assert.equal(s.near("2432","2433"),0,"numbers have no typing errors");assert.equal(s.near("ir","in"),0);
assert.deepStrictEqual(s.parseQuery("samsung TV ext:.IR,sub -old"),{words:["samsung","tv"],not:["old"],ext:["ir","sub"],plain:"samsung TV"});

const L=[{name:"Tetris.bin",topic:"games",text:"Falling blocks"},{name:"Snake.bin",topic:"games",text:"Like tetris, but with a snake"},{name:"Samsung_TV.ir",topic:"infrared remotes",text:""},{name:"LG_TV.ir",topic:"infrared remotes",text:""},{name:"clock.html",topic:"time",text:"A clock for the browser"},{name:"old_clock.html",topic:"",text:""},{name:"cafe.json",topic:"",text:"Café menu"}];
assert.deepStrictEqual(find(L,"tetris"),["Tetris.bin","Snake.bin"]);
assert.deepStrictEqual(find(L,"tertis")[0],"Tetris.bin");
assert.deepStrictEqual(find(L,"samsung tv")[0],"Samsung_TV.ir");
assert.deepStrictEqual(find(L,"samsung tv remote").slice(0,1),["Samsung_TV.ir"]);
assert.deepStrictEqual(find(L,"ir").sort(),["LG_TV.ir","Samsung_TV.ir"]);
assert.deepStrictEqual(find(L,"infrared").sort(),["LG_TV.ir","Samsung_TV.ir"]);
assert.deepStrictEqual(find(L,"clock -old"),["clock.html"]);assert.deepStrictEqual(find(L,"ext:html").sort(),["clock.html","old_clock.html"]);
assert.deepStrictEqual(find(L,"tv ext:json"),[]);assert.deepStrictEqual(find(L,"menü café"),["cafe.json"]);
assert.deepStrictEqual(find(L,"zzzzqq"),[]);assert.deepStrictEqual(find([],"x"),[]);
assert.equal(s.guess(L,s.parseQuery("tertis")),"tetri");assert.equal(s.guess(L,s.parseQuery("tetris")),"");assert.equal(s.guess(L,s.parseQuery("samsnug tv")),"samsung tv");assert.equal(s.guess(L,s.parseQuery("qqqqqq")),"");
/* The name of what lies at an address */
for(const[u,n]of[["https://a.example/games/snake.html","snake.html"],["https://a.example/","a.example.html"],["https://a.example/My%20Tool.bin?raw=1#x","My Tool.bin"],["https://a.example/about","about.html"],["https://a.example/100%.html","100%.html"],["https://a.example/x.exe","x.exe.html"],["https://",""]])assert.equal(s.urlName(u),n,u);
/* Addresses on GitHub: a project, or one file in it */
for(const[u,n]of[["https://github.com/a-b/c.d","a-b/c.d"],["http://www.github.com/a/b.git","a/b"],["https://github.com/a/b/","a/b"],["https://github.com/a/b/tree/main/x/y","a/b"],["https://github.com/a/b/releases/tag/v1","a/b"],["https://github.com/a/b?tab=readme#x","a/b"],["https://github.com/a/b/blob/main/x.html",""],["https://github.com/a/b/releases/download/v1/x.bin",""],["https://github.com/a",""],["https://github.com/a/..",""],["https://evil.example/github.com/a/b",""],["https://github.com.evil.example/a/b",""]])assert.equal(s.projectOf(u),n,u);
assert.equal(s.fileOf("https://github.com/a/b/blob/main/x/y.html"),"https://raw.githubusercontent.com/a/b/main/x/y.html");assert.equal(s.fileOf("https://x.example/a/b/blob/c"),"https://x.example/a/b/blob/c");
/* The same words: the more useful one first */
assert.deepStrictEqual(find([{name:"a clock.json",boost:.1},{name:"b clock.bin",boost:1}],"clock"),["b clock.bin","a clock.json"]);
/* A rare word counts more than a common one */
const many=Array.from({length:50},(_,i)=>({name:"esp32 demo "+i}));assert.equal(find([...many,{name:"esp32 weather"}],"esp32 weather")[0],"esp32 weather");
for(const n of ["../../a.ir",".hidden.json","a:b?.txt","é.html","x".repeat(200)+".json"," .txt"]){const m=s.cardName(n);assert(/^[^.\s\/\\:*?"<>|][\x20-\x7e]*\.[a-z]+$/.test(m)&&!/[\/\\:*?"<>|]/.test(m)&&m.length<=80,m)}
const big=Array.from({length:8000},(_,i)=>({name:"file"+i+(i%7?"":" weather")+".json",text:"folder"+i%90+"/icons/part"+i})),t=performance.now();s.rank(big,s.parseQuery("wether icons station"));const ms=performance.now()-t;console.log("8000 files: "+Math.round(ms)+" ms");assert(ms<3000);
console.log("ALL PAGE SEARCH TESTS PASSED!");
