// Talks to the board over Web Serial. No page elements in here.
import { ESPLoader, Transport } from "./vendor/esptool-0.7.1.js";

const SLOT = 0x10000, SLOT_SIZE = 0x150000, MB = 1048576;
const SPEEDS = [460800, 230400, 115200];
const GONE = /device has been lost|disconnected/i, NOISE = /serial|noise|corruption|SLIP|invalid response/i;
const hex = b => [...b].map(v => v.toString(16).padStart(2, "0")).join("");
const text = b => { const end = b.indexOf(0); return new TextDecoder().decode(end < 0 ? b : b.subarray(0, end)); };

/* The chip answers with MD5 sums, and browsers have no MD5. Used only to compare what was written. */
const K = Uint32Array.from({ length: 64 }, (_, i) => Math.abs(Math.sin(i + 1)) * 2 ** 32), R = [[7, 12, 17, 22], [5, 9, 14, 20], [4, 11, 16, 23], [6, 10, 15, 21]];
export function md5(data) {
  const pad = new Uint8Array((data.length + 8 >> 6) + 1 << 6); pad.set(data); pad[data.length] = 128;
  const v = new DataView(pad.buffer); v.setUint32(pad.length - 8, data.length << 3, true); v.setUint32(pad.length - 4, data.length / 2 ** 29, true);
  let a0 = 0x67452301, b0 = 0xefcdab89 | 0, c0 = 0x98badcfe | 0, d0 = 0x10325476; const w = new Int32Array(16);
  for (let o = 0; o < pad.length; o += 64) {
    for (let i = 0; i < 16; i++) w[i] = v.getInt32(o + i * 4, true);
    let a = a0, b = b0, c = c0, d = d0;
    for (let i = 0; i < 64; i++) {
      const r = i >> 4, f = r == 0 ? b & c | ~b & d : r == 1 ? d & b | ~d & c : r == 2 ? b ^ c ^ d : c ^ (b | ~d);
      const g = [i, 5 * i + 1, 3 * i + 5, 7 * i][r] & 15, s = R[r][i & 3], q = a + f + K[i] + w[g] | 0;
      a = d; d = c; c = b; b = b + (q << s | q >>> 32 - s) | 0;
    }
    a0 = a0 + a | 0; b0 = b0 + b | 0; c0 = c0 + c | 0; d0 = d0 + d | 0;
  }
  const out = new DataView(new ArrayBuffer(16)); [a0, b0, c0, d0].forEach((n, i) => out.setInt32(i * 4, n, true));
  return hex(new Uint8Array(out.buffer));
}

export function parseTable(raw) {
  const v = new DataView(raw.buffer, raw.byteOffset, raw.length), out = [];
  for (let i = 0; i + 32 <= raw.length && raw[i] == 0xaa && raw[i + 1] == 0x50; i += 32)
    out.push({ name: text(raw.subarray(i + 12, i + 28)), type: raw[i + 2], offset: v.getUint32(i + 4, true), size: v.getUint32(i + 8, true) });
  return out;
}
// home: the normal layout, wide: a large app is installed, other: not an OverSeer layout
export function layoutOf(table) {
  const at = n => table.find(p => p.name == n) || {}, a = at("ota_0"), b = at("ota_1"), s = at("seerfs");
  if (a.offset != SLOT) return "other";
  if (a.size == SLOT_SIZE && s.offset == 0x160000 && b.offset == 0x170000) return "home";
  return s.offset == 0x3e0000 && b.offset == 0x3f0000 ? "wide" : "other";
}

/** Download the four files of a board and compare them with the list. Do this before the board is touched. */
export async function loadParts(board) {
  return Promise.all(board.parts.map(async p => {
    const r = await fetch(p.path);
    if (!r.ok) throw new Error(`Cannot load ${p.path} (${r.status}). The board was not changed.`);
    const data = new Uint8Array(await r.arrayBuffer());
    if (data.length != p.size || hex(new Uint8Array(await crypto.subtle.digest("SHA-256", data))) != p.sha256) throw new Error(`${p.path} arrived damaged. The board was not changed. Load this page again.`);
    return { ...p, data };
  }));
}

export class Board {
  constructor(port, baud, log) { this.port = port; this.baud = baud; this.log = log; }

  async open(baud) {
    this.transport = new Transport(this.port, false); this.faults = 0;
    const line = s => this.log(String(s).trimEnd());
    // The browser keeps only 255 bytes if nobody asks for more, and loses the rest.
    this.loader = new ESPLoader({ transport: this.transport, baudrate: baud, romBaudrate: 115200, serialOptions: { bufferSize: 65536 }, terminal: { clean() {}, writeLine: line, write: line } });
    this.loader.FLASH_READ_TIMEOUT = 3000; // Not 100 s: read() tries again
    await this.loader.main();
    if (!this.loader.IS_STUB) throw new Error("The helper program does not start on this chip. Nothing was changed.");
  }

  /** Start again at the next lower speed. Says false if there is none. */
  async slower() {
    const next = SPEEDS.find(b => b < this.loader.baudrate); if (!next) return false;
    this.log(`Going on with ${next} baud.`);
    await this.close(); await this.open(next); return true;
  }

  /** Bytes got lost? Try again, and more slowly if that goes on. */
  async retry(work) {
    for (let n = 1; ; n++) {
      try { return await work(); } catch (e) {
        if (GONE.test(e?.message) || e?.name == "NetworkError") throw e;
        this.log(`${e?.message || e} Trying again.`);
        if ((++this.faults >= 3 || n % 2 == 0) && await this.slower()) continue;
        if (n >= 4) throw e;
        // The helper program may still wait for the end of a read. A wrong answer ends it.
        await this.transport.write(new Uint8Array(1)); await this.transport.drainInput(150, 2000);
      }
    }
  }

  async connect() {
    try { await this.open(this.baud); } catch (e) {
      if (this.baud <= 115200 || !NOISE.test(e?.message)) throw e;
      this.log(`${e.message} Going on with 115200 baud.`); await this.close(); await this.open(115200);
    }
    this.chip = this.loader.chip.CHIP_NAME;
    this.flashMB = parseInt(await this.loader.detectFlashSize()) || 0;
    this.layout = layoutOf(parseTable(await this.read(0x8000, 0xc00)));
    const head = await this.read(SLOT, 256);
    const known = head[0] == 0xe9 && ["overseer", "rl_phantom_24"].includes(text(head.subarray(80, 112)));
    this.installed = known ? text(head.subarray(48, 80)) : "";
  }

  /** Every piece is compared with the board. */
  async read(at, size, progress) {
    const out = new Uint8Array(size), STEP = 0x4000;
    for (let i = 0; i < size; i += STEP) {
      const n = Math.min(STEP, size - i);
      out.set(await this.retry(async () => {
        const d = await this.loader.readFlash(at + i, n);
        if (d.length != n || (await this.loader.flashMd5sum(at + i, n)).toLowerCase() != md5(d)) throw new Error("A piece arrived damaged.");
        return d;
      }), i);
      progress?.((i + n) / size);
    }
    return out;
  }

  backup(progress) { return this.read(0, this.flashMB * MB, progress); }

  erase() { return this.loader.eraseFlash(); }

  /** parts: [{data, offset}]. Every part is compared with the board after writing. */
  async write(parts, progress) {
    const total = parts.reduce((n, p) => n + p.data.length, 0);
    let done = 0;
    for (const p of parts) {
      await this.retry(() => this.loader.writeFlash({
        fileArray: [{ data: p.data, address: p.offset }], flashMode: "keep", flashFreq: "keep", flashSize: "keep", eraseAll: false, compress: true,
        calculateMD5Hash: md5, reportProgress: (_, sent, all) => progress?.((done + p.data.length * sent / all) / total),
      }));
      done += p.data.length;
    }
  }

  async restart() { await this.loader.after("hard_reset"); }
  async close() { try { await this.transport?.disconnect(); } catch { /* the cable is out */ } }
}

/** What stops this install? Returns a sentence, or "" if all is fine. */
export function refuse(board, want, update) {
  if (board.chip != want.chip) return `This board has the chip ${board.chip}, but this file is for ${want.chip}. Nothing was changed.`;
  if (board.flashMB < want.flashMB) return `This board has ${board.flashMB || "an unknown amount of"} MB of flash, but OverSeer for the ${want.chip} needs ${want.flashMB} MB. Nothing was changed.`;
  if (!update) return "";
  if (board.layout == "wide") return "A large app is installed and uses the launcher's space. Update from the board instead (Settings > System > Launcher update), or remove the app first. Nothing was changed.";
  if (board.layout != "home" || !board.installed) return "There is no OverSeer with the current flash layout on this board, so there are no settings to keep. Choose Clean install, or scripts/migrate_layout.py for RL Phantom 2.4. Nothing was changed.";
  return "";
}

/** Can this file be a whole copy of this board's flash? */
export function refuseBackup(board, data) {
  if (data.length != board.flashMB * MB) return `The file has ${(data.length / MB).toFixed(2)} MB, but the flash of this board has ${board.flashMB} MB. Nothing was changed.`;
  const at = board.chip == "ESP32" ? 0x1000 : 0;
  if (data[at] != 0xe9 || data[at + 12] != (board.chip == "ESP32" ? 0 : 9)) return `The file is not a copy of an ${board.chip} board. Nothing was changed.`;
  return "";
}
