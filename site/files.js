// The files on the board's SD card, over the USB cable. The other end is firmware/core/storage_manager/usb_files.c. No page elements in here.
const wait = ms => new Promise(r => setTimeout(r, ms));
const te = new TextEncoder(), td = new TextDecoder();
export const DATA = 2048, HEAD = 6, SLOW = 115200;

const T = Array.from({ length: 256 }, (_, i) => { let c = i; for (let k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320 ^ c >>> 1 : c >>> 1; return c >>> 0; });
export function crc(d, at = 0) { let c = ~at; for (const b of d) c = T[(c ^ b) & 255] ^ c >>> 8; return ~c >>> 0; }

export function pack(type, number, content = new Uint8Array(0)) {
  const p = new Uint8Array(HEAD + content.length + 4), v = new DataView(p.buffer);
  p.set([0xA5, 0x5A, type, number]); v.setUint16(4, content.length, true); p.set(content, HEAD);
  v.setUint32(HEAD + content.length, crc(p.subarray(2, HEAD + content.length)), true); return p;
}

/** Takes bytes, gives whole packets. One that arrived damaged has the type 0xFF, as if the other end asked for it again. Log lines of the board in between are skipped. */
export class Unpack {
  constructor() { this.b = new Uint8Array(0); }
  add(d) {
    const b = new Uint8Array(this.b.length + d.length), out = []; b.set(this.b); b.set(d, this.b.length);
    let i = 0;
    for (; i + 1 < b.length; i++) {
      if (b[i] != 0xA5 || b[i + 1] != 0x5A) continue;
      if (i + HEAD > b.length) break;
      const v = new DataView(b.buffer, i), n = v.getUint16(4, true); if (n > DATA) continue;
      if (i + HEAD + n + 4 > b.length) break;
      if (crc(b.subarray(i + 2, i + HEAD + n)) != v.getUint32(HEAD + n, true)) { out.push({ type: 0xFF }); continue; }
      out.push({ type: b[i + 2], number: b[i + 3], data: b.slice(i + HEAD, i + HEAD + n) }); i += HEAD + n + 3;
    }
    if (i + 1 == b.length && b[i] != 0xA5) i++;
    this.b = b.slice(i); return out;
  }
}

export function join(...parts) {
  const l = parts.map(p => typeof p == "string" ? te.encode(p) : p), out = new Uint8Array(l.reduce((s, p) => s + p.length, 0));
  let n = 0; for (const p of l) { out.set(p, n); n += p.length; } return out;
}
const u32 = v => Uint8Array.of(v, v >>> 8, v >>> 16, v >>> 24);

/** What is wrong with a name for the card? "" if nothing. The board checks it again. */
export function badName(name) {
  if (!name || name == "." || name == "..") return "Type a name.";
  if (/[\x00-\x1f\x7f\\/:*?"<>|]/.test(name)) return 'A name cannot have \\ / : * ? " < > |';
  return te.encode(name).length > 90 ? "This name is too long." : /[. ]$/.test(name) ? "A name cannot end with a dot or a space." : "";
}

export class Refused extends Error {} // The board said no. The cable is fine.

export class Files {
  constructor(port, log = () => {}) { this.port = port; this.log = log; this.number = Math.random() * 256 | 0; this.speed = SLOW; this.chain = Promise.resolve(); }

  async open(speed) {
    await this.port.open({ baudRate: speed, bufferSize: 8192 }); this.speed = speed;
    this.unpack = new Unpack(); this.text = ""; this.got = []; this.gone = null;
    this.reader = this.port.readable.getReader(); this.writer = this.port.writable.getWriter();
    const r = this.reader;
    this.reading = (async () => {
      try {
        for (;;) {
          const { value, done } = await r.read(); if (done) break;
          this.text = (this.text + String.fromCharCode(...value.map(b => b < 128 ? b : 63))).slice(-600);
          this.heard = performance.now(); this.got.push(...this.unpack.add(value)); this.wake?.();
        }
      } catch (e) { this.gone = e; this.wake?.(); }
    })();
  }

  async shut() {
    try { await this.reader?.cancel(); } catch { /* the cable is out */ }
    await this.reading;
    try { this.reader?.releaseLock(); this.writer?.releaseLock(); } catch { /* released already */ }
    this.reader = this.writer = null;
    try { await this.port.close(); } catch { /* the cable is out */ }
  }

  /** Waits for the packet that `test` likes. */
  async next(test, ms) {
    for (const end = performance.now() + ms; ;) {
      while (this.got.length) { const p = this.got.shift(); if (p.type == 0xFF) return "again"; if (test(p)) return p; }
      if (this.gone) throw this.gone;
      const left = end - performance.now(); if (left <= 0) return null;
      // An answer began and nothing follows: a byte got lost on the way
      const half = this.unpack.b.length > 1; if (half && performance.now() - this.heard > 120) { this.unpack.b = new Uint8Array(0); return "again"; }
      await Promise.race([new Promise(r => { this.wake = r; }), wait(half ? Math.min(left, 40) : left)]); this.wake = null;
    }
  }

  /** One order and its answer. The same number again means: the answer got lost, do not do it twice. */
  order(type, content, ms) { const p = this.chain.then(() => this.once(type, content, ms)); this.chain = p.catch(() => {}); return p; }

  async once(type, content = new Uint8Array(0), ms = 1500, tries = 8) {
    const t = type.charCodeAt(0), n = this.number = this.number + 1 & 255, p = pack(t, n, content); this.got.length = 0;
    for (let i = 0; i < tries; i++) {
      await this.writer.write(p);
      const a = await this.next(x => x.type == (t | 0x80) && x.number == n, i ? ms * 2 : ms);
      if (a == "again") { this.lost = (this.lost || 0) + 1; continue; }
      if (!a) { this.lost = (this.lost || 0) + 1; continue; }
      if (a.data[0] == 1) throw new Refused(td.decode(a.data.subarray(1)) || "The board refused this");
      return { wait: a.data[0] == 2, data: a.data.subarray(1) };
    }
    throw new Error("The board does not answer over USB. Connect again.");
  }

  /** Starts it. `asked` is called when somebody must press Allow on the board. Opening the port can restart the board. */
  async start({ asked = () => {}, stopped = () => false, ms = 45000 } = {}) {
    await this.open(SLOW); let in_ = false, no = "";
    for (const end = performance.now() + ms; !in_ && performance.now() < end && !stopped();) {
      this.text = ""; await this.writer.write(te.encode("\nfiles\n"));
      for (const t = performance.now() + 1200; !in_ && performance.now() < t; await wait(30)) {
        if (this.gone) throw this.gone;
        in_ = this.text.includes("@ok files"); const m = /@no ([^\r\n]+)[\r\n]/.exec(this.text); if (m) { no = m[1]; await wait(700); break; }
      }
      // It runs already, because the page was loaded again? Then it can still be at a higher speed.
      for (const speed of in_ || no ? [] : [SLOW, 460800, 921600]) {
        if (speed != this.speed) { await this.shut(); await wait(60); await this.open(speed); }
        try { await this.once("H", undefined, 300, 2); in_ = true; break; } catch (e) { if (e instanceof Refused) throw e; if (this.gone) throw this.gone; }
      }
      if (!in_ && this.speed != SLOW) { await this.shut(); await wait(60); await this.open(SLOW); }
    }
    if (!in_) throw new Error(no || "The board does not answer. It needs OverSeer 2.6 or newer, running and not an app. Press RESET on it and try again.");
    let told = false;
    for (;;) {
      const a = await this.order("H"); if (!a.wait) return this.about(a.data);
      if (stopped()) throw new Refused("Stopped");
      if (!told) { told = true; asked(); } await wait(400);
    }
  }

  about(d) { const [version, board, total, free, parts] = td.decode(d).split("\n"); return { version, board, totalKB: +total, freeKB: +free, parts: parts == "1" }; }
  async info() { return this.about((await this.order("H")).data); }

  /** Goes faster if the cable takes it. If not, both ends are back at the slow speed after 3 s. */
  async faster(speed) {
    if (speed <= SLOW || speed == this.speed) return speed > SLOW;
    try { await this.order("S", u32(speed)); } catch (e) { if (e instanceof Refused) return false; throw e; }
    await this.shut(); await wait(60);
    try {
      await this.open(speed); this.lost = 0; for (let i = 0; i < 4; i++) await this.once("H", undefined, 400, 3);
      if (this.lost < 2) return true;
    } catch (e) { if (this.gone) throw e; }
    try { await this.once("S", u32(SLOW), 300, 3); } catch { /* it goes back by itself */ }
    await this.shut(); await wait(3300); await this.open(SLOW); await this.order("H"); return false;
  }

  async list(path) {
    const out = [];
    for (let total = 1; out.length < total;) {
      const { data } = await this.order("L", join(Uint8Array.of(out.length, out.length >> 8), path), 6000), v = new DataView(data.buffer, data.byteOffset), before = out.length;
      total = v.getUint32(0, true);
      for (let i = 4; i < data.length;) { const e = data.indexOf(0, i + 5); out.push({ dir: data[i] == 1, size: v.getUint32(i + 1, true), name: td.decode(data.subarray(i + 5, e)) }); i = e + 1; }
      if (out.length == before) break;
    }
    return out;
  }

  async read(path, { progress = () => {}, stopped = () => false } = {}) {
    const parts = [];
    for (let at = 0, size = 1; at < size;) {
      if (stopped()) { await this.order("A"); throw new Refused("Stopped"); }
      const { data } = await this.order("G", join(u32(at), path), 4000), v = new DataView(data.buffer, data.byteOffset);
      size = v.getUint32(0, true); if (!size) break;
      if (data.length == 4) throw new Refused("The file ended too early");
      parts.push(data.slice(4)); at += data.length - 4; progress(at / size);
    }
    return new Blob(parts);
  }

  async write(path, blob, { onlyNew = false, progress = () => {}, stopped = () => false } = {}) {
    await this.order("P", join(u32(blob.size), Uint8Array.of(onlyNew ? 1 : 0), path), 8000);
    let sum = 0;
    for (let at = 0; at < blob.size;) {
      if (stopped()) { await this.order("A"); throw new Refused("Stopped"); }
      const d = new Uint8Array(await blob.slice(at, at + DATA - 4).arrayBuffer());
      await this.order("D", join(u32(at), d), 3000); sum = crc(d, sum); at += d.length; progress(at / blob.size);
    }
    await this.order("E", u32(sum), 8000);
  }

  mkdir(path) { return this.order("M", join(path)); }
  rename(from, to) { return this.order("R", join(from, "\0", to)); }
  /** These go on in the background of the board. */
  async job(type, content, progress = () => {}) {
    await this.order(type, content);
    for (;;) {
      await wait(200); const { data } = await this.order("J"); progress(data[1] / 100);
      if (!data[0]) { if (data[2]) throw new Refused(td.decode(data.subarray(3)) || "This did not work"); return; }
    }
  }
  remove(path, progress) { return this.job("X", join(path), progress); }
  copy(from, dir, progress) { return this.job("C", join(from, "\0", dir), progress); }
  move(from, dir, progress) { return this.job("V", join(from, "\0", dir), progress); }

  async stop() { try { if (this.writer && !this.gone) await this.once("Q", undefined, 500, 2); } catch { /* it ends by itself */ } await this.shut(); }
}
