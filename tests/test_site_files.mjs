// The files over USB of the web installer (site/files.js) against a pretend board that loses and breaks packets.
import assert from "node:assert";
import { badName, crc, Files, join, pack, Unpack } from "../site/files.js";

const te = new TextEncoder(), td = new TextDecoder();
assert.equal(crc(te.encode("123456789")), 0xCBF43926);
{ const u = new Unpack(), all = join("I (3) log \xA5", pack(65, 1, te.encode("abc")), "noise", pack(66, 2)); for (let step = 1; step < 9; step++) { const got = []; for (let i = 0; i < all.length; i += step) got.push(...u.add(all.slice(i, i + step))); assert.deepEqual(got.map(p => [p.type, p.number, td.decode(p.data)]), [[65, 1, "abc"], [66, 2, ""]]); } }
for (const [n, ok] of [["a.bin", 1], ["", 0], ["..", 0], ["a/b", 0], ["a:b", 0], ["a.", 0], ["ü x.html", 1], ["x".repeat(91), 0]]) assert.equal(!badName(n), !!ok, n);

/** `lose`: every so many packets of the board one is damaged, and every so many of the computer one is not heard */
class Board {
  constructor({ lose = 0, ask = 0, screen = true, speeds = [115200, 921600] } = {}) { Object.assign(this, { lose, ask, screen, speeds, on: false, files: new Map([["/sdcard/a.txt", te.encode("hello")]]), dirs: new Set(["/sdcard", "/sdcard/firmware"]), n: 0, speed: 115200, done: [] }); }
  async open({ baudRate }) {
    this.baud = baudRate; this.un = new Unpack(); let out; this.readable = new ReadableStream({ start: c => { out = c; } }); this.out = out;
    this.writable = new WritableStream({ write: d => this.hear(d) });
  }
  async close() {}
  say(d) { if (this.baud == this.speed) for (let i = 0; i < d.length; i += 700) this.out.enqueue(d.slice(i, i + 700)); }
  hear(d) {
    if (this.baud != this.speed || !this.speeds.includes(this.baud)) { clearTimeout(this.t); this.t = setTimeout(() => { this.speed = 115200; }, 3000); return; }
    if (!this.on) { if (td.decode(d).includes("files\n")) { this.on = true; this.say(te.encode("I (1) boot\r\n@ok files\r\n")); } return; }
    for (const p of this.un.add(d)) {
      if (this.lose && ++this.n % this.lose == 0) { this.say(pack(0xFF, 0)); continue; }
      if (p.number !== this.last) { this.answer = this.obey(String.fromCharCode(p.type), p); this.last = p.number; }
      const a = this.answer.slice(); if (this.lose && this.n % this.lose == 3) a[7] ^= 1;
      this.say(join("I (9) log\r\n", a));
      if (p.type == 83) this.speed = new DataView(p.data.buffer).getUint32(0, true);
      if (p.type == 81) this.on = false;
    }
  }
  obey(w, p) {
    this.done.push(w); const v = new DataView(p.data.buffer), a = (how, ...c) => pack(p.type | 128, p.number, join(Uint8Array.of(how), ...c)), no = t => a(1, t), text = n => td.decode(p.data.subarray(n)), le = x => Uint8Array.of(x, x >> 8, x >> 16, x >> 24);
    if (w == "H") return this.ask-- > 0 ? a(2) : a(0, "2.6.0\nboard\n1000\n900\n1");
    if (w == "L") { const d = text(2) + "/", l = [...[...this.dirs].filter(x => x.startsWith(d) && !x.slice(d.length).includes("/")).map(x => [1, 0, x]), ...[...this.files].filter(([x]) => x.startsWith(d) && !x.slice(d.length).includes("/")).map(([x, b]) => [0, b.length, x])]; return a(0, le(l.length), ...l.slice(v.getUint16(0, true)).slice(0, 16).flatMap(([k, s, x]) => [Uint8Array.of(k), le(s), x.slice(d.length) + "\0"])); }
    if (w == "G") { const f = this.files.get(text(4)); if (!f) return no("This file cannot be read"); const at = v.getUint32(0, true); return a(0, le(f.length), f.subarray(at, at + 2043)); }
    if (w == "P") { const n = text(5); if (p.data[4] && this.files.has(n)) return no("This name is there already"); this.put = { n, size: v.getUint32(0, true), b: [] , at: 0 }; return a(0); }
    if (w == "D") { assert.equal(v.getUint32(0, true), this.put.at); this.put.b.push(p.data.slice(4)); this.put.at += p.data.length - 4; return a(0); }
    if (w == "E") { const b = join(...this.put.b); if (b.length != this.put.size || crc(b) != v.getUint32(0, true)) return no("The upload was cut off"); this.files.set(this.put.n, b); return a(0); }
    if (w == "X") { this.files.delete(text(0)); this.left = 2; return a(0); }
    if (w == "J") return this.left-- > 0 ? a(0, Uint8Array.of(1, 50, 0)) : a(0, Uint8Array.of(0, 100, 0));
    if (w == "M") { this.dirs.add(text(0)); return a(0); }
    if (w == "R") { const [x, y] = text(0).split("\0"); this.files.set(y, this.files.get(x)); this.files.delete(x); return a(0); }
    return "SQA".includes(w) ? a(0) : no("Unknown");
  }
}

async function session(o, name) {
  const b = new Board(o), f = new Files(b); let asked = 0;
  assert.equal((await f.start({ asked: () => asked++ })).version, "2.6.0"); assert.equal(asked, o.ask ? 1 : 0);
  const quick = await f.faster(921600); if (!o.lose) assert.equal(quick, !o.speeds, name); // A bad cable may stay slow
  const big = crypto.getRandomValues(new Uint8Array(60001)); let last = 0;
  await f.write("/sdcard/firmware/big.bin", new Blob([big]), { progress: p => { assert(p >= last); last = p; } }); assert.equal(last, 1);
  assert.deepEqual(new Uint8Array(await (await f.read("/sdcard/firmware/big.bin")).arrayBuffer()), big);
  await f.write("/sdcard/empty.txt", new Blob([])); assert.equal((await f.read("/sdcard/empty.txt")).size, 0);
  await assert.rejects(f.write("/sdcard/a.txt", new Blob(["x"]), { onlyNew: true }), /there already/);
  await assert.rejects(f.write("/sdcard/z.bin", new Blob([big]), { stopped: () => true }), /Stopped/); assert(!b.files.has("/sdcard/z.bin"));
  for (let i = 0; i < 40; i++) b.files.set(`/sdcard/many-${i}.bin`, big.subarray(0, i));
  const l = await f.list("/sdcard"); assert.equal(l.length, 43); assert.deepEqual(l[0], { dir: true, size: 0, name: "firmware" }); assert.equal(new Set(l.map(x => x.name)).size, 43);
  await f.rename("/sdcard/a.txt", "/sdcard/ü.txt"); assert(b.files.has("/sdcard/ü.txt")); await f.remove("/sdcard/ü.txt"); assert(!b.files.has("/sdcard/ü.txt")); await f.mkdir("/sdcard/new");
  assert.equal(b.done.filter(x => x == "R").length, 1); assert.equal(b.done.filter(x => x == "M").length, 1); // Nothing was done twice
  await f.stop(); assert(!b.on);
}
await Promise.all([session({}, "good"), session({ lose: 7, ask: 2 }, "bad cable"), session({ speeds: [115200] }, "slow cable")]);
const quickly = performance.now(); assert(quickly < 45000);
// The page was loaded again while a session runs, slow or fast
{ const b = new Board(), f = new Files(b); await f.start(); assert(await f.faster(921600)); await f.shut(); const g = new Files(b); assert.equal((await g.start()).board, "board"); assert.equal(g.speed, 921600); assert(await g.faster(921600)); await g.stop(); }
{ const b = new Board(), f = new Files(b); await f.start(); await f.shut(); const g = new Files(b); assert.equal((await g.start()).board, "board"); await g.shut(); }
console.log("ALL SITE FILES TESTS PASSED!");
