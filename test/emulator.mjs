// Runs the program in the emulator that the page uses. With a file of games, it
// prints one reply per line; without, it plays the moves given on the command line.
import { readFileSync, writeFileSync } from "node:fs";

export async function load(wasmFile, elfFile) {
  const { instance } = await WebAssembly.instantiate(readFileSync(wasmFile), {});
  const x = instance.exports, elf = readFileSync(elfFile);
  const elfAt = x.room(elf.length), movesAt = x.room(256);
  new Uint8Array(x.memory.buffer, elfAt, elf.length).set(elf);
  return (moves) => {
    const bytes = new TextEncoder().encode(moves);
    new Uint8Array(x.memory.buffer, movesAt, 256).set(bytes);
    const code = x.go(elfAt, elf.length, movesAt, bytes.length);
    const text = new TextDecoder().decode(new Uint8Array(x.memory.buffer, x.reply(), x.reply_len()));
    return { code, text, steps: x.steps() };
  };
}

if (process.argv[1].endsWith("emulator.mjs")) {
  const [wasm, elf, ...rest] = process.argv.slice(2);
  const run = await load(wasm, elf);
  if (rest[0] === "--file") {
    const games = readFileSync(rest[1], "utf8").replace(/\n$/, "").split("\n");
    writeFileSync(rest[2], games.map((g) => { const r = run(g); return `${g} ${r.code} ${r.text.replaceAll("\n", "|")}\n`; }).join(""));
  } else for (const g of rest) console.log(JSON.stringify(g), run(g));
}
