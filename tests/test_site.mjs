// The rules of the web installer that protect a board. Run: node tests/test_site.mjs
import assert from "node:assert";
import crypto from "node:crypto";
import fs from "node:fs";
import { ESPLoader, Transport } from "../site/vendor/esptool-0.7.1.js";
import { Board, layoutOf, md5, parseTable, refuse, refuseBackup } from "../site/flash.js";
import { BOARDS, BUILDS, FEATURES, HEADLESS } from "../site/data.js";

for (const n of [0, 1, 55, 56, 63, 64, 65, 1000, 70000]) {
  const d = crypto.randomBytes(n);
  assert.equal(md5(new Uint8Array(d)), crypto.createHash("md5").update(d).digest("hex"), `md5 of ${n} bytes`);
}

const table = rows => { const b = new Uint8Array(0xc00).fill(255), v = new DataView(b.buffer); rows.forEach(([name, offset, size], i) => { b.fill(0, i * 32, i * 32 + 32); b[i * 32] = 0xaa; b[i * 32 + 1] = 0x50; v.setUint32(i * 32 + 4, offset, true); v.setUint32(i * 32 + 8, size, true); b.set(new TextEncoder().encode(name), i * 32 + 12); }); return parseTable(b); };
assert.equal(layoutOf(table([["seernvs", 0x9000, 0x4000], ["ota_0", 0x10000, 0x150000], ["ota_1", 0x170000, 0x100000], ["spiffs", 0x270000, 0x100000], ["seerfs", 0x160000, 0x10000]])), "home");
assert.equal(layoutOf(table([["ota_0", 0x10000, 0x300000], ["seerfs", 0x3e0000, 0x10000], ["ota_1", 0x3f0000, 0x10000]])), "wide");
assert.equal(layoutOf(table([["ota_0", 0x10000, 0x160000], ["ota_1", 0x170000, 0x260000], ["storage", 0x3d0000, 0x20000]])), "other");
assert.equal(layoutOf(table([])), "other");

const want = { chip: "ESP32", flashMB: 4 }, good = { chip: "ESP32", flashMB: 4, layout: "home", installed: "2.4.0" };
assert.equal(refuse(good, want, true), "");
assert.equal(refuse({ ...good, layout: "other", installed: "" }, want, false), "");
for (const bad of [{ chip: "ESP32-S3" }, { flashMB: 2 }, { flashMB: 0 }]) assert.match(refuse({ ...good, ...bad }, want, false), /Nothing was changed/);
for (const bad of [{ layout: "wide" }, { layout: "other" }, { installed: "" }]) assert.match(refuse({ ...good, ...bad }, want, true), /Nothing was changed/);

const copy = new Uint8Array(4 << 20); assert.match(refuseBackup(good, copy), /not a copy/);
copy[0x1000] = 0xe9; assert.equal(refuseBackup(good, copy), "");
assert.match(refuseBackup(good, copy.subarray(4)), /Nothing was changed/);

// A board that loses bytes: the copy must still be right. The port below answers like the helper program of esptool.
function badPort(flash, lose) {
  const slip = d => [0xc0, ...[...d].flatMap(b => b == 0xc0 ? [0xdb, 0xdc] : b == 0xdb ? [0xdb, 0xdd] : [b]), 0xc0];
  let out, inp = [], esc = false, job = null, sent = 0;
  const say = d => { const b = slip(d); if (d.length > 1000 && lose()) b.splice(500, 7); out.enqueue(Uint8Array.from(b)); };
  const sum = d => crypto.createHash("md5").update(d).digest();
  const more = () => { while (sent < job.size && sent - job.acked < 1024) { const n = Math.min(4096, job.size - sent); say(flash.subarray(job.at + sent, job.at + sent + n)); sent += n; } };
  const end = () => { say(sum(flash.subarray(job.at, job.at + job.size))); job = null; };
  const packet = p => {
    if (job) { if (p.length != 4) return end(); job.acked = Buffer.from(p).readUInt32LE(0); if (job.acked >= job.size) return end(); return more(); }
    if (p.length < 16) return;
    const b = Buffer.from(p), op = b[1], at = b.readUInt32LE(8), size = b.readUInt32LE(12), extra = op == 0x13 ? sum(flash.subarray(at, at + size)) : [];
    say([1, op, extra.length + 2, 0, 0, 0, 0, 0, ...extra, 0, 0]);
    if (op == 0xd2) { job = { at, size, acked: 0 }; sent = 0; more(); }
  };
  return {
    readable: new ReadableStream({ start(c) { out = c; } }), getInfo: () => ({}), async setSignals() {}, async close() {},
    writable: new WritableStream({ write(d) { for (const b of d) { if (b == 0xc0) { if (inp.length) { const p = inp; inp = []; packet(p); } } else if (esc) { inp.push(b == 0xdc ? 0xc0 : 0xdb); esc = false; } else if (b == 0xdb) esc = true; else inp.push(b); } } }),
  };
}
async function copyWith(lose) {
  const flash = crypto.randomBytes(0x30000), port = badPort(flash, lose), b = new Board(port, 460800, () => {}), quiet = { clean() {}, writeLine() {}, write() {} };
  let slower = 0; b.slower = async () => { slower++; b.faults = 0; return slower < 3; };
  b.transport = new Transport(port, false); b.faults = 0; b.loader = new ESPLoader({ transport: b.transport, baudrate: 460800, terminal: quiet });
  b.loader.IS_STUB = true; b.loader.FLASH_READ_TIMEOUT = 150; b.transport.readLoop();
  return { same: Buffer.from(await b.read(0, flash.length)).equals(flash), slower };
}
let blocks = 0;
assert.deepEqual(await copyWith(() => false), { same: true, slower: 0 });
assert.deepEqual(await copyWith(() => ++blocks == 7), { same: true, slower: 0 });
blocks = 0; { const r = await copyWith(() => ++blocks % 9 == 0); assert.ok(r.same && r.slower > 0); }
await assert.rejects(copyWith(() => true), /serial|damaged/i);

// Every build of the site exists, every board of the site is known to the firmware, and every feature leads to a document of the site.
const ini = fs.readFileSync(new URL("../platformio.ini", import.meta.url), "utf8"), py = fs.readFileSync(new URL("../scripts/build_site.py", import.meta.url), "utf8");
for (const [chip, env] of [...Object.entries(BUILDS), ...Object.entries(HEADLESS)]) assert.ok(ini.includes(`[env:${env}]`) && py.includes(`("${env}", "${chip}"`), env);
const known = fs.readFileSync(new URL("../hardware/boards.c", import.meta.url), "utf8").match(/\.id = "/g).length;
assert.equal(BOARDS.length, known);
const slug = s => s.toLowerCase().replace(/[^\w\- ]/g, "").replace(/ /g, "-");
for (const f of FEATURES) {
  const [file, anchor] = f.doc.split("#"), path = py.match(new RegExp(`"((?:docs/)?${file.replace(".", "\\.")})"`))?.[1];
  assert.ok(path, `${f.t}: ${file} is not on the site`);
  const heads = fs.readFileSync(new URL("../" + path, import.meta.url), "utf8").split("\n").filter(l => /^#+ /.test(l)).map(l => slug(l.replace(/^#+ /, "").trim()));
  if (anchor) assert.ok(heads.includes(anchor), `${f.t}: ${f.doc}`);
}
console.log("site: all good");
process.exit(0); // The ports above stay open
