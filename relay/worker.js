/*
 * The same relay as server.mjs for Cloudflare Workers, see relay/README.md. One Durable Object for each room.
 * It hibernates while nobody talks, and it cannot read what it passes on.
 */
import page from "./page.html";

const csp = /http-equiv="Content-Security-Policy" content="([^"]+)"/.exec(page)[1] + ";frame-ancestors 'none'";
const HEADS = { "Content-Type": "text/html; charset=utf-8", "Content-Security-Policy": csp, "Cache-Control": "no-cache",
  "X-Content-Type-Options": "nosniff", "Referrer-Policy": "no-referrer", "X-Frame-Options": "DENY" };

export default {
  async fetch(req, env) {
    const u = new URL(req.url), m = /^\/v1\/(board|page)\/([0-9a-f]{32})$/.exec(u.pathname);
    if (m && (req.headers.get("Upgrade") || "").toLowerCase() === "websocket") return env.ROOM.get(env.ROOM.idFromName(m[2])).fetch(req);
    if (u.pathname === "/" && (req.method === "GET" || req.method === "HEAD")) return new Response(page, { headers: HEADS });
    return new Response("Not found", { status: 404 });
  },
};

export class Room {
  constructor(state) { this.state = state; }
  one(side) { return this.state.getWebSockets(side).find(w => w.readyState === 1); }
  async fetch(req) {
    const side = new URL(req.url).pathname.split("/")[2], other = side === "board" ? "page" : "board";
    for (const w of this.state.getWebSockets(side)) { w.serializeAttachment({ side, old: true }); try { w.close(4001); } catch (e) { /* Closed already */ } }
    const [client, server] = Object.values(new WebSocketPair());
    this.state.acceptWebSocket(server, [side]);
    server.serializeAttachment({ side });
    const o = this.one(other);
    if (side === "page") server.send(o && o.deserializeAttachment().ready ? "board" : "none"); /* A new board says first that it is ready */
    return new Response(null, { status: 101, webSocket: client });
  }
  webSocketMessage(ws, data) {
    const me = ws.deserializeAttachment();
    if (me.old || typeof data === "string") return;
    if (data.byteLength > 8192) return ws.close(1009);
    const o = this.one(me.side === "board" ? "page" : "board");
    if (me.side === "board" && !me.ready) {
      ws.serializeAttachment({ side: "board", ready: true });
      if (o) o.send("board");
      if (data.byteLength === 1) return;
    }
    if (o) o.send(data);
  }
  webSocketClose(ws) { this.left(ws); }
  webSocketError(ws) { this.left(ws); }
  left(ws) {
    const me = ws.deserializeAttachment();
    if (me.old || me.side !== "board") return;
    const o = this.one("page");
    if (o) o.send("none");
  }
}
