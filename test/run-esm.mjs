// Runs entries of a langc ES module and prints each result as `langc eval`
// does: a decimal word, `Refused` when status is 1, `status N` otherwise, or
// `throw` when an entry throws any exception (the differential grid fails on
// `throw`).
// Usage: node test/run-esm.mjs FILE NAME [ARGS...]
//        node test/run-esm.mjs FILE -   (one `NAME [ARGS...]` line on stdin per call)
import { readFileSync } from "node:fs";
import { resolve } from "node:path";
import { pathToFileURL } from "node:url";

const [file, name, ...args] = process.argv.slice(2);
if (file === undefined || name === undefined) {
  process.stderr.write("usage: node test/run-esm.mjs FILE NAME [ARGS...] | FILE -\n");
  process.exit(2);
}
// A static namespace import keeps an entry named "then" from being called
// during promise resolution.
const url = pathToFileURL(resolve(file)).href;
const wrapper = `import * as entries from ${JSON.stringify(url)}; export { entries };`;
const { entries } = await import(`data:text/javascript,${encodeURIComponent(wrapper)}`);

const show = (w) => {
  if (typeof w !== "bigint") throw new TypeError("expected BigInt");
  return w.toString();
};
const call = ([entry, ...words]) => {
  const fn = entries[entry];
  if (typeof fn !== "function") {
    process.stderr.write(`run-esm: no exported entry '${entry}'\n`);
    process.exit(1);
  }
  try {
    const r = fn(...words.map(BigInt));
    const [status, value] = Array.isArray(r) ? r : [0n, r];
    if (status === 0n) return show(value);
    if (status === 1n) return "Refused";
    return `status ${show(status)}`;
  } catch {
    return "throw";
  }
};

const calls = name === "-"
  ? readFileSync(0, "utf8").split("\n").filter((line) => line !== "").map((line) => line.split(" "))
  : [[name, ...args]];
process.stdout.write(calls.map((c) => call(c) + "\n").join(""));
