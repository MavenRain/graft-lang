// Runs entries of a langc Wasm module and prints each result as `langc eval`
// does: a number, `trap` when the module traps, or `Refused` when an entry
// with a Flag parameter returns the status 1 (its results are [status, value]).
// Usage: node test/run-wasm.mjs FILE NAME [ARGS...]
//        node test/run-wasm.mjs FILE -   (one `NAME [ARGS...]` line on stdin per call)
import { readFileSync } from "node:fs";

const [file, name, ...args] = process.argv.slice(2);
if (file === undefined || name === undefined) {
  process.stderr.write("usage: node test/run-wasm.mjs FILE NAME [ARGS...] | FILE -\n");
  process.exit(2);
}
const instance = new WebAssembly.Instance(new WebAssembly.Module(readFileSync(file)), {});

const show = (w) => BigInt.asUintN(64, w).toString();
const call = ([entry, ...words]) => {
  const fn = instance.exports[entry];
  if (typeof fn !== "function") throw new Error(`no exported entry '${entry}'`);
  try {
    const r = fn(...words.map(BigInt));
    const [status, value] = Array.isArray(r) ? r : [0n, r];
    return { 0: show(value), 1: "Refused" }[String(status)] ?? `status ${show(status)}`;
  } catch (e) {
    if (e instanceof WebAssembly.RuntimeError) return "trap";
    throw e;
  }
};

const calls = name === "-"
  ? readFileSync(0, "utf8").split("\n").filter((line) => line !== "").map((line) => line.split(" "))
  : [[name, ...args]];
process.stdout.write(calls.map((c) => call(c) + "\n").join(""));
