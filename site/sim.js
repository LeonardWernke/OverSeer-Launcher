// The board on the "Try it" tab. A drawing of OverSeer for this page: not the firmware, and nothing is installed.
import { THEMES } from "./data.js";
import { bootChar, bootPose, idlePose, BOOT_MS, still } from "./eye.js";

const esc = s => String(s).replace(/[&<>"']/g, c => `&#${c.charCodeAt(0)};`);
const TILE = ["#1D4ED8", "#B91C1C", "#6D28D9", "#0F766E"];
const APPS = [
  { id: "breakout", name: "Breakout", about: "Move the paddle with your finger.", kb: 412, run: breakout },
  { id: "tank", name: "Fish tank", about: "Tap the water to feed the fish.", kb: 655, run: tank },
  { id: "rain", name: "Code rain", about: "Falling characters. Tap to stir.", kb: 389, run: rain },
  { id: "crash", name: "Broken app", about: "Crashes at once. See what happens.", kb: 221, run: null },
];
const tile = a => `<i class="tl" style="background:${TILE[APPS.indexOf(a)]}">${a.name[0]}</i>`;

export function startSim(root, setTheme, getTheme) {
  const $ = s => root.querySelector(s), lcd = $(".lcd"), ui = $(".lui"), cv = $("canvas"), g = cv.getContext("2d"), say = $(".says"), led = $(".led");
  let installed = APPS[0], card = [APPS[0]], allow = false, upright = false, stay = false, view = "home", pick = null, timer = 0, frame = 0, running = null, last = performance.now(), pt = { x: 160, y: 120, down: 0 };
  const color = n => getComputedStyle(lcd).getPropertyValue(n).trim();
  const tell = t => { say.textContent = t; };
  const stop = () => { clearInterval(timer); cancelAnimationFrame(frame); running = null; led.className = "led"; };
  const bar = (title, back) => `<div class="tb">${back ? `<button data-v="${back}">&lt; Back</button><b><em>//</em> ${esc(title)}</b>` : `<b><em>&lt;o&gt;</em> <span class="big">${esc(title)}</span></b>`}<em>${new Date().toTimeString().slice(0, 5)}</em></div>`;

  const VIEWS = {
    home: () => bar("OverSeer") + `<div class="bx row">${installed ? `${tile(installed)}<span><b>${installed.name}</b><small>Tap Start, then try RESET</small></span><button class="ac" data-do="start">Start</button>` : `<span><b>No app installed</b><small>Pick one under Get apps</small></span>`}</div>
      <div class="gr"><button data-v="mine">My apps</button><button data-v="get">Get apps</button><button data-v="files">Files</button><button data-v="settings">Settings</button></div><p class="c">Web: https://192.0.2.10/</p>`,
    get: () => bar("Get apps", "home") + `<small>Made for this page, not from the list</small>` + APPS.map(a => `<button class="it" data-a="${a.id}">${tile(a)}<span><b>${a.name}</b><small>${a.about}</small></span></button>`).join(""),
    info: () => bar(pick.name, "get") + `<div class="bx"><p>${pick.about}</p><p><small>Version: v1.0<br>Size: ${pick.kb} KB<br>Not signed: it gets full access to the board.</small></p>${allow ? "" : `<p class="er">Unsigned apps are off.</p>`}</div>
      <div class="gr">${allow ? `<button class="ac" data-do="install">Install</button>` : `<button class="ac" data-do="allow">Allow unsigned</button>`}<button data-do="save">Save</button></div>`,
    mine: () => bar("My apps", "home") + (card.map(a => `<div class="it">${tile(a)}<span><b>${a.name}</b><small>${a.kb} KB  Unsigned</small></span>${a == installed ? `<i class="tag">Installed</i>` : `<button class="ac" data-play="${a.id}" aria-label="Switch to ${a.name}">&#9654;</button>`}</div>`).join("") || "<p>The card is empty.</p>"),
    files: () => bar("Files", "home") + `<small>/sdcard</small>` + [["firmware", card.length + " files"], ["overseer", "Saved app data"], ["launcher", "Copy of OverSeer"]].map(([n, s]) => `<div class="it"><span><b>${n}</b><small>${s}</small></span></div>`).join(""),
    settings: () => bar("Settings", "home") + [["theme", "Theme", THEMES[getTheme()].name], ["upright", "Upright", upright ? "On" : "Off"], ["allow", "Unsigned apps", allow ? "Allowed" : "Off"], ["stay", "RESET button", stay ? "Stay in app" : "To OverSeer"]].map(([d, n, v]) => `<button class="it" data-do="${d}"><span><b>${n}</b></span><small>${v}</small></button>`).join(""),
  };
  function show(v) {
    stop(); view = v; cv.hidden = true; ui.hidden = false; ui.innerHTML = VIEWS[v](); lcd.classList.toggle("up", upright && v != "app"); last = performance.now();
  }
  function screen() { stop(); ui.hidden = true; cv.hidden = false; lcd.classList.toggle("up", false); g.fillStyle = color("--bg"); g.fillRect(0, 0, 320, 240); }
  function eyeFrame(pose) {
    const tone = ["--ac", "--mu", "--ac", "--ac", "--tx"].map(color);
    g.fillStyle = color("--bg"); g.fillRect(0, 0, 320, 240); g.font = "bold 9px Consolas,Menlo,monospace"; g.textAlign = "center"; g.textBaseline = "middle";
    for (let r = 0; r < 30; r++) for (let c = 0; c < 40; c++) {
      const [ch, t] = bootChar(c * 8 + 4 - 160, r * 8 + 4 - 120, pose);
      if (ch != " ") { g.globalAlpha = t == 2 ? .6 : 1; g.fillStyle = tone[t]; g.fillText(ch, c * 8 + 4, r * 8 + 4); }
    }
    g.globalAlpha = 1;
  }
  function boot(then) {
    screen(); view = "boot"; const t0 = performance.now();
    if (still.matches) { then(); return; }
    (function f() { const t = performance.now() - t0; if (t > BOOT_MS) { then(); return; } eyeFrame(bootPose(t)); frame = requestAnimationFrame(f); })();
  }
  function idle() { screen(); view = "idle"; const t0 = performance.now(); (function f() { eyeFrame(idlePose(performance.now() - t0)); frame = requestAnimationFrame(f); })(); }

  function install(a, start) {
    stop(); view = "install"; let p = 0;
    timer = setInterval(() => {
      p = Math.min(100, p + 2 + Math.random() * 4);
      const n = Math.round(p * .34);
      ui.innerHTML = bar("Install") + `<div class="bx"><div class="row">${tile(a)}<span><b>${a.name}</b><small>${p < 85 ? "Downloading and writing..." : "Checking..."}</small></span></div><pre>[${"#".repeat(n)}${"-".repeat(34 - n)}]</pre><p class="row"><em>${p | 0}%</em><small>${a.kb * p / 100 | 0} / ${a.kb} KB</small></p><p class="c"><small>RESET brings you back to OverSeer</small></p></div>`;
      if (p >= 100) { installed = a; if (!card.includes(a)) card.push(a); start ? launch() : show("home"); tell(`${a.name} is installed. The old app's data waits on the SD card.`); }
    }, still.matches ? 20 : 90);
  }
  function launch() {
    const a = installed;
    if (!a.run) return crash();
    screen(); view = "app"; running = a; led.className = "led on"; tell(`${a.name} runs and has the whole chip. OverSeer is not running now. Press RESET.`);
    const tick = a.run(g, pt); let was = performance.now();
    (function f(t) { const dt = Math.min(.04, Math.max(0, (t - was) / 1e3)); was = t; tick(dt); pt.down = 0; frame = requestAnimationFrame(f); })(was);
  }
  function crash() {
    screen(); view = "app"; let n = 0;
    const f = () => {
      if (++n > 4) { tell("Four quick restarts: the bootloader gave up on the app and selected OverSeer."); boot(() => show("home")); return; }
      g.fillStyle = "#000"; g.fillRect(0, 0, 320, 240); g.fillStyle = "#f87171"; g.font = "13px Consolas,Menlo,monospace"; g.textAlign = "left"; g.textBaseline = "alphabetic";
      ["Guru Meditation Error:", "Core 1 panic'ed (LoadProhibited)", "", `Rebooting... (${n})`].forEach((s, i) => g.fillText(s, 20, 90 + i * 20)); led.className = "led bad";
    };
    f(); timer = setInterval(f, 900); tell("This app crashes at every start. Watch the bootloader count.");
  }
  function reset() {
    const again = running && stay;
    tell(again ? "RESET is set to Stay in app: the app starts again. On the board, hold BOOT while the light is green to get back." : running ? "The bootloader saw an app and selected OverSeer." : "OverSeer starts again.");
    if (again) launch(); else boot(() => show("home"));
  }

  const act = {
    start: launch, allow() { allow = !allow; show(view); if (allow) tell("On the board this shows a warning first. The web page cannot switch it on."); },
    install() { install(pick, true); }, save() { if (!card.includes(pick)) card.push(pick); tell(`${pick.name} is on the SD card now. Find it under My apps.`); show("get"); },
    theme() { setTheme((getTheme() + 1) % THEMES.length); show("settings"); tell("These are the four themes of the board."); }, upright() { upright = !upright; show("settings"); }, stay() { stay = !stay; show("settings"); },
  };
  ui.addEventListener("click", e => {
    const b = e.target.closest("button"); if (!b) return; const d = b.dataset;
    if (d.v) show(d.v); else if (d.a) { pick = APPS.find(a => a.id == d.a); show("info"); } else if (d.play) install(APPS.find(a => a.id == d.play), true); else act[d.do]();
    ui.querySelector("button")?.focus({ preventScroll: true });
  });
  const move = e => { const r = cv.getBoundingClientRect(); pt.x = (e.clientX - r.left) / r.width * 320; pt.y = (e.clientY - r.top) / r.height * 240; };
  cv.addEventListener("pointermove", move);
  cv.addEventListener("pointerdown", e => { move(e); pt.down = 1; if (view == "idle") show("home"); else if (view == "boot") show("home"); });
  addEventListener("keydown", e => { if (running && root.offsetParent && (e.key == "ArrowLeft" || e.key == "ArrowRight")) { pt.x = Math.max(0, Math.min(320, pt.x + (e.key == "ArrowLeft" ? -22 : 22))); e.preventDefault(); } });
  $(".rst").onclick = reset;
  $(".bt").onclick = () => { if (view == "boot") { show("home"); tell("BOOT skips the start animation."); } else if (view == "app") tell("With the app monitor on, holding BOOT for 4 seconds ends the app."); else { idle(); tell("BOOT switches the display off. This board shows a dim eye instead."); } };
  setInterval(() => { if (root.offsetParent && !["app", "boot", "idle", "install"].includes(view) && performance.now() - last > 25000 && !still.matches) idle(); }, 1000);
  root.addEventListener("pointermove", () => { last = performance.now(); });
  new ResizeObserver(() => lcd.style.setProperty("--k", lcd.clientWidth / 320)).observe(lcd);
  show("home");
  // Away from the tab nothing has to run.
  return { enter() { if (view == "home") boot(() => show("home")); }, leave() { if (["app", "idle", "boot"].includes(view)) show("home"); }, theme() { if (!ui.hidden && view != "install") show(view); } };
}

/* ---- three small apps ---- */
function breakout(g, pt) {
  const C = ["#f87171", "#f59e0b", "#4ade80", "#22d3ee"]; let br, b, score = 0, lives = 3, over = 0;
  const serve = () => { b = { x: 160, y: 170, vx: 90 * (Math.random() < .5 ? -1 : 1), vy: -130 }; }, fresh = () => { br = []; for (let r = 0; r < 4; r++) for (let c = 0; c < 8; c++) br.push({ x: 4 + c * 39, y: 28 + r * 14, r }); };
  fresh(); serve();
  return dt => {
    const px = Math.max(28, Math.min(292, pt.x));
    if (over) { if (pt.down) { over = score = 0; lives = 3; fresh(); serve(); } }
    else {
      b.x += b.vx * dt; b.y += b.vy * dt;
      if (b.x < 4) b.vx = Math.abs(b.vx); if (b.x > 316) b.vx = -Math.abs(b.vx); if (b.y < 22) b.vy = Math.abs(b.vy);
      if (b.vy > 0 && b.y > 218 && b.y < 230 && Math.abs(b.x - px) < 32) { b.vy = -Math.abs(b.vy) * 1.02; b.vx = (b.x - px) * 5; }
      const i = br.findIndex(k => b.x > k.x - 3 && b.x < k.x + 37 && b.y > k.y - 3 && b.y < k.y + 13);
      if (i >= 0) { score += 10; br.splice(i, 1); b.vy = -b.vy; if (!br.length) { fresh(); b.y = 170; } }
      if (b.y > 244) { if (--lives) serve(); else over = 1; }
    }
    g.fillStyle = "#05070a"; g.fillRect(0, 0, 320, 240); for (const k of br) { g.fillStyle = C[k.r]; g.fillRect(k.x, k.y, 35, 10); }
    g.fillStyle = "#f1f5f9"; g.fillRect(px - 28, 222, 56, 6); g.fillRect(b.x - 3, b.y - 3, 6, 6);
    g.font = "12px Consolas,Menlo,monospace"; g.textAlign = "left"; g.textBaseline = "alphabetic"; g.fillText(`SCORE ${score}`, 6, 14); g.textAlign = "right"; g.fillText("O".repeat(lives), 314, 14);
    if (over) { g.textAlign = "center"; g.font = "18px Consolas,Menlo,monospace"; g.fillText("GAME OVER - TAP", 160, 140); }
  };
}
function tank(g, pt) {
  const S = [["><>", "<><"], ["><(((o>", "<o)))><"], [">=>", "<=<"], ["}><{{*>", "<*}}><{"]], C = ["#f59e0b", "#4ade80", "#f472b6", "#e2e8f0"];
  const fish = Array.from({ length: 9 }, (_, i) => ({ x: Math.random() * 320, y: 40 + Math.random() * 150, v: (15 + Math.random() * 25) * (i % 2 ? 1 : -1), k: i % 4 })), food = [], bub = []; let t = 0;
  return dt => {
    t += dt; if (pt.down) for (let i = 0; i < 4; i++) food.push({ x: pt.x + i * 8 - 12, y: Math.max(20, pt.y) });
    if (Math.random() < dt * 2) bub.push({ x: Math.random() * 320, y: 220 });
    g.fillStyle = "#04121f"; g.fillRect(0, 0, 320, 240); g.font = "bold 13px Consolas,Menlo,monospace"; g.textAlign = "center"; g.textBaseline = "middle";
    g.fillStyle = "#22d3ee"; g.fillText(Array.from({ length: 46 }, (_, i) => Math.sin(i * .7 + t * 2) > 0 ? "~" : "-").join(""), 160, 10);
    g.fillStyle = "#15803d"; for (let i = 0; i < 9; i++) for (let j = 0; j < 3 + i % 3; j++) g.fillText((j + (t | 0)) % 2 ? "(" : ")", 20 + i * 35, 222 - j * 11);
    g.fillStyle = "#a16207"; g.fillText("._".repeat(24), 160, 234);
    g.fillStyle = "#7dd3fc"; for (const b of bub) { b.y -= 30 * dt; g.fillText("o", b.x + Math.sin(b.y / 9) * 3, b.y); }
    g.fillStyle = "#fde68a"; for (const f of food) { f.y += 14 * dt; g.fillText("*", f.x, f.y); }
    for (const f of fish) {
      const n = food.reduce((m, q) => Math.hypot(q.x - f.x, q.y - f.y) < Math.hypot((m?.x ?? 1e4) - f.x, (m?.y ?? 1e4) - f.y) ? q : m, null);
      if (n) { f.v = Math.abs(f.v) * (n.x < f.x ? -1 : 1); f.x += f.v * dt * 1.6; f.y += Math.sign(n.y - f.y) * 34 * dt; if (Math.hypot(n.x - f.x, n.y - f.y) < 9) food.splice(food.indexOf(n), 1); }
      else { f.x += f.v * dt; f.y += Math.sin(t + f.k * 2) * 5 * dt; }
      if (f.x < -30) f.x = 345; if (f.x > 350) f.x = -25; f.y = Math.max(28, Math.min(205, f.y)); g.fillStyle = C[f.k]; g.fillText(S[f.k][f.v > 0 ? 0 : 1], f.x, f.y);
    }
    for (const l of [food, bub]) for (let i = l.length; i--;) if (l[i].y < 16 || l[i].y > 226) l.splice(i, 1);
  };
}
function rain(g, pt) {
  const n = 32, y = Array.from({ length: n }, () => Math.random() * -30), v = y.map(() => 8 + Math.random() * 16); let hue = 130; g.fillStyle = "#000"; g.fillRect(0, 0, 320, 240);
  return dt => {
    if (pt.down) { hue = (hue + 70) % 360; for (let i = 0; i < n; i++) v[i] = 8 + Math.random() * 26; }
    g.fillStyle = `rgba(0,0,0,${dt * 4})`; g.fillRect(0, 0, 320, 240); g.font = "bold 11px Consolas,Menlo,monospace"; g.textAlign = "center"; g.textBaseline = "middle";
    for (let i = 0; i < n; i++) {
      const o = y[i] | 0; y[i] += v[i] * dt; const c = () => "01<>[]{}#$%&*+=?XZ"[Math.random() * 18 | 0];
      if ((y[i] | 0) != o) { g.fillStyle = `hsl(${hue},80%,45%)`; g.fillText(c(), i * 10 + 5, o * 11 + 6); g.fillStyle = `hsl(${hue},90%,88%)`; g.fillText(c(), i * 10 + 5, (y[i] | 0) * 11 + 6); }
      if (y[i] > 24) y[i] = -Math.random() * 12;
    }
  };
}
