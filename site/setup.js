// First setup of a board without a screen, over the USB cable. The other end is firmware/headless/console.c. No page elements in here.
const wait = ms => new Promise(r => setTimeout(r, ms));

/** The lines that start with @ as an object. More than one line with the same name becomes a list in `all`. */
export function readAnswer(lines) {
  const out = { ok: null, msg: "", all: [] };
  for (const l of lines) {
    const m = /^@(\S+) ?(.*)$/.exec(l); if (!m) continue;
    if (m[1] == "ok" || m[1] == "no") { out.ok = m[1] == "ok"; out.msg = m[2].trim(); break; }
    out.all.push([m[1], m[2]]); out[m[1]] ??= m[2];
  }
  return out;
}

/** The networks of `scan`, the strongest first, each name once. */
export function networks(answer) {
  const seen = new Map();
  for (const [k, v] of answer.all) {
    const m = k == "net" && /^(-?\d+) (open|lock) (.+)$/.exec(v);
    if (m && !(seen.get(m[3])?.rssi >= +m[1])) seen.set(m[3], { rssi: +m[1], open: m[2] == "open", name: m[3] });
  }
  return [...seen.values()].sort((a, b) => b.rssi - a.rssi);
}

/** What is wrong with this input? "" if nothing. The board checks it again. */
export function badInput(name, password, pin) {
  const n = new TextEncoder().encode(name).length, p = new TextEncoder().encode(password).length;
  if (!n || n > 32 || /[\x00-\x1f\x7f]/.test(name)) return "The name of the network has 1 to 32 characters.";
  if (/[\x00-\x1f\x7f]/.test(password) || p && (p < 8 || p > 63)) return "The Wi-Fi password has 8 to 63 characters, or none.";
  return pin && !/^\d{6,12}$/.test(pin) ? "The PIN has 6 to 12 digits." : "";
}

export class Console {
  constructor(port, log) { this.port = port; this.log = log; this.lines = []; this.rest = ""; }

  async open() {
    await this.port.open({ baudRate: 115200, bufferSize: 4096 });
    this.reader = this.port.readable.getReader(); this.writer = this.port.writable.getWriter();
    const dec = new TextDecoder();
    this.reading = (async () => {
      try {
        for (;;) {
          const { value, done } = await this.reader.read(); if (done) break;
          const l = (this.rest + dec.decode(value, { stream: true })).replace(/\x1b\[[\d;]*m/g, "").split(/\r?\n/); this.rest = l.pop();
          for (const s of l) { this.lines.push(s); if (!/^@(pin|hotspot_password) /.test(s)) this.log(s); }
        }
      } catch (e) { this.gone = e; }
    })();
  }

  async close() {
    try { await this.reader?.cancel(); await this.reading; this.reader?.releaseLock(); this.writer?.releaseLock(); await this.port.close(); } catch { /* the cable is out */ }
  }

  send(line) { return this.writer.write(new TextEncoder().encode(line + "\n")); }

  async until(test, ms) {
    for (const end = performance.now() + ms; performance.now() < end; await wait(30)) {
      if (this.gone) throw this.gone;
      const i = this.lines.findIndex(test); if (i >= 0) return this.lines.splice(0, i + 1);
    }
    return null;
  }

  /** One command. `answer` goes out only when the board asks for it, so a password never ends up as a command. */
  async run(command, { answer, ms = 5000 } = {}) {
    this.lines.length = 0; await this.send(command);
    const got = []; let asked = false;
    for (;;) {
      const l = await this.until(s => /^@(ok|no|ask)\b/.test(s), ms); if (!l) throw new Error("The board does not answer over USB. Press RESET on it and try again.");
      got.push(...l);
      if (!l.at(-1).startsWith("@ask")) return readAnswer(got);
      if (answer === undefined || asked) { await this.writer.write(Uint8Array.of(3)); continue; } // Ctrl+C
      asked = true; await this.send(answer);
    }
  }

  /** Opening the port can restart the board, and the first start takes some seconds. */
  async ready(ms = 40000) {
    for (const end = performance.now() + ms; performance.now() < end;) {
      try { const s = await this.run("status", { ms: 1500 }); if (s.ok && s.state && /^(RUNNING|SAFE_MODE|RECOVERY|FAULT)$/.test(s.state)) return s; } catch (e) { if (this.gone) throw e; }
      await wait(500);
    }
    throw new Error("The board does not answer over USB. Is OverSeer for boards without a screen on it? Press RESET and try again.");
  }
}
