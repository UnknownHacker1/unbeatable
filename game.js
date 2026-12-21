// The page around the program. It doesn't know how to play: each time you move,
// it runs the program in an x86 emulator with all of your moves so far, and
// shows what the program printed.
import { FACTS, DAMAGE } from "./facts.js";

const $ = (id) => document.getElementById(id);
const svg = (name, attributes) => {
  const it = document.createElementNS("http://www.w3.org/2000/svg", name);
  for (const [key, value] of Object.entries(attributes)) it.setAttribute(key, value);
  return it;
};
const wait = (ms) => new Promise((done) => setTimeout(done, ms));
const still = matchMedia("(prefers-reduced-motion: reduce)");
const number = (n) => Math.round(n).toLocaleString("en-US");

const [wasm, file] = await Promise.all(["tiny-x86.wasm", "unbeatable"].map(async (name) => {
  const reply = await fetch(name);
  if (!reply.ok) throw new Error(name);
  return new Uint8Array(await reply.arrayBuffer());
})).catch((error) => {
  $("status").textContent = "The program didn't download. Reload the page to try again.";
  throw error;
});

// THE EMULATOR

const { instance } = await WebAssembly.instantiate(wasm, {});
const x86 = instance.exports;
const ROOM = 1024;
const programAt = x86.room(file.length), movesAt = x86.room(ROOM);

function install(bytes) {
  new Uint8Array(x86.memory.buffer, programAt, file.length).set(bytes);
}

function run(moves) {
  const bytes = new TextEncoder().encode(moves).slice(0, ROOM);
  new Uint8Array(x86.memory.buffer, movesAt, ROOM).set(bytes);
  const start = performance.now();
  const status = x86.go(programAt, file.length, movesAt, bytes.length);
  const time = performance.now() - start;
  const text = new TextDecoder().decode(new Uint8Array(x86.memory.buffer, x86.reply(), x86.reply_len()));
  const [answers, outcome] = text.split("\n");
  return { status, text, answers, outcome, steps: x86.steps(), time };
}

// THE BOARD

const R = 41, across = (c) => 62 + 96 * c, down = (r) => 632 - 96 * r;
for (let c = 0; c < 7; c++) {
  for (let r = 0; r < 6; r++) $("hole-cuts").append(svg("circle", { cx: across(c), cy: down(r), r: R, fill: "#000" }));
  $("ghost").append(svg("circle", { cx: across(c), cy: 36, r: 32, class: "ghost" }));
  const button = document.createElement("button");
  button.type = "button";
  button.setAttribute("aria-label", `Play column ${c + 1}`);
  button.addEventListener("click", () => play(c));
  for (const [event, on] of [["pointerenter", true], ["focus", true], ["pointerleave", false], ["blur", false]])
    button.addEventListener(event, () => aim(c, on));
  $("columns").append(button);
}
function aim(c, on) {
  $("ghost").children[c].classList.toggle("on", on && !busy && !over && heights()[c] < 6);
}

let moves = "", over = false, busy = false, broken = false;
let discs = []; // { c, r, you }
const score = { you: 0, draws: 0, machine: 0 };
const heights = () => { const h = Array(7).fill(0); for (const d of discs) h[d.c]++; return h; };

function drop(c, you, delay) {
  const r = heights()[c];
  discs.push({ c, r, you });
  const falls = delay !== undefined && !still.matches;
  const disc = svg("circle", { cx: across(c), cy: down(r), r: R + 5, class: `disc${you ? " you" : ""}${falls ? " falls" : ""}` });
  disc.style.setProperty("--from", `${36 - down(r)}px`);
  disc.style.setProperty("--t", `${0.16 + 0.045 * (6 - r)}s`);
  if (delay) disc.style.setProperty("--wait", `${delay}s`);
  $("discs").append(disc);
}

// Rebuilds the board from your moves and the program's answers to them.
function show(answers, animated) {
  const from = animated ? discs.length : 0;
  discs = [];
  $("discs").replaceChildren();
  $("marks").replaceChildren();
  drop(Number(answers[0]) - 1, false, from === 0 ? 0 : undefined);
  for (let k = 0; k < moves.length; k++) {
    drop(Number(moves[k]) - 1, true);
    if (answers[k + 1]) drop(Number(answers[k + 1]) - 1, false, animated && k === moves.length - 1 ? 0.12 : undefined);
  }
}

function markFour(you) {
  const has = new Set(discs.filter((d) => d.you === you).map((d) => `${d.c},${d.r}`));
  for (const [dc, dr] of [[1, 0], [0, 1], [1, 1], [1, -1]])
    for (let c = 0; c < 7; c++) for (let r = 0; r < 6; r++) {
      const four = [0, 1, 2, 3].map((k) => [c + dc * k, r + dr * k]);
      if (four.every(([a, b]) => has.has(`${a},${b}`)))
        for (const [a, b] of four) $("marks").append(svg("circle", { cx: across(a), cy: down(b), r: 24, class: `mark${you ? " you" : ""}` }));
    }
}

function shell(element, moves, result) {
  const quoted = /^[0-9]*$/.test(moves) ? moves : `'${moves.replaceAll("'", "'\\''")}'`;
  const out = document.createElement("span");
  out.className = "out";
  out.textContent = result.status === 0 ? result.text.trimEnd() : `The emulator stopped: ${result.text}`;
  element.replaceChildren(`$ ./unbeatable ${quoted}`.trimEnd() + "\n", out);
}

const LINES = {
  "I win.": "The machine wins. It always does.",
  "You win!": "You win! Only because the program is broken.",
  "It's a draw": "A draw. Only because the program is broken.",
};
function refresh(result) {
  over = result.outcome !== "Your move.";
  shell($("shell"), moves, result);
  $("cost").textContent = `${number(result.steps)} x86 instructions in ${result.time.toFixed(1)} ms`;
  $("status").textContent = broken && result.outcome === "I win." ? "The machine won this one. Take back a move." : LINES[result.outcome] ?? next();
  if (over) markFour(result.outcome === "You win!");
  if (over && !broken) {
    score[{ "I win.": "machine", "You win!": "you", "It's a draw": "draws" }[result.outcome]]++;
    tally();
  }
  const h = heights();
  [...$("columns").children].forEach((button, c) => { button.disabled = over || h[c] >= 6; });
  $("undo").disabled = moves === "";
}
function next() {
  if (broken) {
    if (DAMAGE.line.startsWith(moves)) return `Now it can lose. Play column ${DAMAGE.line[moves.length]}.`;
    return "You left the winning path. Take back a move.";
  }
  return moves ? "Your move." : "The machine starts in the middle. Your move.";
}
function tally() {
  $("score").textContent = `Games so far: you ${number(score.you)}, draws ${number(score.draws)}, machine ${number(score.machine)}`;
}

async function play(c) {
  if (busy || over || heights()[c] >= 6) return;
  busy = true;
  aim(c, false);
  moves += c + 1;
  const result = run(moves);
  show(result.answers, true);
  if (!still.matches) await wait(430);
  busy = false;
  refresh(result);
}
function set(to) {
  if (busy) return;
  moves = to;
  const result = run(moves);
  show(result.answers, false);
  refresh(result);
}
$("again").addEventListener("click", () => set(""));
$("undo").addEventListener("click", () => set(moves.slice(0, -1)));

// BREAKING IT

function damaged() {
  const copy = file.slice(), view = new DataView(copy.buffer);
  const [from, to] = [BigInt(DAMAGE.from), BigInt(DAMAGE.to)];
  for (let at = 0; at + 8 <= copy.length; at += 8)
    if (view.getBigUint64(at, true) === from) { view.setBigUint64(at, to, true); return copy; }
  throw new Error("the table isn't where it should be");
}
$("break").addEventListener("click", () => {
  broken = !broken;
  install(broken ? damaged() : file);
  $("game").classList.toggle("broken", broken);
  $("title").textContent = broken ? "Now you can win." : "You can't win this game.";
  $("lead").textContent = broken
    ? `This copy has one number changed. In one position, the machine now plays column ${Number(BigInt(DAMAGE.to) % 8n) + 1} instead of ${Number(BigInt(DAMAGE.from) % 8n) + 1}. The proof no longer covers it.`
    : sound;
  $("break").textContent = broken ? "Put the proved program back" : "Break the program";
  $("again").textContent = "New game";
  set("");
  $("game").scrollIntoView({ behavior: still.matches ? "auto" : "smooth" });
});
const sound = $("lead").textContent;

// ANY MOVES AT ALL

$("any").addEventListener("submit", (event) => {
  event.preventDefault();
  $("any-shell").hidden = false;
  shell($("any-shell"), $("moves").value, run($("moves").value));
});
$("random").addEventListener("click", async () => {
  const out = $("any-shell"), count = { "I win.": 0, "You win!": 0, "It's a draw": 0 };
  out.hidden = false;
  $("random").disabled = $("break").disabled = true;
  const start = performance.now();
  for (let n = 1, paused = start; n <= 1000; n++) {
    let line = "", result = run(line);
    while (result.outcome === "Your move." || result.outcome === "Not a legal move") {
      if (result.outcome === "Not a legal move") line = line.slice(0, -1);
      line += 1 + Math.floor(7 * Math.random());
      result = run(line);
    }
    count[result.outcome]++;
    if (performance.now() - paused > 50 || n === 1000) {
      out.textContent = `${number(n)} random games in ${((performance.now() - start) / 1000).toFixed(1)} s${broken ? ", against the broken copy" : ""}\nyou win: ${number(count["You win!"])}\ndraws: ${number(count["It's a draw"])}\nmachine wins: ${number(count["I win."])}`;
      await wait(0);
      paused = performance.now();
    }
  }
  $("random").disabled = $("break").disabled = false;
});

// FACTS ABOUT THE FILE

for (const it of document.querySelectorAll("[data-fact]")) {
  const value = it.dataset.fact === "size" ? file.length : FACTS[it.dataset.fact];
  it.textContent = typeof value === "number" ? number(value) : value;
}
{
  const words = new TextEncoder().encode("You win!\n");
  const at = file.findIndex((_, k) => words.every((byte, j) => file[k + j] === byte));
  const first = Math.floor(at / 16) * 16 - 16;
  for (let row = first; row < first + 48; row += 16) {
    $("bytes").append(row.toString(16).padStart(8, "0") + "  ");
    for (const show of [(b) => b.toString(16).padStart(2, "0") + " ", (b) => (b > 31 && b < 127 ? String.fromCharCode(b) : ".")]) {
      for (let k = row; k < row + 16; k++) {
        const inside = k >= at && k < at + words.length;
        if (!inside) { $("bytes").append(show(file[k])); continue; }
        const mark = document.createElement("b");
        mark.textContent = show(file[k]);
        $("bytes").append(mark);
      }
      $("bytes").append(" ");
    }
    $("bytes").append("\n");
  }
}
if (crypto.subtle) {
  const digest = new Uint8Array(await crypto.subtle.digest("SHA-256", file));
  const hash = [...digest].map((b) => b.toString(16).padStart(2, "0")).join("");
  $("hash").textContent = hash;
  $("hash-verdict").textContent = hash === FACTS.sha256
    ? "It matches the one in the repository, which is the file you get when you check the proof yourself."
    : "It doesn't match the one in the repository. Reload the page to get a fresh copy.";
}

install(file);
tally();
set("");
