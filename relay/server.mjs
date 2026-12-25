/*
 * OverSeer relay for a computer or server of your own. Node 18 or newer, nothing to install:
 *
 *   node relay/server.mjs                         port 8787, for a home network or behind a proxy with HTTPS
 *   node relay/server.mjs --port 443 --cert fullchain.pem --key privkey.pem
 *
 * It passes messages between one board and one browser and serves the page. It cannot read the messages: board and
 * browser encrypt them with the key in the link, and the part of a link after # is never sent to a server.
 * It writes no log of rooms or addresses.
 */
import { createHash } from "node:crypto";
import { readFileSync } from "node:fs";
import http from "node:http";
import https from "node:https";
import { pathToFileURL } from "node:url";

export const LIMITS = { message: 8192, queue: 262144, rooms: 200, perAddress: 20, idle: 75000 };

/* One WebSocket, server side. Only what this relay needs: whole binary messages, ping, close. */
class Socket {
  constructor(sock, on) {
    this.sock = sock; this.on = on; this.buf = Buffer.alloc(0); this.open = true; this.peer = null; this.heard = Date.now();
    this.parts = []; this.partsLen = 0; this.partsOp = 0;
    sock.setNoDelay(true);
    sock.on("data", d => this.read(d));
    sock.on("error", () => this.gone());
    sock.on("end", () => this.gone()); /* Node would keep the other half open */
    sock.on("close", () => this.gone());
    sock.on("drain", () => { if (this.peer && this.peer.open) this.peer.sock.resume(); });
  }
  gone() { if (!this.open) return; this.open = false; this.sock.destroy(); this.on.close(); }
  frame(op, data) {
    if (!this.open) return true;
    const n = data.length;
    const head = n < 126 ? Buffer.from([0x80 | op, n]) : Buffer.from([0x80 | op, 126, n >> 8, n & 255]);
    const ok = this.sock.write(Buffer.concat([head, data]));
    if (this.sock.writableLength > LIMITS.queue) { this.close(1013); return true; }
    return ok;
  }
  text(t) { this.frame(1, Buffer.from(t)); }
  /* Not faster than the other side takes it */
  pass(to, data) { if (!to.frame(2, data)) this.sock.pause(); }
  close(code) {
    if (!this.open) return;
    this.frame(8, Buffer.from([code >> 8, code & 255]));
    this.open = false; this.sock.end(); setTimeout(() => this.sock.destroy(), 2000).unref();
    this.on.close();
  }
  read(d) {
    this.heard = Date.now();
    this.buf = this.buf.length ? Buffer.concat([this.buf, d]) : d;
    while (this.open) {
      const b = this.buf;
      if (b.length < 2) return;
      const fin = b[0] & 0x80, op = b[0] & 15;
      let n = b[1] & 127, at = 2;
      if ((b[0] & 0x70) || !(b[1] & 0x80) || n === 127) return this.close(1002);
      if (n === 126) { if (b.length < 4) return; n = b.readUInt16BE(2); at = 4; }
      if (n > LIMITS.message || (op >= 8 && (n > 125 || !fin))) return this.close(1009);
      if (b.length < at + 4 + n) return;
      const mask = b.subarray(at, at + 4), data = Buffer.from(b.subarray(at + 4, at + 4 + n));
      for (let i = 0; i < n; i++) data[i] ^= mask[i & 3];
      this.buf = b.subarray(at + 4 + n);
      if (op === 8) return this.close(1000);
      if (op === 9) this.frame(10, data);
      else if (op === 0 || op === 1 || op === 2) {
        if ((op === 0) !== (this.partsOp !== 0)) return this.close(1002);
        if (op) this.partsOp = op;
        this.parts.push(data); this.partsLen += n;
        if (this.partsLen > LIMITS.message || this.parts.length > 64) return this.close(1009);
        if (!fin) continue;
        const all = this.parts.length === 1 ? data : Buffer.concat(this.parts), kind = this.partsOp;
        this.parts = []; this.partsLen = 0; this.partsOp = 0;
        if (kind === 2) this.on.message(all);
      } else if (op !== 10) return this.close(1002);
    }
  }
}

export function relay({ page = "", csp = "default-src 'none'", tls = null } = {}) {
  const rooms = new Map(), perAddress = new Map();
  const heads = { "Content-Type": "text/html; charset=utf-8", "Content-Security-Policy": csp, "Cache-Control": "no-cache",
    "X-Content-Type-Options": "nosniff", "Referrer-Policy": "no-referrer", "X-Frame-Options": "DENY" };
  const answer = (req, res) => {
    const u = req.url.split("?")[0];
    if ((req.method === "GET" || req.method === "HEAD") && u === "/" && page) { res.writeHead(200, heads); res.end(page); }
    else { res.writeHead(u === "/health" ? 200 : 404, { "Content-Type": "text/plain" }); res.end(u === "/health" ? "ok" : "Not found"); }
  };
  const server = tls ? https.createServer(tls, answer) : http.createServer(answer);
  server.on("upgrade", (req, sock, head) => {
    const m = /^\/v1\/(board|page)\/([0-9a-f]{32})$/.exec(req.url), key = req.headers["sec-websocket-key"];
    const refuse = t => { sock.on("error", () => {}); sock.end(`HTTP/1.1 ${t}\r\nConnection: close\r\nContent-Length: 0\r\n\r\n`); };
    if (!m || !key || !/^websocket$/i.test(req.headers.upgrade || "")) return refuse("404 Not Found");
    const [, side, id] = m, from = sock.remoteAddress || "";
    if ((perAddress.get(from) || 0) >= LIMITS.perAddress && !/^(::ffff:)?127\.|^::1$/.test(from)) return refuse("429 Too Many Requests");
    if (!rooms.has(id) && rooms.size >= LIMITS.rooms) return refuse("503 Service Unavailable");
    sock.setTimeout(0);
    sock.write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " +
      createHash("sha1").update(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11").digest("base64") + "\r\n\r\n");
    perAddress.set(from, (perAddress.get(from) || 0) + 1);
    const room = rooms.get(id) || { board: null, page: null };
    rooms.set(id, room);
    const other = side === "board" ? "page" : "board";
    const me = new Socket(sock, {
      message: d => {
        const o = room[other];
        if (side === "board" && !me.ready) { me.ready = true; if (o) o.text("board"); if (d.length === 1) return; }
        if (o && o.open) me.pass(o, d);
      },
      close: () => {
        const left = (perAddress.get(from) || 1) - 1;
        if (left > 0) perAddress.set(from, left); else perAddress.delete(from);
        if (room[side] !== me) return;
        room[side] = null;
        const o = room[other];
        if (o) { o.peer = null; o.sock.resume(); if (side === "board") o.text("none"); }
        else if (rooms.get(id) === room) rooms.delete(id);
      } });
    const old = room[side];
    room[side] = me;
    if (old) old.close(4001); /* The newest one wins: the old one is often only a broken connection */
    rooms.set(id, room);
    const o = room[other];
    if (o) { me.peer = o; o.peer = me; }
    if (side === "page") me.text(o && o.ready ? "board" : "none"); /* A new board says first that it is ready */
    if (head.length) me.read(head);
  });
  /* The board pings every 25 seconds. A browser answers pings by itself. */
  const timer = setInterval(() => {
    for (const r of rooms.values()) for (const s of [r.board, r.page]) if (s) {
      if (Date.now() - s.heard > LIMITS.idle) s.gone(); else s.frame(9, Buffer.alloc(0));
    }
  }, 25000);
  timer.unref();
  server.on("close", () => clearInterval(timer));
  server.headersTimeout = 10000; server.requestTimeout = 15000;
  server.rooms = rooms;
  return server;
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  const arg = n => { const i = process.argv.indexOf("--" + n); return i > 0 ? process.argv[i + 1] : ""; };
  const page = readFileSync(new URL("page.html", import.meta.url), "utf8");
  const csp = /http-equiv="Content-Security-Policy" content="([^"]+)"/.exec(page)[1] + ";frame-ancestors 'none'";
  const tls = arg("cert") ? { cert: readFileSync(arg("cert")), key: readFileSync(arg("key")) } : null;
  const port = +arg("port") || 8787;
  relay({ page, csp, tls }).listen(port, arg("host") || undefined, () => console.log(`Relay at port ${port}, ${tls ? "HTTPS" : "without HTTPS"}`));
}
