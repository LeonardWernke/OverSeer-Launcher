import { THEMES, BOARDS, BUILDS, HEADLESS, GROUPS, FEATURES, SCENES, FAQ } from "./data.js";
import { addEye, blink, lookAt, mood, redraw, startEyes, still, wake } from "./eye.js";

const $ = id => document.getElementById(id);
const esc = s => String(s).replace(/[&<>"']/g, c => `&#${c.charCodeAt(0)};`);
const wait = ms => new Promise(r => setTimeout(r, ms));
const REPO = "https://github.com/LeonardWernke/OverSeer-Launcher/blob/main/";
const store = { get(k) { try { return localStorage.getItem(k); } catch { return null; } }, set(k, v) { try { localStorage.setItem(k, v); } catch { /* private window */ } } };
const words = q => q.toLowerCase().split(/\s+/).filter(Boolean);
const hits = (text, q) => { const t = text.toLowerCase(); return words(q).every(w => t.includes(w)); };
const mark = (text, q) => { const w = words(q).map(s => s.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")); return w.length ? text.split(new RegExp(`(${w.join("|")})`, "i")).map((s, i) => i % 2 ? `<mark>${esc(s)}</mark>` : esc(s)).join("") : esc(text); };
const chips = (el, list, on, pick) => { el.innerHTML = list.map((t, i) => `<button data-i="${i}" aria-pressed="${i == on}">${esc(t)}</button>`).join(""); el.onclick = e => { const b = e.target.closest("button"); if (!b) return; [...el.children].forEach(c => c.setAttribute("aria-pressed", c == b)); pick(+b.dataset.i); }; };

/* ---- theme ---- */
let theme = 0, sim = null, manifest = null;
function setTheme(i) {
  theme = i; const t = THEMES[i], r = document.documentElement;
  for (const k of ["bg", "sf", "ac", "tx", "mu", "bd", "on"]) r.style.setProperty("--" + k, t[k]);
  r.classList.toggle("light", t.name == "Light"); store.set("theme", i);
  [...$("themes").children].forEach((b, n) => b.setAttribute("aria-pressed", n == i)); sim?.theme();
}
$("themes").innerHTML = THEMES.map((t, i) => `<button data-i="${i}" title="${t.name}" aria-label="${t.name}"><i style="background:linear-gradient(135deg,${t.bg} 50%,${t.ac} 50%)"></i></button>`).join("");
$("themes").onclick = e => { const b = e.target.closest("button"); if (b) setTheme(+b.dataset.i); };
setTheme(Math.min(THEMES.length - 1, Math.max(0, +store.get("theme") || 0)));

function setMotion(on) {
  if (on !== undefined) { still.own = !on; store.set("motion", on ? "on" : "off"); }
  document.documentElement.classList.toggle("still", still.matches);
  $("motion").textContent = still.matches ? "Motion: off" : "Motion: on"; wake(); redraw();
}
{ const m = store.get("motion"); setMotion(m ? m == "on" : undefined); }
$("motion").onclick = () => setMotion(still.matches);

// The way out of an empty list
const SHOW_ALL = `<button class="b" data-all>Show all</button>`;
document.addEventListener("click", e => {
  const s = e.target.closest("[data-all]")?.closest("section"); if (!s) return;
  const q = s.querySelector("input[type=search]"); q.value = ""; if (s.id == "t-features") $("fok").checked = false;
  s.querySelector(".chips button").click(); q.focus();
});

/* ---- tabs ---- */
const TABS = ["install", "files", "features", "try", "apps", "inside", "read"];
let tab = "";
function scramble(h) {
  if (!h || still.matches) return;
  const t = h.dataset.t ||= h.textContent, t0 = performance.now(); h.setAttribute("aria-label", t);
  (function f() { const n = (performance.now() - t0) / 380 * t.length; h.textContent = [...t].map((c, i) => i < n || c == " " ? c : "?*#%&$8MW@"[Math.random() * 10 | 0]).join(""); if (n < t.length) requestAnimationFrame(f); })();
}
function route() {
  const [name, a, b] = location.hash.slice(1).split("/").map(s => { try { return decodeURIComponent(s); } catch { return s; } }), next = TABS.includes(name) ? name : "install";
  if (next != tab) {
    const old = tab; tab = next; if ($("fd").open) $("fd").close();
    TABS.forEach(t => { $("t-" + t).hidden = t != next; });
    document.querySelectorAll("nav a").forEach(l => { if (l.hash == "#" + next) { l.setAttribute("aria-current", "page"); } else l.removeAttribute("aria-current"); });
    if (old) { scrollTo(0, 0); blink(); if (next != "install") scramble($("t-" + next).querySelector("h1")); }
    if (old == "try") sim?.leave();
    if (next == "try") import("./sim.js").then(m => { sim ||= m.startSim($("sim"), setTheme, () => theme); if (tab == "try") sim.enter(); }); // Only loaded when somebody opens it
    if (next == "inside") playScene();
    redraw();
  }
  if (next == "read") openDoc(a || "USER_MANUAL.md", b);
  if (next == "features") { const f = FEATURES.find(x => slug(x.t) == a); if (f) openFeature(f); else if ($("fd").open) $("fd").close(); }
}
const slug = s => s.toLowerCase().replace(/[^\w\- ]/g, "").replace(/ /g, "-");

/* ---- install ---- */
let busy = false, logPort = null;
$("boards").innerHTML = BOARDS.map(b => `<li><b>${esc(b.name)}</b><small>${esc(b.inch)}, ${esc(b.touch.split(" ")[0].toLowerCase())} touch${b.also ? ", " + esc(b.also) : ""}</small>${b.tested ? `<span class="st part">First start tested</span>` : ""}</li>`).join("");
const ready = () => { $("go").disabled = busy || !manifest || !navigator.serial; $("bsave").disabled = $("bfile").disabled = $("sopen").disabled = $("fopen").disabled = busy || !navigator.serial; };
if (!navigator.serial) {
  $("nos").hidden = $("fnos").hidden = false;
  $("nos").textContent = !isSecureContext ? "Installing works only over https:// or on localhost. The rest of this page works here too." : navigator.brave ? "Brave has the USB connection switched off. Open brave://flags, search for Web Serial, enable it and restart Brave. Chrome and Edge work at once." : "This browser cannot talk to USB boards. Open this page in Chrome or Edge on a computer. The rest of the page works here too.";
  $("fnos").textContent = $("nos").textContent;
}

const lines = [];
function log(s) { lines.push(s); if (lines.length > 600) lines.splice(0, 200); $("log").textContent = lines.join("\n"); $("log").scrollTop = 1e9; }
function say(t, cls = "") { $("msg").textContent = t; $("msg").className = cls; }
let stages = [];
function stage(name, p = 0) {
  const at = stages.indexOf(name), w = innerWidth < 600 ? 24 : 50, n = Math.round(p * w);
  $("stages").innerHTML = stages.map((s, i) => `<li class="${i < at ? "ok" : i == at ? "on" : ""}">${s}</li>`).join("");
  $("bar").textContent = `[${"#".repeat(n)}${"-".repeat(w - n)}] ${Math.round(p * 100)}%`; $("bar").setAttribute("aria-valuenow", Math.round(p * 100)); mood.progress = p;
}
function ask(title, html, yes, setup) {
  $("askt").textContent = title; $("askb").innerHTML = html; $("asky").textContent = yes; setup?.();
  return new Promise(res => { const d = $("ask"); d.returnValue = ""; $("asky").onclick = () => d.close("yes"); $("askn").onclick = () => d.close(""); d.onclose = () => res(d.returnValue == "yes"); d.showModal(); });
}
class Stop extends Error {}
const sayStop = "Stopped. Nothing was changed.";
function explain(e) {
  const m = e?.message || String(e);
  if (e?.name == "NotFoundError") return "No port was chosen. If the list was empty, see It does not work below.";
  if (/Failed to open|already open|InvalidState/i.test(m) || e?.name == "NetworkError" && !/lost/i.test(m)) return "The port is in use. Close other programs that use it, such as a serial monitor, and try again.";
  if (/lost|disconnected/i.test(m)) return "The connection broke. Check the cable and try again.";
  if (/serial data|noise|SLIP|damaged\.$/i.test(m)) return `Bytes got lost between the board and the computer, also at the slowest speed. Use another USB cable or socket, without a hub, and try again. (${m})`;
  if (/connect|sync|timeout/i.test(m)) return `The board does not answer. Hold BOOT while you click Install, or choose a slower speed under Options. (${m})`;
  return m;
}
async function saveCopy(b) {
  const data = await b.backup(p => stage("Save a copy", p)), url = URL.createObjectURL(new Blob([data])), n = new Date(), z = v => String(v).padStart(2, "0");
  const name = `board-backup-${n.getFullYear()}${z(n.getMonth() + 1)}${z(n.getDate())}-${z(n.getHours())}${z(n.getMinutes())}.bin`;
  let saved = false;
  const go = await ask("Save the copy", `<p>${data.length / 1048576} MB, compared with the board. It can hold Wi-Fi passwords: keep it private.</p><p><a class="b" id="dl" href="${url}" download="${name}">Save the file</a></p>`, "I have the file, go on", () => { $("asky").disabled = true; $("dl").onclick = () => { saved = true; $("asky").disabled = false; }; });
  $("asky").disabled = false; setTimeout(() => URL.revokeObjectURL(url), 60000);
  return go && saved;
}
// Every use of the board goes through here: one at a time, and the port is always given back.
async function withBoard(steps, work) {
  if (busy) return; busy = true; ready(); await stopLog(); await stopSetup(); $("done").hidden = $("sres").hidden = true; $("logb").hidden = true;
  let b = null, touched = false; stages = steps; lines.length = 0;
  const guard = e => e.preventDefault(); addEventListener("beforeunload", guard);
  try {
    say(""); const port = await navigator.serial.requestPort();
    $("prog").hidden = false; stage(steps[0]); $("step3").scrollIntoView({ behavior: still.matches ? "auto" : "smooth", block: "center" });
    const { Board, ...tools } = await import("./flash.js");
    b = new Board(port, +$("baud").value, log); const back = await work(b, tools, port, () => { touched = true; });
    logPort = port; $("logb").hidden = false; return back;
  } catch (e) {
    console.error(e); $("prog").hidden = true; blink(true);
    say(e instanceof Stop ? e.message : explain(e) + (touched ? " The board is only partly written and will not start. It is not damaged: install again." : ""), "er");
    if (!touched) try { await b?.restart(); } catch { /* it never answered */ }
  } finally { await b?.close(); removeEventListener("beforeunload", guard); mood.progress = -1; busy = false; ready(); }
}
$("go").onclick = () => {
  const update = document.querySelector("[name=mode]:checked").value == "update", copy = $("bak").checked, bare = $("nosc").checked;
  return withBoard(["Connect", ...(copy ? ["Save a copy"] : []), ...(update ? [] : ["Erase"]), "Write", "Restart"], async (b, { loadParts, refuse }, port, touch) => {
    say("Connecting..."); await b.connect();
    const want = manifest.builds[(bare ? HEADLESS : BUILDS)[b.chip]]; if (!want) throw new Stop(`There is no OverSeer for the chip ${b.chip} here. Nothing was changed.`);
    const no = refuse(b, want, update); if (no) throw new Stop(no);
    const parts = await loadParts(want), many = BOARDS.filter(x => !x.s3 == (b.chip == "ESP32")).map(x => esc(x.name)); // All files are here before anything is erased
    say(`Found an ${b.chip} with ${b.flashMB} MB of flash${b.installed ? ` and OverSeer ${b.installed}` : ""}.`);
    if (copy) { stage("Save a copy"); if (!await saveCopy(b)) throw new Stop(sayStop); }
    if (!await ask(update ? "Update this board?" : "Erase this board?", update ? `<p>Writes OverSeer ${esc(want.version)} for the ${b.chip}. Settings and the installed app stay.</p>` : `<p>Everything on the board is erased${b.installed ? `, also the settings of OverSeer ${esc(b.installed)} and its installed app` : ""}. ${copy ? "" : "<b>You did not save a copy, so there is no way back to it.</b> "}The SD card is not touched.</p><p>Then OverSeer ${esc(want.version)} for the ${b.chip} is written. ${bare ? "This is the version for boards without a screen: a screen stays dark." : `It works on these boards: ${[...new Set(many)].join(", ")}. Is yours one of them?`}</p>`, update ? "Update" : "Erase and install")) throw new Stop(sayStop);
    touch(); say("Do not unplug the board.");
    if (!update) { stage("Erase"); let p = 0; const t = setInterval(() => stage("Erase", p += (.95 - p) * .06), 400); try { await b.erase(); } finally { clearInterval(t); } }
    // An update leaves the partition table alone: it describes the data of the installed app.
    await b.write(parts.filter(p => !update || p.role != "partitions"), p => stage("Write", p));
    stage("Restart", 1); await b.restart(); await wait(300);
    [...$("stages").children].forEach(l => { l.className = "ok"; });
    say(`OverSeer ${want.version} is on the board, and every byte was compared. ${b.chip == "ESP32" ? "It starts now." : "Press RESET if it does not start by itself."}`, "ok"); $("done").hidden = bare; party();
    return bare;
  }).then(bare => { if (bare) openSetup(logPort); });
};
$("bsave").onclick = () => withBoard(["Connect", "Save a copy"], async b => { say("Connecting..."); await b.connect(); stage("Save a copy"); say("Reading the board."); const ok = await saveCopy(b); await b.restart(); $("prog").hidden = true; say(ok ? "The copy is saved." : "The copy was not saved.", ok ? "ok" : ""); });
$("bfile").onchange = () => {
  const file = $("bfile").files[0]; $("bfile").value = ""; if (!file) return;
  withBoard(["Connect", "Write", "Restart"], async (b, { refuseBackup }, port, touch) => {
    say("Connecting..."); const [data] = await Promise.all([file.size > 2 ** 25 ? Promise.reject(new Stop("This file is too large for a copy of a board.")) : file.arrayBuffer().then(x => new Uint8Array(x)), b.connect()]);
    const no = refuseBackup(b, data); if (no) throw new Stop(no);
    if (!await ask("Write this copy?", `<p><b>${esc(file.name)}</b> replaces everything on the board. Use only a copy of this same board.</p>`, "Write")) throw new Stop(sayStop);
    touch(); say("Do not unplug the board."); await b.write([{ data, offset: 0 }], p => stage("Write", p));
    stage("Restart", 1); await b.restart(); say("The copy is back on the board, and every byte was compared.", "ok");
  });
};
function party() {
  blink(true); if (still.matches) return; const r = $("bar").getBoundingClientRect();
  for (let i = 0; i < 60; i++) { const s = document.createElement("span"); s.className = "bit"; s.textContent = "@#%*+=O<>"[i % 9]; s.style.left = r.left + Math.random() * r.width + "px"; s.style.top = r.top + "px"; document.body.append(s); s.animate([{ transform: "none", opacity: 1 }, { transform: `translate(${Math.random() * 240 - 120}px,${-80 - Math.random() * 240}px)`, opacity: 1, offset: .5, easing: "ease-in" }, { transform: `translate(${Math.random() * 360 - 180}px,260px)`, opacity: 0 }], { duration: 1400 + Math.random() * 900, easing: "ease-out" }).onfinish = () => s.remove(); }
}
let reader = null, reading = null;
async function stopLog() { try { await reader?.cancel(); } catch { /* unplugged */ } await reading; }
$("logb").onclick = async () => {
  if (reader) { await stopLog(); return; }
  await stopFiles();
  try { await logPort.open({ baudRate: 115200 }); } catch (e) { say(explain(e), "er"); return; }
  $("logb").textContent = "Stop the log"; $("log").closest("details").open = true; lines.length = 0;
  const dec = new TextDecoder(); let rest = ""; reader = logPort.readable.getReader();
  reading = (async () => {
    try { for (;;) { const { value, done } = await reader.read(); if (done) break; const l = (rest + dec.decode(value, { stream: true })).replace(/\x1b\[[\d;]*m/g, "").split(/\r?\n/); rest = l.pop(); if (l.length) log(l.join("\n")); } } catch (e) { say(explain(e), "er"); }
    reader.releaseLock(); reader = null; try { await logPort.close(); } catch { /* unplugged */ } $("logb").textContent = "Show the board's log";
  })();
};
/* The first setup of a board without a screen */
let con = null;
async function stopSetup() { await stopFiles(); $("setup").hidden = true; const c = con; con = null; await c?.close(); }
async function setupStep(text, work) { // One command at a time
  if (busy) return; busy = true; ready(); $("sgo").disabled = $("sscan").disabled = true; say(text);
  try { await work(); } catch (e) { console.error(e); say(explain(e), "er"); if (con?.gone) await stopSetup(); }
  busy = false; ready(); $("sgo").disabled = $("sscan").disabled = false;
}
async function findNetworks() {
  const { networks } = await import("./setup.js"), l = networks(await con.run("scan", { ms: 20000 }));
  $("snets").innerHTML = l.map(n => `<option value="${esc(n.name)}">${n.open ? "open" : "with password"}, ${n.rssi} dBm</option>`).join("");
  say(l.length ? `${l.length} networks found.` : "No network found. You can type the name.");
}
async function openSetup(port) {
  await stopLog(); await stopSetup(); $("sres").hidden = true;
  await setupStep("Waiting for the board. The first start takes some seconds.", async () => {
    const { Console } = await import("./setup.js"), c = new Console(port, log);
    try { await c.open(); con = c; await c.ready(); } catch (e) { con = null; await c.close(); $("logb").hidden = false; throw e; }
    logPort = port; $("logb").hidden = true; $("setup").hidden = false; $("sname").focus(); await findNetworks();
  });
}
$("sopen").onclick = async () => { let port; try { port = await navigator.serial.requestPort(); } catch (e) { say(explain(e), "er"); return; } $("done").hidden = true; await openSetup(port); $("step3").scrollIntoView({ block: "center" }); };
$("sscan").onclick = () => setupStep("Searching networks.", findNetworks);
$("setup").onsubmit = e => {
  e.preventDefault(); const name = $("sname").value, pass = $("spass").value, pin = $("spin").value;
  setupStep("Connecting. This can take 25 seconds.", async () => {
    const { badInput } = await import("./setup.js"), bad = badInput(name, pass, pin); if (bad) { say(bad, "er"); return; }
    if (pin) { const r = await con.run("pin set", { answer: pin }); if (!r.ok) { say(r.msg, "er"); return; } }
    const j = await con.run("join " + name, { answer: pass, ms: 40000 }); if (!j.ok) { say(j.msg, "er"); return; }
    const p = await con.run("pin"), s = await con.run("status");
    $("surl").href = $("surl").textContent = /^https:\/\/[\d.]+\/$/.test(j.url) ? j.url : ""; $("spinr").textContent = p.pin || "-"; $("scert").textContent = s.cert || "Not ready yet. Type status on the board's console.";
    $("spass").value = $("spin").value = ""; await stopSetup(); $("sres").hidden = false; $("logb").hidden = false; say("Connected.", "ok");
  });
};

/* ---- files on the SD card ---- */
let fcon = null, dir = "/sdcard", fbusy = false, fhalt = false, fkeep = 0;
const fsay = (t, cls = "") => { $("fmsg").textContent = t; $("fmsg").className = cls; };
const bytes = n => n < 1024 ? `${n} B` : n < 1048576 ? `${Math.round(n / 1024)} KB` : `${(n / 1048576).toFixed(1)} MB`;
function fbar(p) { const w = innerWidth < 600 ? 24 : 50, n = Math.round(p * w); $("fbar").textContent = `[${"#".repeat(n)}${"-".repeat(w - n)}] ${Math.round(p * 100)}%`; $("fbar").setAttribute("aria-valuenow", Math.round(p * 100)); }
async function stopFiles() { clearInterval(fkeep); fhalt = true; const c = fcon; fcon = null; $("fon").hidden = true; $("foff").hidden = false; await c?.stop(); }
// One thing at a time. What the board refuses is said, and the list stays.
async function fdo(text, work, long) {
  if (fbusy || !fcon) return; fbusy = true; fhalt = false; fsay(text); $("fbox").setAttribute("aria-busy", "true"); if (long) { fbar(0); $("fprog").hidden = false; }
  const guard = e => e.preventDefault(); if (long) addEventListener("beforeunload", guard);
  try { const t = await work(); await flist(); fsay(t || "", "ok"); } catch (e) {
    console.error(e); const { Refused } = await import("./files.js"), over = !(e instanceof Refused); fsay(over ? explain(e) : e.message + ".", "er");
    if (over || /^(Refused|The board is locked)/.test(e.message)) await stopFiles(); else try { await flist(); } catch { await stopFiles(); }
  } finally { fbusy = false; $("fprog").hidden = true; $("fbox").removeAttribute("aria-busy"); removeEventListener("beforeunload", guard); }
}
async function flist() {
  const at = dir, l = await fcon.list(at), names = at.slice(1).split("/");
  $("fpath").innerHTML = names.map((n, i) => `<button data-to="/${esc(names.slice(0, i + 1).join("/"))}"${i == names.length - 1 ? ' aria-current="page"' : ""}>${i ? esc(n) : "SD card"}</button>`).join("<span>/</span>");
  $("frows").innerHTML = l.map((f, i) => `<li>${f.dir ? `<button class="fn" data-do="open" data-i="${i}">${esc(f.name)}/</button>` : `<span class="fn">${esc(f.name)}</span>`}<small>${f.dir ? "Folder" : bytes(f.size)}</small><span class="fa">${f.dir ? "" : `<button data-do="save" data-i="${i}" aria-label="Save ${esc(f.name)} on this computer">Save</button>`}<button data-do="name" data-i="${i}" aria-label="Rename ${esc(f.name)}">Rename</button><button data-do="move" data-i="${i}" aria-label="Move ${esc(f.name)}">Move</button><button data-do="del" data-i="${i}" aria-label="Delete ${esc(f.name)}">Delete</button></span></li>`).join("") || "<li>This folder is empty.</li>";
  $("frows").items = l;
}
const line = (label, value) => `<label class="f"><span>${label}</span><input id="aski" type="text" maxlength="180" autocomplete="off" spellcheck="false" value="${esc(value)}"></label>`;
async function askLine(title, label, value, yes) { let v = value; const ok = await ask(title, line(label, value), yes, () => { $("aski").oninput = () => { v = $("aski").value; }; $("aski").onkeydown = e => { if (e.key == "Enter") { e.preventDefault(); $("asky").click(); } }; }); return ok ? v.trim() : null; }
$("fopen").onclick = async () => {
  if (busy) return; busy = true; ready(); let c = null;
  try {
    const port = await navigator.serial.requestPort(); await stopLog(); await stopSetup(); logPort = port; fhalt = false;
    const { Files } = await import("./files.js"); c = new Files(port); fsay("Waiting for the board. This can take some seconds.");
    const about = await c.start({ asked: () => fsay("Press Allow on the board."), stopped: () => fhalt });
    if (!about.totalKB) throw new Error("There is no SD card in the board. Put one in and connect again.");
    fsay("Connected. Trying a higher speed."); await c.faster($("baud").value == 115200 ? 115200 : 921600);
    fcon = c; dir = "/sdcard"; $("foff").hidden = true; $("fon").hidden = false; $("finfo").textContent = `${about.board}, OverSeer ${about.version}. ${bytes(about.freeKB * 1024)} of ${bytes(about.totalKB * 1024)} free. ${c.speed} baud.`;
    clearInterval(fkeep); fkeep = setInterval(() => { if (!fbusy) fcon?.info().catch(async e => { if (fbusy) return; await stopFiles(); fsay(explain(e), "er"); }); }, 20000);
    await fdo("Reading the card.", () => offerParts(about));
  } catch (e) { console.error(e); await c?.stop(); fsay(explain(e), "er"); }
  busy = false; ready();
};
// Programs that OverSeer adds to large apps. With Wi-Fi the board loads them itself.
async function offerParts(about) {
  const p = manifest?.parts; $("fparts").hidden = true; if (!p || !about.parts || about.version != manifest.version) return "Connected.";
  let there = []; try { there = await fcon.list("/sdcard/overseer"); } catch (e) { if (!/cannot|not/i.test(e.message)) throw e; }
  if (!there.some(f => f.name == p.name && f.size == p.size)) { $("fpt").textContent = `The card has no files of OverSeer ${about.version} yet (${bytes(p.size)}). Large apps and the monitor need them. With Wi-Fi the board loads them itself.`; $("fparts").hidden = false; }
  return "Connected.";
}
$("fpgo").onclick = () => fdo("Sending the files of OverSeer.", async () => {
  const p = manifest.parts, r = await fetch(p.path, { cache: "no-store" }); if (!r.ok) throw new (await import("./files.js")).Refused("The file did not load. Check the internet connection");
  const b = await r.blob(), sum = [...new Uint8Array(await crypto.subtle.digest("SHA-256", await b.arrayBuffer()))].map(x => x.toString(16).padStart(2, "0")).join("");
  if (sum != p.sha256) throw new (await import("./files.js")).Refused("The file arrived damaged. Try again");
  try { await fcon.mkdir("/sdcard/overseer"); } catch { /* it is there */ }
  await fcon.write("/sdcard/overseer/" + p.name, b, { progress: fbar, stopped: () => fhalt }); $("fparts").hidden = true; return "The files of OverSeer are on the card.";
}, true);
async function sendFiles(l) {
  l = [...l]; if (!l.length || fbusy || !fcon) return; const { badName } = await import("./files.js"), have = new Map($("frows").items.map(f => [f.name.toLowerCase(), f]));
  const bad = l.map(f => [f, badName(f.name)]).find(x => x[1]); if (bad) { fsay(`${bad[0].name}: ${bad[1]}`, "er"); return; }
  const old = l.filter(f => have.has(f.name.toLowerCase())); if (old.some(f => have.get(f.name.toLowerCase()).dir)) { fsay("A folder with this name is there already.", "er"); return; }
  if (old.length && !await ask(old.length == 1 ? "Replace this file?" : `Replace ${old.length} files?`, `<p>${old.slice(0, 8).map(f => esc(f.name)).join(", ")}${old.length > 8 ? " and more" : ""}: there already.</p>`, "Replace")) return;
  await fdo("Sending.", async () => {
    let n = 0; for (const f of l) { fsay(`Sending ${f.name}, ${++n} of ${l.length}, ${bytes(f.size)}.`); await fcon.write(`${dir}/${f.name}`, f, { progress: fbar, stopped: () => fhalt }); }
    return l.length == 1 ? `${l[0].name} is on the card.` : `${l.length} files are on the card.`;
  }, true);
}
$("fsend").onchange = () => { const l = [...$("fsend").files]; $("fsend").value = ""; sendFiles(l); };
$("fon").ondragover = e => { e.preventDefault(); $("fbox").classList.add("drop"); };
$("fon").ondragleave = () => $("fbox").classList.remove("drop");
$("fon").ondrop = e => { e.preventDefault(); $("fbox").classList.remove("drop"); const l = [...e.dataTransfer.items].filter(i => i.kind == "file"); if (l.some(i => i.webkitGetAsEntry?.()?.isDirectory)) fsay("Whole folders are not possible. Make the folder here and drop its files.", "er"); else sendFiles(e.dataTransfer.files); };
$("fstop").onclick = () => { fhalt = true; };
$("fend").onclick = async () => { if (fbusy) return; await stopFiles(); fsay("Disconnected."); };
$("fre").onclick = () => fdo("Reading the card.", () => "");
$("fpath").onclick = e => { const to = e.target.dataset.to; if (to && !fbusy) { dir = to; fdo("", () => ""); } };
$("fmk").onclick = async () => {
  const n = await askLine("New folder", "Name", "", "Make it"); if (n == null) return; const { badName } = await import("./files.js"), bad = badName(n); if (bad) { fsay(bad, "er"); return; }
  fdo("Making the folder.", async () => { await fcon.mkdir(`${dir}/${n}`); return `The folder ${n} is there.`; });
};
$("frows").onclick = async e => {
  const b = e.target.closest("[data-do]"); if (!b || fbusy) return; const f = $("frows").items[b.dataset.i], path = `${dir}/${f.name}`, { badName } = await import("./files.js");
  if (b.dataset.do == "open") { dir = path; fdo("", () => ""); }
  if (b.dataset.do == "save") fdo(`Reading ${f.name}, ${bytes(f.size)}.`, async () => { const u = URL.createObjectURL(await fcon.read(path, { progress: fbar, stopped: () => fhalt })), a = document.createElement("a"); a.href = u; a.download = f.name; a.click(); setTimeout(() => URL.revokeObjectURL(u), 60000); return `${f.name} is on this computer.`; }, true);
  if (b.dataset.do == "name") { const n = await askLine("Rename", "New name", f.name, "Rename"); if (n == null || n == f.name) return; const bad = badName(n); if (bad) { fsay(bad, "er"); return; } fdo("Renaming.", async () => { await fcon.rename(path, `${dir}/${n}`); return "Renamed."; }); }
  if (b.dataset.do == "move") { const n = await askLine("Move", "To the folder", dir, "Move"); if (n == null) return; const to = "/" + n.split("/").filter(Boolean).join("/"); if (to == dir) return; if (!/^\/sdcard(\/|$)/.test(to)) { fsay("Folders start with /sdcard.", "er"); return; } fdo("Moving.", async () => { await fcon.move(path, to, fbar); return `Moved to ${to}.`; }, true); }
  if (b.dataset.do == "del" && await ask(`Delete ${f.dir ? "this folder" : "this file"}?`, `<p><b>${esc(f.name)}</b>${f.dir ? " and everything in it" : ""}. This cannot be undone.</p>`, "Delete")) fdo("Deleting.", async () => { await fcon.remove(path, fbar); return `${f.name} is deleted.`; });
};
$("faq").innerHTML = FAQ.map(([q, a]) => `<h3>${esc(q)}</h3><p>${esc(a)}</p>`).join("");

/* ---- features ---- */
const STATE = { ok: "Tested", part: "Partly tested", new: "Not tested on a board" };
let fgroup = 0, shown = FEATURES, current = null;
function renderFeatures() {
  const q = $("fq").value; shown = FEATURES.filter(f => (!fgroup || f.g == GROUPS[fgroup - 1]) && (!$("fok").checked || f.state == "ok") && hits([f.t, f.s, f.g, ...f.d].join(" "), q));
  $("fn").textContent = shown.length ? `${shown.length} of ${FEATURES.length}` : "Nothing fits.";
  $("fl").innerHTML = shown.map(f => `<a class="card" href="#features/${slug(f.t)}"><b>${mark(f.t, q)}</b><span>${mark(f.s, q)}</span>${f.state ? `<i class="st ${f.state}">${STATE[f.state]}</i>` : ""}</a>`).join("") || SHOW_ALL;
}
function openFeature(f) {
  current = f; const [file, a] = f.doc.split("#");
  $("fdb").innerHTML = `<h2 id="fdt">${esc(f.t)}</h2><p>${esc(f.s)}</p>${f.d.map(d => `<p>${esc(d)}</p>`).join("")}<p>${f.state ? `<span class="st ${f.state}">${STATE[f.state]}</span> ` : ""}<a href="#read/${file}${a ? "/" + a : ""}">Read more</a>${f.action ? ` &nbsp; <button class="b" id="fa">Next theme</button>` : ""}</p>`;
  if (f.action) $("fa").onclick = () => setTheme((theme + 1) % THEMES.length);
  if (!$("fd").open) $("fd").showModal();
}
const browse = d => { const l = shown.includes(current) ? shown : FEATURES, f = l[(l.indexOf(current) + d + l.length) % l.length]; history.replaceState(null, "", "#features/" + slug(f.t)); openFeature(f); };
$("fp").onclick = () => browse(-1); $("fx").onclick = () => browse(1); $("fc").onclick = () => $("fd").close();
$("fd").onkeydown = e => { if (e.key == "ArrowLeft") browse(-1); if (e.key == "ArrowRight") browse(1); };
$("fd").onclick = e => { if (e.target == $("fd")) $("fd").close(); };
$("fd").onclose = () => { if (location.hash.startsWith("#features/")) history.replaceState(null, "", "#features"); };
chips($("fg"), ["All", ...GROUPS], 0, i => { fgroup = i; renderFeatures(); }); $("fq").oninput = $("fok").onchange = renderFeatures;

/* ---- apps ---- */
const KINDS = [["Security tools", /security|wi-fi and bluetooth (tools|scanner)|deauth|wi-fi traffic|cameras, trackers|tool collection/i], ["Live data", /live|weather|earthquake|stories|scores|statistics|shows devices|articles|aircraft/i], ["Fun", /fish|jokes|games|code, about|screensavers|art display/i]];
const kind = a => a.name == "NerdMiner" ? "Fun" : (KINDS.find(k => k[1].test(a.about)) || ["Tools"])[0];
let apps = [], agroup = 0; const AK = ["All", "Fun", "Live data", "Tools", "Security tools"];
function renderApps() {
  const q = $("aq").value, l = apps.filter(a => (!agroup || a.kind == AK[agroup]) && hits(`${a.name} ${a.about} ${a.kind}`, q));
  $("an").textContent = l.length ? `${l.length} of ${apps.length}` : "Nothing fits.";
  $("al").innerHTML = l.map(a => { const n = [...a.name].reduce((s, c) => s + c.charCodeAt(0), 0) % 4, tag = /^https:\/\//.test(a.project) ? ["a", ` href="${esc(a.project)}" target="_blank" rel="noopener noreferrer"`] : ["div", ""]; return `<${tag[0]} class="card"${tag[1]}><div class="hd"><i class="tl" style="background:${["#1D4ED8", "#B91C1C", "#6D28D9", "#0F766E"][n]}">${esc(a.name[0])}</i><b>${mark(a.name, q)}</b></div><span>${mark(a.about, q)}</span></${tag[0]}>`; }).join("") || SHOW_ALL;
}
$("aq").oninput = renderApps;
$("dice").onclick = async () => {
  const c = [...$("al").querySelectorAll(".card")]; if (!c.length) return; $("dice").disabled = true; let i = 0;
  for (let n = still.matches ? 1 : 14; n--;) { c.forEach(x => x.classList.remove("hit")); i = Math.random() * c.length | 0; c[i].classList.add("hit"); if (n) await wait(50 + (14 - n) * 9); }
  c[i].scrollIntoView({ behavior: still.matches ? "auto" : "smooth", block: "center" }); const r = c[i].getBoundingClientRect(); lookAt(r.left + r.width / 2, r.top); $("dice").disabled = false;
};

/* ---- inside ---- */
let mb = 4;
const PART = { sys: ["fs", "Settings and boot"], os: ["os", "OverSeer"], fs: ["fs", "Launcher files"], ap: ["ap", "App and its data"], fr: ["fr", "Free"], ld: ["ld", "Loader"] };
function renderMap() {
  const kb = +$("sz").value, space = mb == 4 ? 2624 : 14912, wide = mb == 4 && kb > space && kb <= 3884, no = kb > space && !wide;
  // Always the same seven blocks, so that a change can slide.
  const l = wide ? [["sys", 64], ["os", 0], ["fs", 0], ["ap", kb], ["fr", 3884 - kb], ["fs", 64], ["ld", 64]] : [["sys", 64], ["os", 1344], ["fs", 64], ["ap", Math.min(kb, space)], ["fr", Math.max(0, space - kb)], ["fs", 0], ["ld", 0]];
  if (!$("map").firstChild) $("map").innerHTML = `<div class="fl" aria-hidden="true">${"<div></div>".repeat(7)}</div><div class="key"></div>`;
  const f = $("map").firstChild; f.classList.toggle("no", no);
  l.forEach(([k, v], i) => { const d = f.children[i]; d.className = PART[k][0]; d.style.flexGrow = v; d.title = `${PART[k][1]}, ${v} KB`; d.style.borderRightWidth = v ? "" : 0; });
  $("map").lastChild.innerHTML = l.filter(([, v]) => v).map(([k, v]) => `<span class="fl-k"><i style="background:${{ fs: "var(--mu)", os: "var(--ac)", ap: no ? "var(--er)" : "var(--ok)", fr: "var(--bd)", ld: "var(--wa)" }[PART[k][0]]}"></i>${PART[k][1]} ${k == "ap" ? kb : v} KB</span>`).join("");
  $("szt").textContent = `${kb} KB`;
  $("fit").textContent = no ? `Too large. ${mb == 4 ? "3884 KB is the most, and only on the ESP32-2432S024R." : "14912 KB is the most."}` : wide ? "Fits as a large app: it takes the launcher's space too. OverSeer waits on the SD card, and RESET brings it back in about 12 seconds. Only on the ESP32-2432S024R." : "Fits next to OverSeer. Both stay in flash, and RESET switches back at once.";
}
$("sz").oninput = renderMap;
$("mb").onclick = e => { const b = e.target.closest("button"); if (!b) return; mb = +b.dataset.m; [...$("mb").children].forEach(c => c.setAttribute("aria-pressed", c == b)); $("sz").max = mb == 4 ? 4100 : 15500; renderMap(); };
let scene = 0, run = 0;
async function playScene() {
  const me = ++run; $("sc").innerHTML = SCENES[scene].s.map(([t, d]) => `<li><b>${esc(t)}</b>${esc(d)}</li>`).join(""); const l = [...$("sc").children];
  if (still.matches) { l.forEach(x => x.classList.add("on")); return; }
  for (const x of l) { await wait(350); if (me != run) return; l.forEach(y => y.classList.remove("now")); x.classList.add("on", "now"); await wait(1100); if (me != run) return; }
}
chips($("sg"), SCENES.map(s => s.t), 0, i => { scene = i; playScene(); }); $("play").onclick = playScene; renderMap();

/* ---- read ---- */
const docs = new Map();
let marked = null, openNow = "";
const getDoc = f => { if (!docs.has(f)) docs.set(f, fetch("generated/docs/" + encodeURIComponent(f)).then(r => { if (!r.ok) throw new Error(r.status); return r.text(); }).catch(e => { docs.delete(f); throw e; })); return docs.get(f); };
const plain = s => s.replace(/!\[[^\]]*\]\([^)]*\)/g, "").replace(/\[([^\]]*)\]\([^)]*\)/g, "$1").replace(/[*`#>|]/g, "").replace(/\s+/g, " ").trim();
function listDocs() { let g = ""; $("rl").innerHTML = (manifest?.docs || []).map(d => `${d.group != g ? `<h3>${esc(g = d.group)}</h3>` : ""}<a href="#read/${esc(d.file)}"${d.file == openNow ? ` aria-current="page"` : ""}>${esc(d.title)}</a>`).join(""); }
async function openDoc(file, anchor) {
  const el = $("doc"), d = manifest?.docs.find(x => x.file == file);
  if (!d) { el.innerHTML = `<h1>Not found</h1><p>${manifest ? "This page has no such document." : "The documents are missing. Run scripts/build_site.py."}</p>`; return; }
  if (openNow != file) {
    openNow = file; if (!$("rq").value) listDocs();
    try {
      const [text, m] = await Promise.all([getDoc(file), marked || import("./vendor/marked.js").then(x => marked = x.marked)]); if (openNow != file) return;
      el.innerHTML = m.parse(text); const seen = {};
      el.querySelectorAll("h1,h2,h3,h4").forEach(h => { const s = slug(h.textContent); h.id = "d-" + s + (seen[s] ? "-" + seen[s] : ""); seen[s] = (seen[s] || 0) + 1; });
      el.querySelectorAll("table").forEach(t => { const w = document.createElement("div"); w.className = "tw"; w.tabIndex = 0; t.replaceWith(w); w.append(t); });
      el.querySelectorAll("a[href]").forEach(a => {
        const h = a.getAttribute("href"); if (h[0] == "#") { a.href = `#read/${file}/${h.slice(1)}`; return; }
        if (!/^[a-z]+:/i.test(h)) { const u = new URL(h, "https://x/" + d.source), f = u.pathname.split("/").pop(); if (manifest.docs.some(x => "/" + x.source == u.pathname)) { a.href = `#read/${f}${u.hash ? "/" + u.hash.slice(1) : ""}`; return; } a.href = REPO + u.pathname.slice(1) + u.hash; }
        a.target = "_blank"; a.rel = "noopener noreferrer";
      });
      el.querySelectorAll("img").forEach(i => { if (!i.src.startsWith("data:")) i.replaceWith(i.alt); });
    } catch { openNow = ""; el.innerHTML = "<h1>Cannot load this page</h1><p>Check the connection and choose it again.</p>"; return; }
  }
  const to = anchor && document.getElementById("d-" + anchor); if (to) to.scrollIntoView(); else scrollTo(0, 0);
}
let rt = 0;
$("rq").oninput = () => { clearTimeout(rt); rt = setTimeout(async () => {
  const q = $("rq").value.trim(); if (q.length < 2) { listDocs(); return; }
  const out = [];
  await Promise.all((manifest?.docs || []).map(async (d, n) => {
    let h = "", c = 0, text = ""; try { text = await getDoc(d.file); } catch { return; }
    for (const l of text.split("\n")) { if (/^#{1,4} /.test(l)) h = plain(l); const s = plain(l); if (c < 3 && hits(s, q)) { c++; const at = Math.max(0, s.toLowerCase().indexOf(words(q)[0]) - 30); out.push({ n, d, h, s: (at ? "..." : "") + s.slice(at, at + 110) }); } }
  }));
  if ($("rq").value.trim() != q) return; out.sort((a, b) => a.n - b.n);
  $("rl").innerHTML = out.map(o => `<a href="#read/${esc(o.d.file)}/${esc(slug(o.h))}">${esc(o.d.title)}<small>${mark(o.s, q)}</small></a>`).join("") || "<p class='mu'>No page has this.</p>";
}, 150); };

/* ---- start ---- */
addEye($("mini"), false); addEye($("eye"), true); startEyes(); $("eye").onclick = () => blink(true);
renderFeatures(); ready();
addEventListener("hashchange", route);
addEventListener("keydown", e => { if (e.key == "/" && !/INPUT|SELECT/.test(document.activeElement.tagName) && !document.querySelector("dialog[open]")) { const s = $("t-" + tab).querySelector("input[type=search]"); if (s) { e.preventDefault(); s.focus(); } } });
const json = u => fetch(u, { cache: "no-cache" }).then(r => { if (!r.ok) throw new Error(u); return r.json(); });
json("generated/manifest.json").then(m => {
  manifest = m; $("ver").textContent = `${m.version} (${m.commit})`; $("ver").title = m.date;
  ready(); listDocs();
}).catch(() => { $("bnote").hidden = false; $("bnote").textContent = "The firmware list is missing. On your own computer, run scripts/build_site.py first."; }).finally(route);
json("generated/apps.json").then(l => { apps = l.map(a => ({ ...a, kind: kind(a) })).sort((a, b) => a.name.localeCompare(b.name)); chips($("ag"), AK, 0, i => { agroup = i; renderApps(); }); renderApps(); }).catch(() => { $("an").textContent = "The app list is missing."; });
