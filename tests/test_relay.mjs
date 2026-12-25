/* Tests relay/server.mjs and relay/page.js against a board made of Node's own crypto. Run: node tests/test_relay.mjs */
import assert from "node:assert";
import crypto from "node:crypto";
import http from "node:http";
import net from "node:net";
import { createRequire } from "node:module";
import { relay, LIMITS } from "../relay/server.mjs";
if (typeof WebSocket === "undefined") { console.log("relay: skipped, this Node has no WebSocket (22 or newer has one)"); process.exit(0); }
const RELAY = createRequire(import.meta.url)("../relay/page.js");
const listen = s => new Promise(r => s.listen(0, "127.0.0.1", () => r(s.address().port)));
const wait = ms => new Promise(r => setTimeout(r, ms));
const until = async (f, what) => { for (let i = 0; i < 500; i++) { if (f()) return; await wait(10); } assert.fail("Never happened: " + what); };

/* The web server in the board */
const seen = [];
const web = http.createServer((q, s) => {
  const parts = [];
  q.on("data", d => parts.push(d)).on("end", () => {
    const body = Buffer.concat(parts);
    seen.push({ m: q.method, u: q.url, h: q.headers, n: body.length, sum: crypto.createHash("sha256").update(body).digest("hex") });
    if (q.url === "/none") return s.writeHead(204).end();
    if (q.url === "/chunks") { s.write("one,"); setTimeout(() => { s.write("two,"); s.end("x".repeat(20000)); }, 20); return; }
    if (q.url === "/refuse") { s.writeHead(401, { "Content-Length": 11 }); return s.end('{"ok":false}'.slice(0, 11)); }
    if (q.url === "/break") { s.writeHead(200, { "Content-Length": 100 }); s.write("part"); return setTimeout(() => s.destroy(), 20); }
    if (q.url === "/slow") return setTimeout(() => s.end("late"), 400);
    const t = JSON.stringify({ ok: true, n: body.length });
    s.writeHead(200, { "Content-Length": t.length, "Content-Type": "application/json" }); s.end(t);
  });
});
const webPort = await listen(web);

/* The same steps as firmware/core/network_manager/relay.c */
function board(port, secret) {
  const mac = (w, a, b) => { const m = Buffer.alloc(40); m.write(w); if (a) a.copy(m, 8); if (b) b.copy(m, 24); return crypto.createHmac("sha256", secret).update(m).digest(); };
  const ws = new WebSocket(`ws://127.0.0.1:${port}/v1/board/${mac("room").subarray(0, 16).toString("hex")}`);
  const me = { ws, visits: 0, bad: 0, sent: [], twist: null, code: 0 };
  let tx, rx, tn = 0, rn = 0, id = 0, sock = null, took = 0;
  ws.binaryType = "arraybuffer";
  const iv = n => { const b = Buffer.alloc(12); b.writeUInt32LE(n); return b; };
  const put = (k, i, d = Buffer.alloc(0)) => {
    const c = crypto.createCipheriv("aes-256-gcm", tx, iv(tn++));
    let o = Buffer.concat([c.update(Buffer.concat([Buffer.from([k.charCodeAt(0), i]), d])), c.final(), c.getAuthTag()]);
    if (me.twist) { o = me.twist(o); me.twist = null; }
    ws.send(o);
  };
  ws.onopen = () => ws.send(Buffer.from("R")); me.forget = () => { rx = null; };
  ws.onclose = e => { me.code = e.code; if (sock) sock.destroy(); };
  ws.onmessage = e => {
    const d = Buffer.from(e.data);
    assert(d.length <= 4096 + 18, "a message is larger than the buffer of the board");
    if (d.length === 17 && d[0] === 72) {
      const a = d.subarray(1), b = crypto.randomBytes(16);
      rx = mac("page", a, b); tx = mac("board", a, b); tn = rn = took = id = 0; me.visits++;
      return ws.send(Buffer.concat([Buffer.from("H"), b, mac("reply", a, b).subarray(0, 16)]));
    }
    if (!rx) return ws.send(Buffer.from("X"));
    let p;
    try { const c = crypto.createDecipheriv("aes-256-gcm", rx, iv(rn++)); c.setAuthTag(d.subarray(-16)); p = Buffer.concat([c.update(d.subarray(0, -16)), c.final()]); }
    catch { me.bad++; rx = null; return ws.send(Buffer.from("X")); }
    if (p[1] !== id) {
      id = p[1]; const n = id;
      if (sock) sock.destroy();
      const s = sock = net.connect(webPort, "127.0.0.1");
      s.on("data", x => { for (let i = 0; i < x.length; i += 4096) if (id === n) put("D", n, x.subarray(i, i + 4096)); });
      s.on("close", () => { if (id === n && sock === s && rx) put("E", n); }); s.on("error", () => {});
    }
    sock.write(p.subarray(2)); took += p.length;
    while (took >= 8192) { took -= 8192; put("K", id); }
  };
  return me;
}

const server = relay({ page: "<p>page</p>" }), port = await listen(server);
const secret = crypto.randomBytes(32), link = s => `http://127.0.0.1:${port}/#k=${s.toString("base64url")}`;
let state = "";
const tell = t => { state = t; };

/* Links */
assert(!RELAY.parse("") && !RELAY.parse("http://x/#k=short") && !RELAY.parse("k=" + "A".repeat(43)) && !RELAY.parse("javascript:alert(1)//#k=" + "A".repeat(43)));
assert.equal(RELAY.parse("https://r.example.org:8443/#k=" + "A".repeat(43)).at, "wss://r.example.org:8443");
assert.equal(RELAY.parse("r.example.org/#k=" + "A".repeat(43)).at, "wss://r.example.org");
assert.equal(await RELAY.connect("nonsense", tell), false);

/* The page is there first, then the board */
assert.equal(await RELAY.connect(link(secret), tell), true);
await until(() => /not connected/.test(state), "the page hears that there is no board");
let b = board(port, secret);
await until(() => state === "", "the page is connected");
const early = seen.length;
let r = await RELAY.fetch("/api/a", { headers: { "X-RLP-Token": "abc\r\nX-Bad: 1" } });
assert.deepEqual([r.status, await r.json(), seen[early].h["x-rlp-token"], seen[early].h["x-bad"]], [200, { ok: true, n: 0 }, "abcX-Bad: 1", undefined]);
r = await RELAY.fetch("/api/b", { method: "POST", body: '{"a":"\u00e9"}', headers: {} });
assert.equal((await r.json()).n, 10);
r = await RELAY.fetch("/api/empty", { method: "POST" }); assert.equal(seen.at(-1).h["content-length"], "0");
assert.equal((await RELAY.fetch("/none")).status, 204);
assert.equal((await (await RELAY.fetch("/chunks")).text()).length, 20008);
assert.equal((await RELAY.fetch("/refuse")).status, 401);
await assert.rejects(RELAY.fetch("/break"));

/* A file, with progress */
const file = crypto.randomBytes(700001); let most = 0;
const up = await new Promise(done => {
  const x = new RELAY.XHR(); x.open("POST", "/api/upload"); x.setRequestHeader("X-Name", "a.bin");
  x.upload.onprogress = e => { assert(e.loaded >= 0 && e.total === file.length); most = Math.max(most, e.loaded); };
  x.onload = () => done(x); x.onerror = () => done(null); x.send(new Blob([file]));
});
assert(up && up.status === 200 && JSON.parse(up.responseText).n === file.length && most > file.length / 2);
assert.equal(seen.at(-1).sum, crypto.createHash("sha256").update(file).digest("hex"));

/* Stopped by the page, and the next one still works */
await assert.rejects(RELAY.fetch("/slow", { signal: AbortSignal.timeout(100) }));
assert.equal(await (await RELAY.fetch("/slow")).text(), "late");

/* Somebody in between changes a byte: the page starts a new visit instead of believing it */
let visits = b.visits;
b.twist = o => { o[3] ^= 1; return o; };
assert.equal((await RELAY.fetch("/api/twist", { signal: AbortSignal.timeout(3000) })).status, 200);
await until(() => b.visits > visits && state === "", "a new visit after a changed message");
assert.equal((await RELAY.fetch("/api/again")).status, 200);

/* The board has forgotten the visit: a question is asked again by itself, an order is not */
b.forget(); assert.equal((await RELAY.fetch("/api/forgot", { signal: AbortSignal.timeout(3000) })).status, 200);
b.forget(); const orders = seen.length;
await assert.rejects(RELAY.fetch("/api/order", { method: "POST", body: "{}", headers: {}, signal: AbortSignal.timeout(3000) }));
assert.equal(seen.length, orders); assert.equal((await RELAY.fetch("/api/next")).status, 200);

/* The board starts again: the newest one wins, and the page finds it by itself */
const old = b; b = board(port, secret);
await until(() => old.code === 4001 && b.visits && state === "", "the new board has replaced the old one");
assert.equal((await RELAY.fetch("/api/new")).status, 200);
b.ws.close();
await until(() => /not connected/.test(state), "the page hears that the board left");

/* A board with another key is in another room. One room, wrong key: no request gets through. */
const n0 = seen.length, other = board(port, crypto.randomBytes(32));
await until(() => other.ws.readyState === 1, "the other board is there");
await wait(100); assert.equal(other.visits, 0);
other.ws.close(); RELAY.stop();
await assert.rejects(RELAY.fetch("/api/x", { signal: AbortSignal.timeout(100) }));
assert.equal(seen.length, n0);

/* The relay itself: only the page and rooms, and large or broken messages end the connection */
const get = p => fetch(`http://127.0.0.1:${port}${p}`);
assert.deepEqual([(await get("/")).status, (await get("/server.mjs")).status, (await get("/health")).status], [200, 404, 200]);
const code = p => new Promise(done => { const s = net.connect(port, "127.0.0.1", () => s.write(`GET ${p} HTTP/1.1\r\nHost: x\r\nConnection: Upgrade\r\nUpgrade: websocket\r\nSec-WebSocket-Key: AAAAAAAAAAAAAAAAAAAAAA==\r\n\r\n`)); s.on("data", d => { done(+d.toString().split(" ")[1]); s.destroy(); }); });
assert.equal(await code("/v1/board/short"), 404); assert.equal(await code("/v1/other/" + "0".repeat(32)), 404); assert.equal(await code("/v1/page/" + "0".repeat(32)), 101);
const big = new WebSocket(`ws://127.0.0.1:${port}/v1/page/${"1".repeat(32)}`); let bigCode = 0;
big.onopen = () => big.send(new Uint8Array(LIMITS.message + 1)); big.onclose = e => { bigCode = e.code; };
await until(() => bigCode === 1009, "a message that is too large");
const keep = LIMITS.rooms; await until(() => server.rooms.size === 0, "empty rooms are forgotten");
LIMITS.rooms = 0; assert.equal(await code("/v1/page/" + "0".repeat(32)), 503); LIMITS.rooms = keep;
console.log("relay: all tests passed");
process.exit(0);
