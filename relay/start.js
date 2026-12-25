/* The first card of the page: takes the link and shows the state. The main script starts below it and waits. */
"use strict";
(()=>{const $=i=>document.getElementById(i),store=()=>{try{return localStorage}catch(e){return null}},KEY="overseer-link";
let link=/^#k=[\w-]{43}$/.test(location.hash)?location.hash:"";
/* The key leaves the address bar, so that it does not end up in the history or in a screenshot */
if(link)history.replaceState(null,"",location.pathname);let kept="";try{kept=(store()&&store().getItem(KEY))||""}catch(e){}
const tell=(m,end)=>{document.body.classList.toggle("away",!!m);$("rlm").textContent=m;$("rl").hidden=!m;$("rlf").hidden=!end&&!!link;$("rlw").hidden=!link||!!end};
async function go(l){link=l;$("rlk").value="";if(await RELAY.connect(l,tell))return;link="";tell("This link is not complete. Copy it again from the board's page.",true)}
$("rlf").onsubmit=e=>{e.preventDefault();const l=$("rlk").value||link;try{const s=store();if(s)if($("rlr").checked)s.setItem(KEY,/^#/.test(l)?location.origin+"/"+l:l);else s.removeItem(KEY)}catch(e){}go(l)};
$("rlw").onclick=()=>{RELAY.stop();link="";tell("Another board? Paste its link.",true);try{store().removeItem(KEY)}catch(e){}};
if(link||kept){$("rlr").checked=!!kept;go(link||kept)}else tell("Paste the link from the page of your board: Wi\u2011Fi > Relay.",true)})();
