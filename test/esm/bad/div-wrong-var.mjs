export function bad(x, a, b) {
  return [0n, a === 0n ? x : x / b];
}
