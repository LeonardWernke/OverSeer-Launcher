// USB setup of a board without a screen, against a stand-in for firmware/headless/console.c. Run: node tests/test_site_setup.mjs
import assert from "node:assert";
import { badInput, Console, networks, readAnswer } from "../site/setup.js";

assert.equal(badInput("Home", "", ""), ""); assert.equal(badInput("Home", "12345678", "123456"), "");
for (const bad of [["", "", ""], ["x".repeat(33), "", ""], ["\u00e4".repeat(17), "", ""], ["a\nwipe", "", ""], ["Home", "1234567", ""], ["Home", "x".repeat(64), ""], ["Home", "12345678\n", ""], ["Home", "", "12345"], ["Home", "", "12345a"]]) assert.notEqual(badInput(...bad), "", JSON.stringify(bad));
assert.deepEqual(networks(readAnswer(["I (1) wifi: x", "@net -70 lock Home", "@net -40 lock Home", "@net -50 open Cafe 1", "@ok"])), [{ rssi: -40, open: false, name: "Home" }, { rssi: -50, open: true, name: "Cafe 1" }]);

function board() {
  let out, buf = "", ask = "", silent = 2; const got = [], logged = [];
  const say = (...l) => { for (const c of (l.join("\r\n") + "\r\n").match(/[^]{1,7}/g)) out.enqueue(new TextEncoder().encode(c)); };
  const line = t => {
    got.push([ask, t]); const was = ask; ask = "";
    if (was == "join") return t == "right password" ? say("@ip 10.0.0.9", "@url https://10.0.0.9/", "@ok Connected") : say("@no No connection");
    if (was == "pin") return say("@ok PIN saved");
    say(t);
    if (t == "status") return silent-- > 0 ? undefined : say("I (3) net: hello", "@board headless", "@state RUNNING", "@cert AA:BB", "@ok ");
    if (t.startsWith("join ")) { ask = "join"; return say("@ask Wi-Fi password"); }
    if (t == "pin set") { ask = "pin"; return say("@ask New PIN"); }
    if (t == "pin") return say("@pin 482915", "@ok ");
    say("@no Unknown. Type: help");
  };
  return {
    got, logged, async open() {}, async close() {},
    readable: new ReadableStream({ start(c) { out = c; } }),
    writable: new WritableStream({ write(d) { for (const c of new TextDecoder().decode(d)) { if (c == "\x03") { ask = ""; buf = ""; say("@no Cancelled"); } else if (c == "\n") { const t = buf; buf = ""; line(t); } else buf += c; } } }),
  };
}
const p = board(), c = new Console(p, s => p.logged.push(s)); await c.open();
const s = await c.ready(); assert.equal(s.state, "RUNNING"); assert.equal(s.cert, "AA:BB");
assert.deepEqual([(await c.run("join My net", { answer: "wrong one" })).ok, (await c.run("join My net", { answer: "right password" })).url], [false, "https://10.0.0.9/"]);
assert.equal((await c.run("pin set", { answer: "482915" })).ok, true);
assert.equal((await c.run("join My net")).msg, "Cancelled"); // Nobody has an answer
assert.equal((await c.run("pin")).pin, "482915");
assert.equal((await c.run("nonsense")).ok, false);
assert.ok(!p.logged.some(l => /right password|wrong one|482915/.test(l)), "no secret in the log");
assert.ok(p.got.every(([ask, t]) => ask || !/password|wrong|^\d+$/.test(t)), "secrets go out only as an answer");
await c.close();
console.log("site setup: all good");
