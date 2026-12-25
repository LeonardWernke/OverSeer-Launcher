// The two eyes of OverSeer. paintEye: the one of the board's web page (firmware/core/web_ui/page/index.html),
// idea from github.com/excepterr/asciieye (MIT). bootChar and bootPose: firmware/ui/boot/eye_render.c.
// Follows the setting of the computer until somebody uses the Motion button.
const system = matchMedia("(prefers-reduced-motion:reduce)");
export const still = { own: null, get matches() { return this.own ?? system.matches; } };
const RAMP = " .:-=+*#%@", IRIS = "?*#%&$8MW", rnd = Math.random;
const eyes = [];
let mouse = null, tx = 0, ty = 0, jx = 0, jy = 0, p = 3, open = 0, seen = -9e3, look = 0, blinkAt = 2500, shut = 0, hit = -1e3, was = 0;
export const mood = { progress: -1 }; // 0..1 while the installer writes: the iris fills

export function addEye(el, big) {
  el.replaceChildren(...[0, 1, 2].map(() => document.createElement("pre")));
  const e = { el, big, ly: [...el.children], on: false, x: 0, y: 0, vx: 0, vy: 0 };
  eyes.push(e);
  // Also says no while the tab with this eye is hidden
  new IntersectionObserver(l => { e.on = l[l.length - 1].isIntersecting; if (e.on) { wake(); redraw(); } }).observe(el);
}
export function blink(startle) { shut = performance.now(); if (startle) hit = shut; }
export function lookAt(px, py) {
  mouse = [px, py]; seen = performance.now();
  if (still.matches) redraw();
}
// Size of the drawing: columns, rows, units per column and row, and the row and offset of the middle
const shape = b => b ? { w: 76, h: 22, sx: .6, sy: 1, cy: 10.2, oy: 0 } : { w: 17, h: 7, sx: 42 / 16, sy: 16 / 6, cy: 3, oy: -1.1 };
const FAR_X = 9, FAR_Y = 3.6; // How far the iris can move
// Each eye looks from its own place on the screen. The iris is under the mouse, or as far as it can go on the straight line to it.
function aim(e) {
  const r = e.ly[0].getBoundingClientRect(), s = shape(e.big); if (!r.width) return [e.x, e.y];
  const X = ((mouse[0] - r.left) / r.width * s.w - s.w / 2) * s.sx, Y = ((mouse[1] - r.top) / r.height * s.h - .5 - s.cy) * s.sy + s.oy;
  const k = 1 / Math.max(1, Math.hypot(X / FAR_X, Y / FAR_Y));
  return [X * k / FAR_X, Y * k / FAR_Y];
}
let running = false;
// The loop ends when nobody can see an eye, and starts again from here.
export function wake() { if (!running && !still.matches && !document.hidden) { running = true; requestAnimationFrame(step); } }

function step(t) {
  if (still.matches || document.hidden || !eyes.some(e => e.on)) { running = false; return; }
  requestAnimationFrame(step);
  if (t - was < 33) return;
  const dt = Math.min(.05, (t - was) / 1e3); was = t;
  if (!mouse && t > look) { tx = rnd() < .35 ? 0 : rnd() * 1.7 - .85; ty = rnd() < .35 ? 0 : rnd() * 1.2 - .6; look = t + 900 + rnd() * 2600; }
  if (rnd() < .03) { jx = rnd() * .06 - .03; jy = rnd() * .06 - .03; }
  for (const e of eyes) if (e.on) {
    const [ax, ay] = mouse ? aim(e) : [tx + jx, ty + jy];
    e.vx += ((ax - e.x) * 220 - e.vx * 26) * dt; e.vy += ((ay - e.y) * 220 - e.vy * 26) * dt; e.x += e.vx * dt; e.y += e.vy * dt;
  }
  if (t > blinkAt) { shut = t; blinkAt = t + 2500 + rnd() * 4500; }
  const s = (t - shut) / 110; open = s < 1 ? 1 - s : s < 2.4 ? (s - 1) / 1.4 : 1;
  p += ((t - hit < 500 ? 1.7 : t - seen < 1500 ? 2.7 : 3.2 + Math.sin(t / 900) * .25) - p) * .14;
  draw(t);
}
function draw(t) { for (const e of eyes) if (e.on) paint(t, e); }
function paint(t, { x, y, ly, big: b }) {
  const { w, h, sx, sy, cy, oy } = shape(b), cx = (w - 1) / 2, lt = b ? 1 : sy * .65, o = ["", "", ""], ink = Math.max(0, 1 - (t - hit) / 450) * (t ? 1 : 0);
  for (let r = 0; r < h; r++) {
    for (let c = 0; c < w; c++) {
      const X = (c - cx) * sx, Y = (r - cy) * sy + oy, a = X / 20, q = 1 - a * a; let n = 0, ch = " ";
      const up = q > 0 ? (-8.8 * Math.pow(q, .72) * open + (1 - open) * 3 + y * 1.1) : 1, lo = q > 0 ? 6.6 * Math.pow(q, .85) * (.45 + .55 * open) + y * .6 : 0;
      if (q > 0 && Y > up && Y < lo) {
        const dx = (X - x * FAR_X) / (1 - .22 * Math.abs(x)), dy = (Y - y * FAR_Y) / (1 - .18 * Math.abs(y)), d = Math.hypot(dx, dy), e = Math.min(Y - up, lo - Y);
        if (Math.hypot(dx + 2.3, dy + 2.5) < 1.25) { n = 1; ch = "@"; }
        else if (d < p) ch = d > p - .5 ? "." : " ";
        else if (d < 7.4) {
          n = 2; const g = Math.atan2(dy, dx), f = .5 + .25 * Math.sin(g * 19 + d * .9) + .2 * Math.sin(g * 7 - d * 1.7), z = d > 6.6 ? .95 : .25 + f * .6 + (d - p < .9 ? .2 : 0);
          ch = IRIS[Math.max(0, Math.min(8, z * (e < 1.2 ? 5 : 9) | 0))];
          if (mood.progress >= 0 && (g / Math.PI / 2 + 1.25) % 1 > mood.progress) { n = 0; ch = "."; }
        }
        else { n = 1; const z = (1 - Math.abs(a) * .75) * Math.min(1, e / 2.4) * (d < 8.3 ? .35 : 1); ch = RAMP[Math.max(1, Math.min(9, z * 9.5 + Math.sin(c * 7.3 + r * 3.1) | 0))]; }
      }
      else if (q > 0 && (Math.abs(Y - up) < .8 * lt || Math.abs(Y - lo) < (b ? .55 : .65) * lt)) { n = 1; ch = Y < up ? "#" : "="; }
      else if (b) { const z = Math.sin(X * .3 + 2 * Math.sin(Y * .8) + t / 4e3) * Math.sin(Y * 1.15 - X * .09 + t / 7e3) + .35 * Math.sin(c * 12.9 + r * 78.2); ch = z > .42 ? "-=+?*#%"[Math.min(6, (z - .42) * 9 | 0)] : " "; }
      if (ink && rnd() < ink * .22) { n = rnd() * 3 | 0; ch = IRIS[rnd() * 9 | 0]; }
      for (let i = 0; i < 3; i++) o[i] += i == n ? ch : " ";
    }
    for (let i = 0; i < 3; i++) o[i] += "\n";
  }
  o.forEach((s, i) => ly[i].textContent = s);
}
export function startEyes() {
  addEventListener("pointermove", e => lookAt(e.clientX, e.clientY), { passive: true });
  // The mouse left the page, or the finger left the screen: look around again
  document.documentElement.addEventListener("pointerleave", () => { if (!mouse) return; const e = eyes.find(e => e.on && e.big) || eyes[0]; [tx, ty] = aim(e); mouse = null; look = performance.now() + 1500; });
  document.addEventListener("visibilitychange", wake);
  wake(); redraw();
}
export const redraw = () => { if (!still.matches) return; if (mouse) for (const e of eyes) if (e.on) [e.x, e.y] = aim(e); open = 1; draw(0); };

/* ---- the start animation of the board ---- */
export function bootChar(x, y, pose) { // -> [character, tone]; tone: 0 lid, 1 white, 2 dark iris, 3 iris, 4 glint
  const s = pose.s, hw = 112 * s, hh = 50 * s * pose.open, ax = Math.abs(x);
  if (ax >= hw) return [" ", 0];
  if (ax >= hw - 8 && Math.abs(y) < 4) return [x < 0 ? "<" : ">", 0];
  const d = hh - hh * x * x / (hw * hw) - Math.abs(y);
  if (d < -4) return [" ", 0];
  if (d < 4) return [200 * hh * ax / (hw * hw) < 45 ? "=" : (x < 0) == (y < 0) ? "/" : "\\", 0];
  const rx = x - pose.x * s, ry = y - pose.y * s, ri = 42 * s, r2 = rx * rx + ry * ry;
  if (s < 4 && Math.abs(rx + 12 * s) <= 4 && Math.abs(ry + 12 * s) <= 4) return ["O", 4];
  if (r2 < (15 * s) ** 2) return [" ", 0];
  if (r2 < ri * ri) { const q = r2 * 8 / (ri * ri) | 0; return ["@@##%%**"[q], q >= 6 ? 2 : 3]; }
  return [d < 12 ? ":" : ".", 1];
}
const io = u => u * u * (3 - 2 * u), oq = u => 1 - (1 - u) ** 2;
// time, open, x, y, scale, easing towards this row
const LINE = [[0, 0, 0, 0, 1], [380, 1, 0, 0, 1, oq], [520, 1, 0, 0, 1], [620, 1, -38, 0, 1, io], [820, 1, -38, 0, 1], [920, 1, 38, -2, 1, io], [1120, 1, 38, -2, 1], [1220, 1, -28, -14, 1, io], [1420, 1, -28, -14, 1],
  [1530, 0, 26, 12, 1, io], [1650, 1, 26, 12, 1, oq], [1850, 1, 26, 12, 1], [1970, 1, 0, 0, 1, io], [2220, 1, 0, 0, 1], [2900, 1, 0, 0, 14, u => u ** 3]];
export const BOOT_MS = 2900;
export function bootPose(t) {
  let i = 1; while (i < LINE.length - 1 && t > LINE[i][0]) i++;
  const a = LINE[i - 1], b = LINE[i], u = Math.max(0, Math.min(1, (t - a[0]) / (b[0] - a[0]))), e = (b[5] || io)(u), m = k => a[k] + (b[k] - a[k]) * e;
  return { open: m(1), x: m(2), y: m(3), s: m(4) };
}
export function idlePose(t) {
  const g = k => k % 4 == 0 ? [0, 0] : [Math.sin(k * 12.9) * 38, Math.sin(k * 78.2) * 13], k = t / 2600 | 0, r = t % 2600, a = g(Math.max(0, k - 1)), b = g(k), e = io(Math.min(1, r / 160)), c = r - 2340;
  return { x: a[0] + (b[0] - a[0]) * e, y: a[1] + (b[1] - a[1]) * e, s: 1, open: k % 2 && c > 0 ? Math.abs(c - 130) / 130 : 1 };
}
