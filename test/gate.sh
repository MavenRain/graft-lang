#!/bin/sh
# The kit gate. `make check` runs it from the kit directory after the build.
set -eu
fail=0
count=0
# kit LIST FILE prints --kit when FILE is a line of LIST. A row whose text uses a
# kit name or a Nat or word literal is a kit row (orbit-lang S3); the others run
# in guest mode.
kit() {
  if [ -f "$1" ] && rg -q -x -F "$2" "$1"; then echo --kit; fi
}
for prog in examples/*.lang; do
  out=$(build/langc $(kit examples/kit.txt "${prog#examples/}") check "$prog" 2>&1) || true
  count=$((count + 1))
  if [ "$out" != "ok" ]; then
    echo "FAIL $prog: $out"
    fail=$((fail + 1))
  fi
done
echo "examples: $count checked, $fail failed"

tmp=${TMPDIR:-/tmp}/langc-gate.$$
mkdir -p "$tmp"
hold_pid=
cleanup() {
  [ -n "${hold_pid:-}" ] && kill "$hold_pid" 2>/dev/null || true
  rm -f build/skill-g4.db build/skill-g5.wasm build/skill-g5.mjs build/skill-g5.elf build/skill-g5.evm.hex
  rm -rf "$tmp"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
awk 'BEGIN { printf "def deep : Nat := " } { } END {
  for (i = 0; i < 1100; i++) printf "("; printf "1"; for (i = 0; i < 1100; i++) printf ")"; print "" }' </dev/null >"$tmp/deep.lang"

# refusals DIR LABEL: each line of DIR/expect.txt is `FILE CODE`. `langc check`
# must exit 1 and print `langc: CODE: ...` on stderr.
refusals() {
  checked=0
  while read -r file code; do
    path="$1/$file"
    [ "$file" = "deep.lang" ] && path="$tmp/deep.lang"
    status=0
    build/langc $(kit "$1/kit.txt" "$file") check "$path" 2>"$tmp/err" >/dev/null || status=$?
    first=$(head -n 1 "$tmp/err")
    checked=$((checked + 1))
    case "$status:$first" in
      "1:langc: $code: "*) ;;
      *) echo "FAIL $file: want exit 1 and $code, got exit $status: $first"; fail=$((fail + 1)) ;;
    esac
  done <"$1/expect.txt"
  echo "$2 refusals: $checked checked"
}
refusals test/parse parse
refusals test/check check

# A REFUSE_KIT row refuses a kit item in guest mode only: `langc --kit check`
# must print ok.
kit_only=0
while read -r file code; do
  [ "$code" = "REFUSE_KIT" ] || continue
  status=0
  out=$(build/langc --kit check "test/check/$file" 2>&1) || status=$?
  kit_only=$((kit_only + 1))
  if [ "$status:$out" != "0:ok" ]; then
    echo "FAIL $file: want ok under --kit, got exit $status: $out"
    fail=$((fail + 1))
  fi
done <test/check/expect.txt
echo "kit-only refusals: $kit_only checked"

# A refl refusal shows both normal forms.
build/langc $(kit test/check/kit.txt bad-refl.lang) check test/check/bad-refl.lang 2>"$tmp/err" >/dev/null || true
if ! rg -q -F 'the path at i1 is some 1201, but the type needs some 1200' "$tmp/err"; then
  echo "FAIL bad-refl.lang: the message does not show both normal forms"
  fail=$((fail + 1))
fi

# A REFUSE_TIME refusal names the op-count form.
build/langc $(kit test/check/kit.txt time-block.lang) check test/check/time-block.lang 2>"$tmp/err" >/dev/null || true
if rg -q -F 'count operations: a position is `len r` (an OpPos) and a deadline is a count of later operations' "$tmp/err"; then
  echo "time hint: 1 checked"
else
  echo "FAIL time-block.lang: the message does not name the op-count form"
  fail=$((fail + 1))
fi

# Each line of test/eval/expect.txt is `FILE NAME [ARGS] => OUTPUT`. `langc eval`
# must exit 0 and print OUTPUT.
evals=0
while IFS= read -r line; do
  want=${line#* => }
  set -- ${line%% => *}
  file=$1
  name=$2
  shift 2
  status=0
  got=$(build/langc $(kit examples/kit.txt "$file.lang") eval "examples/$file.lang" "$name" "$@" 2>"$tmp/err") || status=$?
  first=$(head -n 1 "$tmp/err")
  evals=$((evals + 1))
  case "$status|$got|$first" in
    "0|$want|"*) ;;
    *) echo "FAIL eval $file $name: want $want, got exit $status: $got $first"; fail=$((fail + 1)) ;;
  esac
done <test/eval/expect.txt
echo "evals: $evals checked"

# eval_refused STATUS CODE NAME [ARGS]: `langc --kit eval examples/entries.lang
# NAME ARGS` must exit STATUS and print `langc: CODE: NAME: ...` on stderr.
eval_refused() {
  want_status=$1
  code=$2
  shift 2
  status=0
  build/langc --kit eval examples/entries.lang "$@" 2>"$tmp/err" >/dev/null || status=$?
  case "$status:$(head -n 1 "$tmp/err")" in
    "$want_status:langc: $code: $1: "*) ;;
    *) echo "FAIL eval $*: want exit $want_status and $code, got exit $status"; fail=$((fail + 1)) ;;
  esac
}
eval_refused 2 EVAL_ARGS addPrice 1
eval_refused 2 EVAL_ARGS addPrice x 1
eval_refused 2 EVAL_ARGS addPrice 18446744073709551616 1
eval_refused 2 EVAL_ARGS pick 2 x 9
eval_refused 1 EVAL_ENTRY nope

# The target (S3). The Wasm writer is in the build: `langc build
# examples/functions.lang` must exit 0 and write a module that wasm-validate
# accepts.
builds=0
status=0
build/langc $(kit examples/kit.txt functions.lang) build examples/functions.lang -o "$tmp/functions.wasm" 2>"$tmp/err" || status=$?
builds=$((builds + 1))
if [ "$status" -ne 0 ] || ! wasm-validate "$tmp/functions.wasm" 2>>"$tmp/err"; then
  echo "FAIL build functions: want exit 0 and a valid module, got exit $status: $(head -n 1 "$tmp/err")"
  fail=$((fail + 1))
fi
echo "builds: $builds checked"

# The IR: each example lowers, with one func line for each line of
# `langc abi`. functions.lang must retain at least one entry.
irs=0
for f in examples/*.lang; do
  status=0
  build/langc $(kit examples/kit.txt "${f#examples/}") ir "$f" >"$tmp/ir.txt" 2>"$tmp/ir.err" || status=$?
  irs=$((irs + 1))
  funcs=$(rg -c '^func ' "$tmp/ir.txt" || echo 0)
  entries=$(build/langc $(kit examples/kit.txt "${f#examples/}") abi "$f" | rg -c '.' || echo 0)
  [ "$status" -eq 0 ] && [ "$funcs" -eq "$entries" ] || { echo "FAIL ir $f: exit $status, $funcs funcs for $entries entries: $(head -n 1 "$tmp/ir.err")"; fail=$((fail + 1)); }
  if [ "$f" = examples/functions.lang ] && [ "$funcs" -eq 0 ]; then
    echo "FAIL ir functions: no entries"
    fail=$((fail + 1))
  fi
done
echo "ir: $irs lowered"
# The IR refusals (S3): `langc --kit check` must accept each file, and
# `langc --kit ir` must exit 1 and print `langc: ` and the given text first.
# closure.lang gives a function value at run time (REFUSE_RUNTIME_CLOSURE).
# tree.lang folds a tree that exists only at run time (REFUSE_RUNTIME_TREE).
# spine.lang walks lists that exist only at run time, so its heap use has no
# static bound (S3).
irrefusals=0
ir_refused() {
  status=0
  build/langc --kit check "test/ir/$1" > /dev/null 2>&1 || status=$?
  [ "$status" -eq 0 ] || { echo "FAIL $1: check exit $status"; fail=$((fail + 1)); }
  status=0
  first=$(build/langc --kit ir "test/ir/$1" 2>&1 > /dev/null) || status=$?
  case "$status:$first" in
    "1:langc: $2"*) ;;
    *) echo "FAIL $1: want exit 1 and $2, got exit $status: $first"; fail=$((fail + 1)) ;;
  esac
  irrefusals=$((irrefusals + 1))
}
ir_refused closure.lang "REFUSE_RUNTIME_CLOSURE: bad: "
ir_refused base-sim.lang "REFUSE_LOWER: score: the Wasm host does not lower a Real, Vec or base-signature operation"
ir_refused tree.lang "REFUSE_RUNTIME_TREE: tips: "
ir_refused spine.lang "REFUSE_LOWER: trapHead: heap use has no static bound"
ir_refused lazy.lang "REFUSE_LOWER: lazy: heap use has no static bound"
ir_refused hop.lang "REFUSE_LOWER: hopDepth: a recursive fold over a block of families"
ir_refused zkloop.lang "REFUSE_LOWER: zkLoop: heap use has no static bound"
echo "ir refusals: $irrefusals checked"

# The IR lowerings (S3): `langc
# --kit check` must accept each file and `langc --kit ir` must exit 0. The
# IR text of natops.lang and of block.lang (S3) must be
# test/ir/natops.ir and test/ir/block.ir (golden files: a change of the
# lowering changes the text).
irlowered=0
ir_lowered() {
  status=0
  build/langc --kit check "test/ir/$1" > /dev/null 2>&1 || status=$?
  [ "$status" -eq 0 ] || { echo "FAIL $1: check exit $status"; fail=$((fail + 1)); }
  status=0
  build/langc --kit ir "test/ir/$1" >"$tmp/$1.ir" 2>"$tmp/ir.err" || status=$?
  [ "$status" -eq 0 ] || { echo "FAIL $1: want ir exit 0, got exit $status: $(head -n 1 "$tmp/ir.err")"; fail=$((fail + 1)); }
  irlowered=$((irlowered + 1))
}
ir_lowered natops.lang
cmp -s "$tmp/natops.lang.ir" test/ir/natops.ir || { echo "FAIL natops.lang: the IR text is not test/ir/natops.ir"; fail=$((fail + 1)); }
ir_lowered block.lang
cmp -s "$tmp/block.lang.ir" test/ir/block.ir || { echo "FAIL block.lang: the IR text is not test/ir/block.ir"; fail=$((fail + 1)); }
echo "ir lowerings: $irlowered lowered"

# The writer (S3): `langc --kit build
# test/ir/natops.lang` must exit 0 and write a module that wasm-validate
# accepts. In `wasm-objdump -x`, memory 0 must have 1 page (minimum =
# maximum = the pages of the largest heap bound, at least 1). The module of
# examples/functions.lang (the builds rows) has 0 heap words: its memory 0
# must also have 1 page. The Wasm runs and the differential lines run node:
# they are in the Wasm block below.

status=0
build/langc --kit build test/ir/natops.lang -o "$tmp/natops.wasm" 2>"$tmp/err" || status=$?
if [ "$status" -ne 0 ] || ! wasm-validate "$tmp/natops.wasm" 2>>"$tmp/err"; then
  echo "FAIL build natops: want exit 0 and a valid module, got exit $status: $(head -n 1 "$tmp/err")"
  fail=$((fail + 1))
fi
# Explicit --wasm flag (S7 U1, Q-S7-1 (a)): byte-identical to default -o OUT.
status=0
build/langc --kit build test/ir/natops.lang --wasm -o "$tmp/natops-flag.wasm" 2>"$tmp/err" || status=$?
if [ "$status" -ne 0 ] || ! cmp -s "$tmp/natops.wasm" "$tmp/natops-flag.wasm"; then
  echo "FAIL build natops --wasm: want exit 0 and byte-identical module, got exit $status"
  fail=$((fail + 1))
fi
# The module of test/ir/block.lang (S3): the same build
# check. The notrap row below uses it.
status=0
build/langc --kit build test/ir/block.lang -o "$tmp/block.wasm" 2>"$tmp/err" || status=$?
if [ "$status" -ne 0 ] || ! wasm-validate "$tmp/block.wasm" 2>>"$tmp/err"; then
  echo "FAIL build block: want exit 0 and a valid module, got exit $status: $(head -n 1 "$tmp/err")"
  fail=$((fail + 1))
fi
status=0
build/langc --kit build test/ir/block.lang --wasm -o "$tmp/block-flag.wasm" 2>"$tmp/err" || status=$?
if [ "$status" -ne 0 ] || ! cmp -s "$tmp/block.wasm" "$tmp/block-flag.wasm"; then
  echo "FAIL build block --wasm: want exit 0 and byte-identical module, got exit $status"
  fail=$((fail + 1))
fi
# Build target flag refusals (S7/S8, Q-S7-1 (a), Q-S7-3 (a), Q-S8-1 (a)): exit 2 USAGE.
for bad_args in \
  "--wasm --esm -o $tmp/bad.out" \
  "--esm --runtime -o $tmp/bad.out" \
  "--txn $tmp/bad.txn" \
  "--wasm --riscv -o $tmp/bad.out" \
  "--esm --riscv -o $tmp/bad.out" \
  "--riscv --runtime -o $tmp/bad.out" \
  "--riscv --txn $tmp/bad.txn" \
  "--riscv"
do
  rm -f "$tmp/bad.out" "$tmp/bad.txn"
  status=0
  build/langc --kit build test/ir/natops.lang $bad_args 2>"$tmp/err" || status=$?
  if [ "$status" -ne 2 ] || ! rg -q 'USAGE' "$tmp/err" || [ -e "$tmp/bad.out" ] || [ -e "$tmp/bad.txn" ]; then
    echo "FAIL build flag refusal ($bad_args): want exit 2 USAGE and no output, got exit $status: $(head -n 1 "$tmp/err")"
    fail=$((fail + 1))
  fi
done
for mod in natops functions; do
  wasm-objdump -x "$tmp/$mod.wasm" 2>/dev/null | rg -q -x -F ' - memory[0] pages: initial=1 max=1' ||
    { echo "FAIL $mod.wasm: memory 0 is not initial=1 max=1"; fail=$((fail + 1)); }
done
# build/notraptool (test/notraptool.c, S3) must accept the
# modules of natops.lang, block.lang and functions.lang: exit 0 and no output. It fails a module with unreachable, memory.grow, an opcode that
# is not in src/wasmop.h, an i64.div_u or i64.rem_u with no divisor guard,
# or a memory with no maximum or a maximum that is not the minimum.
notrapmods=0
for mod in natops block functions; do
  notrapmods=$((notrapmods + 1))
  status=0
  got=$(build/notraptool "$tmp/$mod.wasm" 2>&1) || status=$?
  [ "$status" -eq 0 ] && [ -z "$got" ] ||
    { echo "FAIL notrap $mod.wasm: want exit 0 and no output, got exit $status: $got"; fail=$((fail + 1)); }
done
echo "notrap modules: $notrapmods checked"
# The bad rows (S3): each line of test/notrap/bad/expect.txt is
# `NAME MESSAGE`. wat2wasm makes $tmp/NAME.wasm from test/notrap/bad/NAME.wat.
# build/notraptool must exit 1 and print the one line
# `notraptool: $tmp/NAME.wasm: MESSAGE`.
notrapbad=0
while read -r name msg; do
  notrapbad=$((notrapbad + 1))
  status=0
  got=$(wat2wasm "test/notrap/bad/$name.wat" -o "$tmp/$name.wasm" 2>&1 && build/notraptool "$tmp/$name.wasm" 2>&1) || status=$?
  [ "$status" -eq 1 ] && [ "$got" = "notraptool: $tmp/$name.wasm: $msg" ] ||
    { echo "FAIL notrap bad $name: want exit 1 and $msg, got exit $status: $got"; fail=$((fail + 1)); }
done <test/notrap/bad/expect.txt
echo "notrap bad rows: $notrapbad checked"
# The ESM bad rows (S7 U2, Q-S7-2 (a)): each line of test/esm/bad/expect.txt is
# `NAME MESSAGE`. build/esmtool must exit 1 and print
# `esmtool: test/esm/bad/NAME.mjs: MESSAGE`.
esmbad=0
while read -r name msg; do
  esmbad=$((esmbad + 1))
  status=0
  got=$(build/esmtool "test/esm/bad/$name.mjs" 2>&1) || status=$?
  [ "$status" -eq 1 ] && [ "$got" = "esmtool: test/esm/bad/$name.mjs: $msg" ] ||
    { echo "FAIL esm bad $name: want exit 1 and $msg, got exit $status: $got"; fail=$((fail + 1)); }
done <test/esm/bad/expect.txt
echo "esm bad rows: $esmbad checked"
# The kit evals of test/ir/spine.lang at 4. Each line is `NAME VALUE`.
spineevals=0
while read -r name want; do
  got=$(build/langc --kit eval test/ir/spine.lang "$name" 4 2>&1) || got="exit $?: $got"
  spineevals=$((spineevals + 1))
  [ "$got" = "$want" ] || { echo "FAIL spine $name 4: want $want, got $got"; fail=$((fail + 1)); }
done <<'EOF'
foldOnes 8
mapUp 20
bindUp 50
filterUp 3
trapHead 1
trapSum 3
filterTrap 7
bindTrap 1
sizeSum 20
sizeTrap 4
addrSum 20
addrTrap 4
EOF
echo "spine evals: $spineevals checked"

# The Wasm, ESM and RISC-V targets: each module builds and passes static
# no-trap / no-throw / RV64IM allowlist validation. Then the four-way
# differential: on the grid of test/grid.awk, `langc eval`, Wasm
# (`run-wasm.mjs`), ESM (`run-esm.mjs`) and RISC-V (`rvtool --run`) give the
# same result for each entry. Any trap, throw or divergence fails (Q-S2-5 (a),
# Q-S7-1 (a), Q-S7-2 (a), Q-S8-1 (a), Q-S8-2 (a)). A file in test/ir/ takes --kit.
wasms=0
esms=0
riscvs=0
cases=0
mismatches=0
difkit() {
  case "$1" in
    test/ir/*) echo --kit ;;
    *) kit examples/kit.txt "$(basename "$1")" ;;
  esac
}
for f in examples/*.lang test/ir/natops.lang test/ir/block.lang test/ir/proof-trap.lang; do
  base=$(basename "$f" .lang)
  w="$tmp/$base.wasm"
  mjs="$tmp/$base.mjs"
  elf="$tmp/$base.elf"
  wasms=$((wasms + 1))
  if ! build/langc $(difkit "$f") build "$f" -o "$w" 2>"$tmp/w.err" || ! wasm-validate "$w" 2>>"$tmp/w.err" ||
    ! build/notraptool "$w" 2>>"$tmp/w.err" ||
    ! wasm-objdump -x "$w" >/dev/null 2>>"$tmp/w.err"; then
    echo "FAIL wasm $f: $(head -n 1 "$tmp/w.err")"
    fail=$((fail + 1))
    continue
  fi
  esms=$((esms + 1))
  esm_sc_rc=0
  if ! build/langc $(difkit "$f") build "$f" --esm -o "$mjs" 2>"$tmp/e.err"; then
    echo "FAIL esm emit $f: $(head -n 1 "$tmp/e.err")"
    fail=$((fail + 1))
    continue
  fi
  esm_sc=$(build/esmtool "$mjs" 2>&1) || esm_sc_rc=$?
  if [ "$esm_sc_rc" -ne 0 ] || [ -n "$esm_sc" ]; then
    echo "FAIL esm scan $f: want exit 0 and no output, got exit $esm_sc_rc: $esm_sc"
    fail=$((fail + 1))
    continue
  fi
  if rg -n '\bthrow\b' "$mjs" >/dev/null 2>&1; then
    echo "FAIL esm throw scan $f: found throw token in $mjs"
    fail=$((fail + 1))
    continue
  fi
  rm -f "$elf"
  if ! build/langc $(difkit "$f") build "$f" --riscv -o "$elf" 2>"$tmp/rv.err"; then
    echo "FAIL riscv emit $f: $(head -n 1 "$tmp/rv.err")"
    fail=$((fail + 1))
    continue
  fi
  rv_hdr=$(od -v -A n -t x1 -N 7 "$elf" | tr -s ' \n' ' ' | awk '{$1=$1; print}')
  if [ ! -s "$elf" ] || [ "$rv_hdr" != "7f 45 4c 46 02 01 01" ]; then
    echo "FAIL riscv header $f: size/magic got '$rv_hdr'"
    fail=$((fail + 1))
    continue
  fi
  rv_ck_rc=0
  rv_ck=$(build/rvtool "$elf" --check 2>&1) || rv_ck_rc=$?
  if [ "$rv_ck_rc" -ne 0 ]; then
    echo "FAIL riscv check $f: want exit 0, got exit $rv_ck_rc: $rv_ck"
    fail=$((fail + 1))
    continue
  fi
  riscvs=$((riscvs + 1))
  if ! build/langc $(difkit "$f") ir "$f" >"$tmp/grid.ir" 2>"$tmp/ir.err"; then
    echo "FAIL differential IR $f: $(head -n 1 "$tmp/ir.err")"
    fail=$((fail + 1))
    continue
  fi
  awk -f test/grid.awk "$tmp/grid.ir" >"$tmp/cases.txt"
  : >"$tmp/want.txt"
  while read -r call; do
    status=0
    want=$(build/langc $(difkit "$f") eval "$f" $call 2>/dev/null) || status=$?
    [ "$status" -eq 0 ] || want="eval-exit-$status"
    echo "$want" >>"$tmp/want.txt"
  done <"$tmp/cases.txt"
  if ! node test/run-wasm.mjs "$w" - <"$tmp/cases.txt" >"$tmp/got.txt" 2>"$tmp/w.err"; then
    echo "FAIL node wasm $f: $(head -n 1 "$tmp/w.err")"
    fail=$((fail + 1))
    continue
  fi
  if ! node test/run-esm.mjs "$mjs" - <"$tmp/cases.txt" >"$tmp/got-esm.txt" 2>"$tmp/e.err"; then
    echo "FAIL node esm $f: $(head -n 1 "$tmp/e.err")"
    fail=$((fail + 1))
    continue
  fi
  if ! build/rvtool "$elf" --run <"$tmp/cases.txt" >"$tmp/got-rv.txt" 2>"$tmp/rv.err"; then
    echo "FAIL riscv run $f: $(head -n 1 "$tmp/rv.err")"
    fail=$((fail + 1))
    continue
  fi
  cases=$((cases + $(rg -c '.' "$tmp/cases.txt" || echo 0)))
  paste -d '|' "$tmp/cases.txt" "$tmp/want.txt" "$tmp/got.txt" "$tmp/got-esm.txt" "$tmp/got-rv.txt" |
    awk -F '|' '$2 == "trap" || $3 == "trap" || $4 == "trap" || $5 == "trap" || $2 == "throw" || $3 == "throw" || $4 == "throw" || $5 == "throw" || $2 != $3 || $3 != $4 || $4 != $5' >"$tmp/bad.txt"
  bad=$(rg -c '.' "$tmp/bad.txt" || echo 0)
  mismatches=$((mismatches + bad))
  [ "$bad" -eq 0 ] || { echo "FAIL differential $f: $bad mismatches, first $(head -n 1 "$tmp/bad.txt")"; fail=$((fail + 1)); }
done
echo "wasm: $wasms modules valid"
echo "esm: $esms modules valid"
echo "riscv: $riscvs modules valid"
echo "differential: $cases cases, $mismatches mismatches"
# T-5 (Q-S2-9 (b), Q-S2-11, Q-S7-1 (a), Q-S8-3 (a)): a Flag argument of 2 or
# more is a typed Refused result on Wasm, ESM and RISC-V. Flag entries return
# [status, value]; RISC-V commits the fixed 16-byte [status, value] record for
# every entry.
got=$(node test/run-wasm.mjs "$tmp/entries.wasm" pick 2 4 9 2>&1) || true
[ "$got" = "Refused" ] || { echo "FAIL wasm pick 2 4 9: want Refused, got $got"; fail=$((fail + 1)); }
got=$(node test/run-esm.mjs "$tmp/entries.mjs" pick 2 4 9 2>&1) || true
[ "$got" = "Refused" ] || { echo "FAIL esm pick 2 4 9: want Refused, got $got"; fail=$((fail + 1)); }
status=0
got=$(printf 'pick 2 4 9\n' | build/rvtool "$tmp/entries.elf" --run 2>&1) || status=$?
[ "$status" -eq 0 ] && [ "$got" = "Refused" ] || { echo "FAIL riscv pick 2 4 9: want exit 0 and Refused, got exit $status: $got"; fail=$((fail + 1)); }
got=$(node -e 'import(process.argv[1]).then((m) => { const p0 = m.pick(0n, 4n, 9n); const p2 = m.pick(2n, 4n, 9n); const d = m.dbl(5n); const ok = Array.isArray(p0) && p0.length === 2 && p0[0] === 0n && p0[1] === 9n && Array.isArray(p2) && p2.length === 2 && p2[0] === 1n && p2[1] === 0n && typeof d === "bigint" && d === 10n; process.stdout.write(ok ? "ok\n" : "bad\n"); })' "$tmp/entries.mjs" 2>&1) || true
[ "$got" = "ok" ] || { echo "FAIL esm Flag ABI shape: want ok, got $got"; fail=$((fail + 1)); }
# S8 U4: 2^64 word wrap parity on RISC-V, plus H1 bad-hint status 2 rows.
status=0
got=$(printf 'addOr 18446744073709551616 1\n' | build/rvtool "$tmp/fits.elf" --run 2>&1) || status=$?
[ "$status" -eq 0 ] && [ "$got" = "1" ] || { echo "FAIL riscv addOr 2^64 1: want exit 0 and 1, got exit $status: $got"; fail=$((fail + 1)); }
status=0
got=$(build/rvtool "$tmp/entries.elf" --no-hint 2>&1) || status=$?
[ "$status" -eq 0 ] && [ "$got" = "status 2" ] || { echo "FAIL riscv H1 --no-hint: want exit 0 and status 2, got exit $status: $got"; fail=$((fail + 1)); }
status=0
got=$(build/rvtool "$tmp/entries.elf" --raw-hint 6300000000000000 2>&1) || status=$?
[ "$status" -eq 0 ] && [ "$got" = "status 2" ] || { echo "FAIL riscv H1 --raw-hint 99: want exit 0 and status 2, got exit $status: $got"; fail=$((fail + 1)); }
status=0
got=$(printf 'pick 2\n' | build/rvtool "$tmp/entries.elf" --run 2>&1) || status=$?
[ "$status" -eq 0 ] && [ "$got" = "status 2" ] || { echo "FAIL riscv H1 pick 2: want exit 0 and status 2, got exit $status: $got"; fail=$((fail + 1)); }

# S8 U3 (Q-S8-4 (a)): zkcore deterministic rewrite-core spot checks under rvtool.
zkchecks=0
while read -r zk_want zk_call; do
  status=0
  zk_got=$(printf '%s\n' "$zk_call" | build/rvtool "$tmp/zkcore.elf" --run 2>&1) || status=$?
  zkchecks=$((zkchecks + 1))
  [ "$status" -eq 0 ] && [ "$zk_got" = "$zk_want" ] || { echo "FAIL zkcore $zk_call: want $zk_want, got exit $status: $zk_got"; fail=$((fail + 1)); }
done <<'EOF'
3933078508 hash2 1 2
1976749183 hash4 3
11 topAt 3 0 0
40 topAt 3 1 0
70 topAt 3 2 0
0 topAt 1 1 0
70 topAt 3 0 65535
5514799598849 splice 1 43981
0 checkSplice 1 43981
2 checkMid 1 43981
1 checkOff 1 43981
0 checkSplice 4 65535
2 checkMid 4 65535
1 checkOff 4 65535
EOF
echo "riscv zkcore checks: $zkchecks checked"

# S8 U2/U4: --riscv IR refusals (exit 1, no output written), deterministic ELF64
# byte pins, 71 rvtool bad rows (test/rvcheck/expect.txt + 8 CLI/file rows),
# and rvchecktool (28 in-process + 2 --cli rows).
rvrefusals=0
rv_refuse_lower() {
  rv_rf="$1"
  rv_rw="$2"
  rv_ro="$tmp/rv-refuse.elf"
  rm -f "$rv_ro"
  status=0
  build/langc --kit build "$rv_rf" --riscv -o "$rv_ro" 2>"$tmp/rv.err" || status=$?
  first=$(head -n 1 "$tmp/rv.err")
  case "$status:$first" in
    "1:langc: $rv_rw"*)
      [ ! -e "$rv_ro" ] || { echo "FAIL riscv refusal $rv_rf: writer created output file"; fail=$((fail + 1)); } ;;
    *) echo "FAIL riscv refusal $rv_rf: want exit 1 and $rv_rw, got $status: $first"; fail=$((fail + 1)) ;;
  esac
  rvrefusals=$((rvrefusals + 1))
}
rv_refuse_lower test/ir/closure.lang "REFUSE_RUNTIME_CLOSURE: bad: "
rv_refuse_lower test/ir/base-sim.lang "REFUSE_LOWER: score: the Wasm host does not lower a Real, Vec or base-signature operation"
rv_refuse_lower test/ir/tree.lang "REFUSE_RUNTIME_TREE: tips: "
rv_refuse_lower test/ir/spine.lang "REFUSE_LOWER: trapHead: heap use has no static bound"
rv_refuse_lower test/ir/lazy.lang "REFUSE_LOWER: lazy: heap use has no static bound"
rv_refuse_lower test/ir/hop.lang "REFUSE_LOWER: hopDepth: a recursive fold over a block of families"
rv_refuse_lower test/ir/zkloop.lang "REFUSE_LOWER: zkLoop: heap use has no static bound"
echo "riscv refusals: $rvrefusals checked"

rvmis=0
for rvspec in \
  "natops.elf:test/ir/natops.lang:993d809a8068676cbc96e6002dccfbee7f999e4b442b061ea333402121e724d3" \
  "algebra.elf:examples/algebra.lang:0e3c843057b7571c6e7c26648f939170151bbeb44d0513e81b0d7d2259797781"
do
  rvfile=${rvspec%%:*}
  rvrest=${rvspec#*:}
  rvsrc=${rvrest%%:*}
  rvwant=${rvrest#*:}
  rvout2="$tmp/${rvfile%.elf}-2.elf"
  rm -f "$rvout2"
  status=0
  build/langc $(difkit "$rvsrc") build "$rvsrc" --riscv -o "$rvout2" 2>"$tmp/rvb.err" || status=$?
  rvgot=""
  if [ -f "$tmp/$rvfile" ]; then
    rvgot=$(shasum -a 256 "$tmp/$rvfile" | cut -c1-64)
  fi
  if [ "$status" -ne 0 ] || [ ! -f "$tmp/$rvfile" ] || [ ! -f "$rvout2" ] || ! cmp -s "$tmp/$rvfile" "$rvout2" || [ "$rvgot" != "$rvwant" ]; then
    echo "FAIL riscv bytes $rvfile: build2=$status want $rvwant, got ${rvgot:-missing}"
    fail=$((fail + 1))
    rvmis=$((rvmis + 1))
  fi
done
echo "riscv bytes: 2 outputs pinned, $rvmis mismatches"

rvbad=0
while read -r rv_name rv_off rv_oct rv_mode rv_want rv_arg; do
  cp "$tmp/natops.elf" "$tmp/rv-mut.elf"
  printf "$rv_oct" | dd of="$tmp/rv-mut.elf" bs=1 seek="$rv_off" conv=notrunc 2>/dev/null
  status=0
  if [ -n "$rv_arg" ]; then
    build/rvtool "$tmp/rv-mut.elf" "--$rv_mode" "$rv_arg" >"$tmp/rvm.out" 2>"$tmp/rvm.err" || status=$?
  else
    build/rvtool "$tmp/rv-mut.elf" "--$rv_mode" >"$tmp/rvm.out" 2>"$tmp/rvm.err" || status=$?
  fi
  first=$(head -n 1 "$tmp/rvm.err")
  case "$status:$first" in
    "1:rvtool: $rv_want: "*) ;;
    *) echo "FAIL riscv bad $rv_name: want exit 1 $rv_want, got $status: $first"; fail=$((fail + 1)) ;;
  esac
  rvbad=$((rvbad + 1))
done <test/rvcheck/expect.txt

rv_bad_check() {
  rv_blabel="$1"
  rv_bwant_rc="$2"
  rv_bwant_code="$3"
  shift 3
  status=0
  "$@" >"$tmp/rvm.out" 2>"$tmp/rvm.err" || status=$?
  first=$(head -n 1 "$tmp/rvm.err")
  case "$status:$first" in
    "$rv_bwant_rc:rvtool: $rv_bwant_code: "*) ;;
    *) echo "FAIL riscv bad $rv_blabel: want exit $rv_bwant_rc $rv_bwant_code, got $status: $first"; fail=$((fail + 1)) ;;
  esac
  rvbad=$((rvbad + 1))
}

printf 'short' >"$tmp/rv-short.elf"
rv_bad_check short-file 1 RV_ELF build/rvtool "$tmp/rv-short.elf" --check
rv_bad_check non-elf 1 RV_ELF build/rvtool test/rvtool.c --check
rv_bad_check usage-no-mode 2 USAGE build/rvtool "$tmp/natops.elf"
rv_bad_check usage-bad-hex 2 USAGE build/rvtool "$tmp/natops.elf" --raw-hint 0g
rv_bad_check usage-odd-hex 2 USAGE build/rvtool "$tmp/natops.elf" --raw-hint 0
rv_bad_check usage-missing-file 2 USAGE build/rvtool "$tmp/no-such-rv-file.elf" --check

printf 'nosuch 1\n' >"$tmp/rv-bad-in.txt"
status=0
build/rvtool "$tmp/natops.elf" --run <"$tmp/rv-bad-in.txt" >"$tmp/rvm.out" 2>"$tmp/rvm.err" || status=$?
first=$(head -n 1 "$tmp/rvm.err")
case "$status:$first" in
  "2:rvtool: USAGE: "*) ;;
  *) echo "FAIL riscv bad usage-unknown-entry: want exit 2 USAGE, got $status: $first"; fail=$((fail + 1)) ;;
esac
rvbad=$((rvbad + 1))

printf 'addOr abc\n' >"$tmp/rv-bad-in.txt"
status=0
build/rvtool "$tmp/natops.elf" --run <"$tmp/rv-bad-in.txt" >"$tmp/rvm.out" 2>"$tmp/rvm.err" || status=$?
first=$(head -n 1 "$tmp/rvm.err")
case "$status:$first" in
  "2:rvtool: USAGE: "*) ;;
  *) echo "FAIL riscv bad usage-bad-arg: want exit 2 USAGE, got $status: $first"; fail=$((fail + 1)) ;;
esac
rvbad=$((rvbad + 1))

if [ "$rvbad" -ne 71 ]; then
  echo "FAIL riscv bad rows: expected 71, got $rvbad"
  fail=$((fail + 1))
fi
echo "riscv bad rows: $rvbad checked"

status=0
got=$(build/rvchecktool 2>&1) || status=$?
rvokrows=$(printf '%s\n' "$got" | rg -c '^ok ' || echo 0)
last=$(printf '%s\n' "$got" | tail -n 1)
if [ "$status" -ne 0 ] || [ "$rvokrows" -ne 28 ] || [ "$last" != "riscv check rows: 28 checked" ]; then
  echo "FAIL rvchecktool: exit $status, ok=$rvokrows ($last)"
  fail=$((fail + 1))
fi
echo "riscv check rows: $rvokrows checked"

status=0
got=$(GRAFT_RV_TEST_DIR="$tmp" build/rvchecktool --cli 2>&1) || status=$?
rvclirows=$(printf '%s\n' "$got" | rg -c '^ok ' || echo 0)
if [ "$status" -ne 0 ] || [ "$rvclirows" -ne 2 ]; then
  echo "FAIL rvchecktool --cli: exit $status, ok=$rvclirows ($got)"
  fail=$((fail + 1))
fi
echo "riscv cli rows: $rvclirows checked"

status=0
build/langc 2>/dev/null || status=$?
[ "$status" -eq 2 ] || { echo "FAIL usage: want exit 2, got $status"; fail=$((fail + 1)); }
status=0
build/langc --kit 2>/dev/null || status=$?
[ "$status" -eq 2 ] || { echo "FAIL usage --kit: want exit 2, got $status"; fail=$((fail + 1)); }
status=0
build/langc check "$tmp/missing.lang" 2>/dev/null || status=$?
[ "$status" -eq 2 ] || { echo "FAIL missing file: want exit 2, got $status"; fail=$((fail + 1)); }
# The SQLite probe: the engine builds with TinyCC, and the schema draft of
# docs/PLAN.md section 3 keeps one row in each table.
status=0
got=$(build/probe/sqlite-probe "$tmp/graft.db" 2>&1) || status=$?
case "$status:$got" in
  "0:PROBE OK "*" foreign_keys 1") echo "sqlite: $got" ;;
  *) echo "FAIL sqlite-probe: exit $status, $got"; fail=$((fail + 1)) ;;
esac

# Slice S3: codebase database, SHA-256 hashing, transactions, rehash,
# checker_hash invalidation, negative controls and all 8 query kinds.
storechecks=0

# S3 row 1: SHA-256 FIPS 180-4 vectors and empty root hash.
storechecks=$((storechecks + 1))
got=$(build/storetool kat 2>&1) || true
[ "$got" = "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" ] ||
  { echo "FAIL store kat: got '$got'"; fail=$((fail + 1)); }

# S3 row 2: alpha-equivalence and comment invariance; 1-symbol change moves pick only.
storechecks=$((storechecks + 1))
build/storetool hash test/db/base.lang >"$tmp/h-base.txt" 2>"$tmp/h.err"
build/storetool hash test/db/renamed.lang >"$tmp/h-ren.txt" 2>>"$tmp/h.err"
build/storetool hash test/db/changed.lang >"$tmp/h-chg.txt" 2>>"$tmp/h.err"
if ! cmp -s "$tmp/h-base.txt" "$tmp/h-ren.txt" || cmp -s "$tmp/h-base.txt" "$tmp/h-chg.txt" ||
  ! [ "$(head -n 2 "$tmp/h-base.txt")" = "$(head -n 2 "$tmp/h-chg.txt")" ]; then
  echo "FAIL store hash invariance"
  fail=$((fail + 1))
fi

# S3 row 3: foreign_keys ON, 31-byte hash CHECK, equiv kind, dangling FK, vector length CHECK.
storechecks=$((storechecks + 1))
status=0
got=$(build/storetool fk "$tmp/fk.db" 2>&1) || status=$?
[ "$status" -eq 0 ] && [ "$got" = "$(printf 'foreign_keys 1\nfk refused')" ] ||
  { echo "FAIL store fk: exit $status, got '$got'"; fail=$((fail + 1)); }

# S3 row 4: R1 / E-3 static scan: no abort, exit, _Exit or assert in src/db.
storechecks=$((storechecks + 1))
scan_rc=0
rg -n '\b(abort|exit|_Exit|assert)[[:space:]]*\(' src/db/ >/dev/null 2>"$tmp/scan.err" || scan_rc=$?
if [ "$scan_rc" -ne 1 ]; then
  echo "FAIL store static scan: rc=$scan_rc $(head -n 1 "$tmp/scan.err")"
  fail=$((fail + 1))
fi

query_hash() {
  _qh_out=$(build/langc query "$1" name "$2")
  _qh_val=$(printf '%s\n' "$_qh_out" | awk -F'"' '{print $12}')
  printf '%s\n' "$_qh_val" | rg -q '^[0-9a-f]{64}$'
  printf '%s' "$_qh_val"
}

# S3 row 5: multi-namespace add + export -> add round-trip identical hashes + dependency order.
storechecks=$((storechecks + 1))
status=0
out1=$(build/langc add "$tmp/rt1.db" test/db/base.lang 2>"$tmp/rt.err") || status=$?
out2=$(build/langc add "$tmp/rt1.db" test/db/order.lang 2>>"$tmp/rt.err") || status=$?
mkdir -p "$tmp/exp1"
out3=$(build/langc export "$tmp/rt1.db" "$tmp/exp1" 2>>"$tmp/rt.err") || status=$?
build/langc add "$tmp/rt2.db" "$tmp/exp1/base.lang" >/dev/null 2>>"$tmp/rt.err" || status=$?
build/langc add "$tmp/rt2.db" "$tmp/exp1/order.lang" >/dev/null 2>>"$tmp/rt.err" || status=$?
build/storetool dump "$tmp/rt1.db" >"$tmp/rt1.full"
build/storetool dump "$tmp/rt2.db" >"$tmp/rt2.full"
rg '^name ' "$tmp/rt1.full" >"$tmp/rt1.names"
rg '^name ' "$tmp/rt2.full" >"$tmp/rt2.names"
if [ "$status" -ne 0 ] || [ "$out3" != '{"namespaces":2,"names":5,"defs":5}' ] ||
  ! [ -f "$tmp/exp1/base.lang" ] || ! [ -f "$tmp/exp1/order.lang" ] ||
  ! cmp -s "$tmp/rt1.names" "$tmp/rt2.names"; then
  echo "FAIL store export round-trip: rc=$status out3='$out3'"
  fail=$((fail + 1))
fi

# S3 row 6: idempotent add gives 0 new defs/types/refs/names/repointed.
storechecks=$((storechecks + 1))
status=0
got=$(build/langc add "$tmp/rt1.db" test/db/base.lang 2>"$tmp/idem.err") || status=$?
[ "$status" -eq 0 ] &&
  [ "$got" = '{"verb":"add","ns":"base","defs":0,"types":0,"refs":0,"names":0,"repointed":0,"rehashed":0,"rechecked":0,"affected":[]}' ] ||
  { echo "FAIL store idempotent add: rc=$status got='$got'"; fail=$((fail + 1)); }

# S3 row 7: 1-row metadata rename (def hash unchanged, total_changes = 2) + 4 fault refusals + tx rollback.
storechecks=$((storechecks + 1))
cp "$tmp/rt1.db" "$tmp/ren.db"
swap_before=$(query_hash "$tmp/ren.db" base:swap)
build/storetool dump "$tmp/ren.db" >"$tmp/ren-pre.dump"
rg '^(def|ref|check) ' "$tmp/ren-pre.dump" >"$tmp/ren-pre.meta"
status=0
ren_ok=$(build/langc rename "$tmp/ren.db" base swap flipBit 2>"$tmp/ren.err") || status=$?
swap_after=$(query_hash "$tmp/ren.db" base:flipBit)
build/storetool dump "$tmp/ren.db" >"$tmp/ren-post.dump"
rg '^(def|ref|check) ' "$tmp/ren-post.dump" >"$tmp/ren-post.meta"
r_no=0; f_no=$(build/langc rename "$tmp/ren.db" base swap x 2>/dev/null) || r_no=$?
r_same=0; f_same=$(build/langc rename "$tmp/ren.db" base flipBit flipBit 2>/dev/null) || r_same=$?
r_taken=0; f_taken=$(build/langc rename "$tmp/ren.db" base flipBit pick 2>/dev/null) || r_taken=$?
r_bad=0; f_bad=$(build/langc rename "$tmp/ren.db" base flipBit def 2>/dev/null) || r_bad=$?
r_res=0; f_res=$(build/langc rename "$tmp/ren.db" base flipBit Nat 2>/dev/null) || r_res=$?
r_tx=0; tx_out=$(build/storetool tx "$tmp/ren.db" base flipBit flipBit2 2>&1) || r_tx=$?
if [ "$status" -ne 0 ] ||
  [ "$ren_ok" != '{"verb":"rename","ns":"base","names":1,"old":"swap","new":"flipBit","affected":["swap","flipBit"]}' ] ||
  [ "$swap_before" != "$swap_after" ] || ! cmp -s "$tmp/ren-pre.meta" "$tmp/ren-post.meta" ||
  [ "$r_no" -ne 1 ] || [ "$r_same" -ne 1 ] || [ "$r_taken" -ne 1 ] || [ "$r_bad" -ne 1 ] || [ "$r_res" -ne 1 ] ||
  [ "$r_tx" -ne 0 ] || ! printf '%s\n' "$tx_out" | rg -q '^tx after rc 0 changes 2$' ||
  ! printf '%s\n' "$f_no" | rg -q '"constraint":"no name"' ||
  ! printf '%s\n' "$f_same" | rg -q '"constraint":"same name"' ||
  ! printf '%s\n' "$f_taken" | rg -q '"constraint":"name taken"' ||
  ! printf '%s\n' "$f_bad" | rg -q '"constraint":"bad name"' ||
  ! printf '%s\n' "$f_res" | rg -q '"constraint":"bad name"'; then
  echo "FAIL store rename: rc=$status tx=$r_tx ren_ok='$ren_ok'"
  fail=$((fail + 1))
fi

# S3 row 8: same-type transitive dependent rehash (0 checker calls) + multi-namespace isolation + post-rehash export round-trip.
storechecks=$((storechecks + 1))
chash=$(build/checkerhashtool hex .)
cp test/db/chain.lang "$tmp/prog.lang"
cp test/db/chain.lang "$tmp/other.lang"
build/langc add "$tmp/rehash.db" "$tmp/prog.lang" >/dev/null
build/langc add "$tmp/rehash.db" "$tmp/other.lang" >/dev/null
p_quad_0=$(query_hash "$tmp/rehash.db" prog:quad)
o_quad_0=$(query_hash "$tmp/rehash.db" other:quad)
cp test/db/rehash-same.lang "$tmp/prog.lang"
status=0
rh_out=$(build/storetool checker-swap "$tmp/rehash.db" prog "$tmp/prog.lang" "$chash" 2>"$tmp/rh.err") || status=$?
p_quad_1=$(query_hash "$tmp/rehash.db" prog:quad)
o_quad_1=$(query_hash "$tmp/rehash.db" other:quad)
mkdir -p "$tmp/exp-rh"
build/langc export "$tmp/rehash.db" "$tmp/exp-rh" >/dev/null
build/langc add "$tmp/rehash-rt.db" "$tmp/exp-rh/prog.lang" >/dev/null
build/langc add "$tmp/rehash-rt.db" "$tmp/exp-rh/other.lang" >/dev/null
build/storetool dump "$tmp/rehash.db" >"$tmp/rh1.dump"
build/storetool dump "$tmp/rehash-rt.db" >"$tmp/rh2.dump"
rg '^name ' "$tmp/rh1.dump" >"$tmp/rh1.names"
rg '^name ' "$tmp/rh2.dump" >"$tmp/rh2.names"
if [ "$status" -ne 0 ] || [ "$p_quad_0" = "$p_quad_1" ] || [ "$o_quad_0" != "$o_quad_1" ] ||
  ! printf '%s\n' "$rh_out" | rg -q '"rehashed":2,"rechecked":0' ||
  ! printf '%s\n' "$rh_out" | rg -q '^recheck_calls 0$' ||
  ! cmp -s "$tmp/rh1.names" "$tmp/rh2.names"; then
  echo "FAIL store same-type rehash: rc=$status out='$rh_out'"
  fail=$((fail + 1))
fi

# S3 row 9: type-change rejection + ROLLBACK; then same-file update of all dependents accepted.
storechecks=$((storechecks + 1))
build/storetool dump "$tmp/rehash.db" >"$tmp/tc-pre.dump"
cp test/db/type-change.lang "$tmp/prog.lang"
r_tc=0; tc_out=$(build/langc add "$tmp/rehash.db" "$tmp/prog.lang" 2>"$tmp/tc.err") || r_tc=$?
build/storetool dump "$tmp/rehash.db" >"$tmp/tc-post.dump"
cp test/db/type-change-all.lang "$tmp/prog.lang"
r_tca=0; tca_out=$(build/langc add "$tmp/rehash.db" "$tmp/prog.lang" 2>>"$tmp/tc.err") || r_tca=$?
if [ "$r_tc" -ne 1 ] || ! cmp -s "$tmp/tc-pre.dump" "$tmp/tc-post.dump" ||
  ! printf '%s\n' "$tc_out" | rg -q '"constraint":"type change with dependents: twice","kind":"type constraint"' ||
  [ "$r_tca" -ne 0 ]; then
  echo "FAIL store type-change: r_tc=$r_tc r_tca=$r_tca out='$tc_out'"
  fail=$((fail + 1))
fi

# S3 row 10: type-alias breaking update re-checked, refused and rolled back.
storechecks=$((storechecks + 1))
cp test/db/alias-base.lang "$tmp/al.lang"
build/langc add "$tmp/alias.db" "$tmp/al.lang" >/dev/null
build/storetool dump "$tmp/alias.db" >"$tmp/al-pre.dump"
cp test/db/alias-break.lang "$tmp/al.lang"
r_al=0; al_out=$(build/langc add "$tmp/alias.db" "$tmp/al.lang" 2>"$tmp/al.err") || r_al=$?
build/storetool dump "$tmp/alias.db" >"$tmp/al-post.dump"
if [ "$r_al" -ne 1 ] || ! cmp -s "$tmp/al-pre.dump" "$tmp/al-post.dump" ||
  ! printf '%s\n' "$al_out" | rg -q '"fault":"add".*"name":"twUse","constraint":"re-check: TYPE_MISMATCH","kind":"definition"'; then
  echo "FAIL store type-alias break: rc=$r_al out='$al_out'"
  fail=$((fail + 1))
fi

# S3 row 11: checker_hash stored in checks + checkerhashtool list, header match and 1-byte sensitivity.
storechecks=$((storechecks + 1))
hhash=$(rg -o '0x([0-9a-f]{2})' -r '$1' build/checker_hash.h | tr -d '\n')
r_chl=0
build/checkerhashtool list >"$tmp/ch.list" 2>"$tmp/chl.err" || r_chl=$?
r_chm=0
make -s -f Makefile -f - print-checker-files >"$tmp/ch.make.raw" 2>"$tmp/chm.err" <<'EOF' || r_chm=$?
.PHONY: print-checker-files
print-checker-files:
	@printf '%s\n' $(CHECKER_FILES)
EOF
LC_ALL=C sort "$tmp/ch.make.raw" >"$tmp/ch.make"
(
  printf '%s\n' domain/domain.lang src/db/tree.c src/db/tree.h
  for f in src/front/*.[ch]; do
    case "$f" in src/front/lower.[ch]) ;; *) printf '%s\n' "$f" ;; esac
  done
) | LC_ALL=C sort >"$tmp/ch.want"
mkdir -p "$tmp/chcopy/domain" "$tmp/chcopy/src/front" "$tmp/chcopy/src/db"
cp domain/domain.lang "$tmp/chcopy/domain/"
cp src/front/*.[ch] "$tmp/chcopy/src/front/"
cp src/db/tree.[ch] "$tmp/chcopy/src/db/"
ch_same=$(build/checkerhashtool hex "$tmp/chcopy")
printf ' ' >>"$tmp/chcopy/src/front/eval.c"
ch_eval=$(build/checkerhashtool hex "$tmp/chcopy")
cp src/front/eval.c "$tmp/chcopy/src/front/eval.c"
printf ' ' >>"$tmp/chcopy/src/db/tree.c"
ch_tree=$(build/checkerhashtool hex "$tmp/chcopy")
cp src/db/tree.c "$tmp/chcopy/src/db/tree.c"
printf ' ' >>"$tmp/chcopy/domain/domain.lang"
ch_dom=$(build/checkerhashtool hex "$tmp/chcopy")
build/storetool dump "$tmp/rt1.db" >"$tmp/rt1.dump"
c_match=$(rg -c "^check [0-9a-f]{64} $chash typed ok$" "$tmp/rt1.dump" || echo 0)
c_total=$(rg -c '^check ' "$tmp/rt1.dump" || echo 0)
if [ "$r_chl" -ne 0 ] || [ "$r_chm" -ne 0 ] || ! cmp -s "$tmp/ch.list" "$tmp/ch.want" ||
  ! cmp -s "$tmp/ch.list" "$tmp/ch.make" ||
  [ "$chash" != "$hhash" ] || [ "$ch_same" != "$chash" ] ||
  [ "$ch_eval" = "$chash" ] || [ "$ch_tree" = "$chash" ] || [ "$ch_dom" = "$chash" ] ||
  [ "$c_match" -ne 5 ] || [ "$c_total" -ne 5 ]; then
  echo "FAIL store checker_hash: list=$r_chl make=$r_chm c=$c_match/$c_total"
  fail=$((fail + 1))
fi

# S3 row 12: checker_hash invalidation forces dependent re-check and writes new checks rows.
storechecks=$((storechecks + 1))
alt_chash="1111111111111111111111111111111111111111111111111111111111111111"
cp test/db/chain.lang "$tmp/inv.lang"
build/langc add "$tmp/inv.db" "$tmp/inv.lang" >/dev/null
inv_q0=$(build/langc query "$tmp/inv.db" name inv:quad | awk -F'"' '{print $12}')
v_old=$(build/storetool check-valid "$tmp/inv.db" "$inv_q0" "$chash")
v_new0=$(build/storetool check-valid "$tmp/inv.db" "$inv_q0" "$alt_chash")
cp test/db/rehash-same.lang "$tmp/inv.lang"
status=0
inv_out=$(build/storetool checker-swap "$tmp/inv.db" inv "$tmp/inv.lang" "$alt_chash" 2>"$tmp/inv.err") || status=$?
inv_q1=$(build/langc query "$tmp/inv.db" name inv:quad | awk -F'"' '{print $12}')
v_new1=$(build/storetool check-valid "$tmp/inv.db" "$inv_q1" "$alt_chash")
if [ "$status" -ne 0 ] || [ "$v_old" != "valid 1" ] || [ "$v_new0" != "valid 0" ] ||
  [ "$v_new1" != "valid 1" ] ||
  ! printf '%s\n' "$inv_out" | rg -q '"rehashed":0,"rechecked":2' ||
  ! printf '%s\n' "$inv_out" | rg -q '^recheck_calls 1$'; then
  echo "FAIL store checker_hash invalidation: rc=$status out='$inv_out'"
  fail=$((fail + 1))
fi

# S3 row 13: negative controls (Corrupt garbage, user_version 2, Full, Busy, trigger-blocked txlog ROLLBACK).
storechecks=$((storechecks + 1))
printf 'not a sqlite file at all\n' >"$tmp/garbage.db"
r_cg=0; cg_out=$(build/langc add "$tmp/garbage.db" test/db/base.lang 2>/dev/null) || r_cg=$?
build/storetool make-uv2 "$tmp/uv2.db"
r_uv=0; uv_out=$(build/langc add "$tmp/uv2.db" test/db/base.lang 2>/dev/null) || r_uv=$?
r_full=0; full_out=$(build/storetool full "$tmp/full.db" 2>&1) || r_full=$?
build/storetool dump "$tmp/rt1.db" >"$tmp/bt-pre.dump"
r_bt=0; bt_out=$(build/storetool block-txlog "$tmp/rt1.db" base test/db/changed.lang 2>/dev/null) || r_bt=$?
build/storetool dump "$tmp/rt1.db" >"$tmp/bt-post.dump"
build/langc add "$tmp/busy.db" test/db/base.lang >/dev/null
: >"$tmp/hold.out"
build/storetool hold "$tmp/busy.db" 2500 >"$tmp/hold.out" 2>"$tmp/hold.err" &
hold_pid=$!
tries=0
while [ "$tries" -lt 100 ] && ! rg -q '^held$' "$tmp/hold.out"; do
  sleep 0.05
  tries=$((tries + 1))
done
r_busy=0; busy_out=$(build/langc add "$tmp/busy.db" test/db/changed.lang 2>/dev/null) || r_busy=$?
wait "$hold_pid" || true
hold_pid=
if [ "$r_cg" -ne 1 ] || ! printf '%s\n' "$cg_out" | rg -q '"constraint":"Corrupt","kind":"db"' ||
  [ "$r_uv" -ne 1 ] || ! printf '%s\n' "$uv_out" | rg -q '"constraint":"Corrupt","kind":"db"' ||
  [ "$r_full" -ne 0 ] || [ "$full_out" != "full Full" ] ||
  [ "$r_bt" -ne 1 ] || ! cmp -s "$tmp/bt-pre.dump" "$tmp/bt-post.dump" ||
  ! printf '%s\n' "$bt_out" | rg -q '"kind":"db"' ||
  [ "$r_busy" -ne 1 ] || ! printf '%s\n' "$busy_out" | rg -q '"constraint":"Busy","kind":"db"'; then
  echo "FAIL store negative controls: cg=$r_cg uv=$r_uv full=$r_full bt=$r_bt busy=$r_busy"
  fail=$((fail + 1))
fi

# S3 row 14: all 8 query kinds (name, hash, refs, callers, dependents, type, find-by-signature, history) + faults.
storechecks=$((storechecks + 1))
build/langc add "$tmp/q.db" test/db/chain.lang >/dev/null
q_swaph=$(build/langc query "$tmp/q.db" name swap | awk -F'"' '{print $12}')
q_twiceh=$(build/langc query "$tmp/q.db" name chain:twice | awk -F'"' '{print $12}')
q_swaph_up=$(printf '%s' "$q_swaph" | tr 'a-f' 'A-F')
q_hash=$(build/langc query "$tmp/q.db" hash "$q_swaph_up")
q_typeh=$(printf '%s' "$q_hash" | awk -F'"' '{print $12}')
q_refs=$(build/langc query "$tmp/q.db" refs "$q_twiceh")
q_callers=$(build/langc query "$tmp/q.db" callers "$q_swaph")
q_deps=$(build/langc query "$tmp/q.db" dependents "$q_swaph")
q_type=$(build/langc query "$tmp/q.db" type "$q_swaph")
q_sig1=$(build/langc query "$tmp/q.db" find-by-signature "Sum Unit Unit -> Sum Unit Unit")
q_sig2=$(build/langc query "$tmp/q.db" find-by-signature "$q_typeh")
build/langc rename "$tmp/q.db" chain quad quad2 >/dev/null
q_hist_all_out=$(build/langc query "$tmp/q.db" history)
q_hist_one_out=$(build/langc query "$tmp/q.db" history quad2)
q_hist_ns_out=$(build/langc query "$tmp/q.db" history chain:quad)
q_hist_all=$(printf '%s\n' "$q_hist_all_out" | rg -c '^\{"id":' || echo 0)
q_hist_one=$(printf '%s\n' "$q_hist_one_out" | rg -c '^\{"id":' || echo 0)
q_hist_ns=$(printf '%s\n' "$q_hist_ns_out" | rg -c '^\{"id":' || echo 0)
rq_nm=0; fq_nm=$(build/langc query "$tmp/q.db" name nosuch 2>/dev/null) || rq_nm=$?
rq_bh=0; fq_bh=$(build/langc query "$tmp/q.db" hash deadbeef 2>/dev/null) || rq_bh=$?
rq_nd=0; fq_nd=$(build/langc query "$tmp/q.db" hash 0000000000000000000000000000000000000000000000000000000000000000 2>/dev/null) || rq_nd=$?
rq_nt=0; fq_nt=$(build/langc query "$tmp/q.db" type "$q_typeh" 2>/dev/null) || rq_nt=$?
rq_bs=0; fq_bs=$(build/langc query "$tmp/q.db" find-by-signature "def x" 2>/dev/null) || rq_bs=$?
rq_uk=0; build/langc query "$tmp/q.db" nosuchkind x 2>/dev/null || rq_uk=$?
rq_ma=0; build/langc query "$tmp/q.db" name 2>/dev/null || rq_ma=$?
if [ "$(printf '%s\n' "$q_refs" | rg -c '"name":' || echo 0)" -ne 2 ] ||
  [ "$(printf '%s\n' "$q_callers" | rg -c '"name":"twice"' || echo 0)" -ne 1 ] ||
  [ "$(printf '%s\n' "$q_callers" | rg -c '"name":' || echo 0)" -ne 1 ] ||
  [ "$(printf '%s\n' "$q_deps" | rg -c '"name":' || echo 0)" -ne 2 ] ||
  ! printf '%s\n' "$q_type" | rg -q '"type_text":"Sum Unit Unit -> Sum Unit Unit"' ||
  [ "$q_sig1" != "$q_sig2" ] || [ "$(printf '%s\n' "$q_sig1" | rg -c '"name":' || echo 0)" -ne 3 ] ||
  [ "$q_hist_all" -ne 2 ] || [ "$q_hist_one" -ne 1 ] || [ "$q_hist_ns" -ne 2 ] ||
  [ "$rq_nm" -ne 1 ] || ! printf '%s\n' "$fq_nm" | rg -q '"constraint":"no name"' ||
  [ "$rq_bh" -ne 1 ] || ! printf '%s\n' "$fq_bh" | rg -q '"constraint":"bad hash"' ||
  [ "$rq_nd" -ne 1 ] || ! printf '%s\n' "$fq_nd" | rg -q '"constraint":"no def"' ||
  [ "$rq_nt" -ne 1 ] || ! printf '%s\n' "$fq_nt" | rg -q '"constraint":"no type"' ||
  [ "$rq_bs" -ne 1 ] || ! printf '%s\n' "$fq_bs" | rg -q '"constraint":"bad signature"' ||
  [ "$rq_uk" -ne 2 ] || [ "$rq_ma" -ne 2 ]; then
  echo "FAIL store query: all=$q_hist_all one=$q_hist_one ns=$q_hist_ns uk=$rq_uk ma=$rq_ma"
  fail=$((fail + 1))
fi

# S3 row 15: review regressions (soundness recheck, hash swap, non-typed checks,
# alias recheck, tree/export round-trips, empty export dir, rename nonexistent DB,
# file-level parse fault name, checkerhashtool empty args).
storechecks=$((storechecks + 1))
r_rev=0; rev_out=$(build/storetool review "$tmp" 2>"$tmp/rev.err") || r_rev=$?
r_ed=0; build/langc export "$tmp/rt1.db" "" >/dev/null 2>/dev/null || r_ed=$?
r_rn=0; rn_out=$(build/langc rename "$tmp/no-such-db.db" base swap x 2>/dev/null) || r_rn=$?
printf 'bad syntax\n' >"$tmp/badsyn.lang"
r_bsyn=0; bsyn_out=$(build/langc add "$tmp/rt1.db" "$tmp/badsyn.lang" 2>/dev/null) || r_bsyn=$?
r_che=0; build/checkerhashtool hex "" >/dev/null 2>/dev/null || r_che=$?
if [ "$r_rev" -ne 0 ] || [ "$rev_out" != "review regressions ok" ] ||
  [ "$r_ed" -ne 2 ] || [ "$r_rn" -ne 1 ] || [ -e "$tmp/no-such-db.db" ] ||
  ! printf '%s\n' "$rn_out" | rg -q '"kind":"db"' ||
  [ "$r_bsyn" -ne 1 ] || ! printf '%s\n' "$bsyn_out" | rg -q '"name":"","constraint":"' ||
  [ "$r_che" -ne 2 ]; then
  echo "FAIL store review regressions: rev=$r_rev($(cat "$tmp/rev.err")) ed=$r_ed rn=$r_rn bsyn=$r_bsyn che=$r_che"
  fail=$((fail + 1))
fi

# S4 row 16: export -> add round-trip of S4 base-signature programs (guest and kit)
# and verification that checks.checker_hash matches the rebuilt checker_hash.
storechecks=$((storechecks + 1))
mkdir -p "$tmp/s4-exp" "$tmp/s4-kexp"
r_s4a=0; build/langc add "$tmp/s4.db" examples/base-signature.lang >"$tmp/s4a.out" 2>"$tmp/s4a.err" || r_s4a=$?
r_s4e=0; build/langc export "$tmp/s4.db" "$tmp/s4-exp" >"$tmp/s4e.out" 2>"$tmp/s4e.err" || r_s4e=$?
r_s4b=0; build/langc add "$tmp/s4-rt.db" "$tmp/s4-exp/base-signature.lang" >"$tmp/s4b.out" 2>"$tmp/s4b.err" || r_s4b=$?
r_s4ka=0; build/langc --kit add "$tmp/s4k.db" examples/sim-bounds.lang >"$tmp/s4ka.out" 2>"$tmp/s4ka.err" || r_s4ka=$?
r_s4ke=0; build/langc --kit export "$tmp/s4k.db" "$tmp/s4-kexp" >"$tmp/s4ke.out" 2>"$tmp/s4ke.err" || r_s4ke=$?
r_s4kb=0; build/langc --kit add "$tmp/s4k-rt.db" "$tmp/s4-kexp/sim-bounds.lang" >"$tmp/s4kb.out" 2>"$tmp/s4kb.err" || r_s4kb=$?
build/storetool dump "$tmp/s4.db" >"$tmp/s4.dump"
build/storetool dump "$tmp/s4-rt.db" >"$tmp/s4-rt.dump"
build/storetool dump "$tmp/s4k.db" >"$tmp/s4k.dump"
build/storetool dump "$tmp/s4k-rt.db" >"$tmp/s4k-rt.dump"
rg '^name ' "$tmp/s4.dump" >"$tmp/s4.names"
rg '^name ' "$tmp/s4-rt.dump" >"$tmp/s4-rt.names"
rg '^name ' "$tmp/s4k.dump" >"$tmp/s4k.names"
rg '^name ' "$tmp/s4k-rt.dump" >"$tmp/s4k-rt.names"
s4_c_match=$(rg -c "^check [0-9a-f]{64} $chash typed ok$" "$tmp/s4.dump" || echo 0)
s4_c_total=$(rg -c '^check ' "$tmp/s4.dump" || echo 0)
s4k_c_match=$(rg -c "^check [0-9a-f]{64} $chash typed ok$" "$tmp/s4k.dump" || echo 0)
s4k_c_total=$(rg -c '^check ' "$tmp/s4k.dump" || echo 0)
if [ "$r_s4a" -ne 0 ] || [ "$r_s4e" -ne 0 ] || [ "$r_s4b" -ne 0 ] ||
  [ "$r_s4ka" -ne 0 ] || [ "$r_s4ke" -ne 0 ] || [ "$r_s4kb" -ne 0 ] ||
  ! cmp -s "$tmp/s4.names" "$tmp/s4-rt.names" ||
  ! cmp -s "$tmp/s4k.names" "$tmp/s4k-rt.names" ||
  [ "$s4_c_total" -eq 0 ] || [ "$s4_c_match" -ne "$s4_c_total" ] ||
  [ "$s4k_c_total" -eq 0 ] || [ "$s4k_c_match" -ne "$s4k_c_total" ]; then
  echo "FAIL store S4 roundtrip: g=($r_s4a,$r_s4e,$r_s4b) k=($r_s4ka,$r_s4ke,$r_s4kb) c=$s4_c_match/$s4_c_total kc=$s4k_c_match/$s4k_c_total"
  fail=$((fail + 1))
fi

# S5 row 17: R1 static scan of src/model/: zero abort, exit, _Exit, assert,
# float, double, strtod, strtof, getenv or raise.
storechecks=$((storechecks + 1))
scan_m=0
rg -n '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' src/model/ >/dev/null 2>"$tmp/scan-m.err" || scan_m=$?
if [ "$scan_m" -ne 1 ]; then
  echo "FAIL store S5 model static scan: rc=$scan_m $(head -n 1 "$tmp/scan-m.err")"
  fail=$((fail + 1))
fi

# S5 row 18: pinned prompt template hashes (Q-S5-1 (a)).
storechecks=$((storechecks + 1))
h_emb=$(shasum -a 256 models/coderankembed.prompt | awk '{print $1}')
h_app=$(shasum -a 256 models/fastapply.prompt | awk '{print $1}')
if [ "$h_emb" != "e64d3adb9a1dd8048a8b64ec5499edd0fd19cbdd41333555055be6e54c0599ca" ] ||
  [ "$h_app" != "c9efad384642559bad7ed24536aa4afcd86ad66556f0daaf13ea10f6cbc5de49" ]; then
  echo "FAIL store S5 template hashes: emb=$h_emb app=$h_app"
  fail=$((fail + 1))
fi

# S5 row 19: deterministic fault-injected HTTP shims, embed L2 quantize,
# FastApply L2 boundary check/fallback, vectors round-trip and embed lookup.
storechecks=$((storechecks + 1))
r_mt=0
mt_out=$(build/modeltool . "$tmp/s5-model.db" 2>"$tmp/mt.err") || r_mt=$?
if [ "$r_mt" -ne 0 ] || ! printf '%s\n' "$mt_out" | rg -q '^modeltool: [0-9]+ checks, 0 failed$'; then
  echo "FAIL store S5 modeltool: rc=$r_mt out='$mt_out' err='$(head -n 1 "$tmp/mt.err")'"
  fail=$((fail + 1))
fi

# S5 row 20: langc CLI stored-vector eval (--db) and add --embed-url refusal.
storechecks=$((storechecks + 1))
cat >"$tmp/s5-cli.lang" <<'EOF'
def sz1 : Size := szS sz0
def sz2 : Size := szS sz1
def a0 : Code := codeAtom sz0
def a1 : Code := codeAtom sz1
def a2 : Code := codeAtom sz2
def seqLeft : Code := codeNode (codeNode a0 a1) a2
def seqRight : Code := codeNode a0 (codeNode a1 a2)
def vLeft : Vec := embed seqLeft
def vRight : Vec := embed seqRight
def vUnstored : Vec := embed (codeNode a2 a0)
EOF
r_e1=0; e_stub=$(build/langc eval "$tmp/s5-cli.lang" vLeft 2>"$tmp/e1.err") || r_e1=$?
r_e2=0; e_db_l=$(build/langc eval --db "$tmp/s5-model.db" "$tmp/s5-cli.lang" vLeft 2>"$tmp/e2.err") || r_e2=$?
r_e3=0; e_db_r=$(build/langc eval --db "$tmp/s5-model.db" "$tmp/s5-cli.lang" vRight 2>"$tmp/e3.err") || r_e3=$?
r_e4=0; e_st_u=$(build/langc eval "$tmp/s5-cli.lang" vUnstored 2>"$tmp/e4.err") || r_e4=$?
r_e5=0; e_db_u=$(build/langc eval --db "$tmp/s5-model.db" "$tmp/s5-cli.lang" vUnstored 2>"$tmp/e5.err") || r_e5=$?
r_bad=0; bad_out=$(build/langc add "$tmp/s5-bad.db" "$tmp/s5-cli.lang" --embed-url https://127.0.0.1:11434 2>"$tmp/ebad.err") || r_bad=$?
if [ "$r_e1" -ne 0 ] || [ "$r_e2" -ne 0 ] || [ "$r_e3" -ne 0 ] ||
  [ "$r_e4" -ne 0 ] || [ "$r_e5" -ne 0 ] ||
  [ "$e_db_l" = "$e_stub" ] || [ "$e_db_l" != "$e_db_r" ] ||
  [ "$e_db_u" != "$e_st_u" ] ||
  ! printf '%s\n' "$e_db_l" | rg -q '^vecBits v0000000066664ccc' ||
  [ "$r_bad" -ne 1 ] || [ -e "$tmp/s5-bad.db" ] ||
  ! printf '%s\n' "$bad_out" | rg -q '"kind":"model"'; then
  echo "FAIL store S5 CLI binding: rc=($r_e1,$r_e2,$r_e3,$r_e4,$r_e5,$r_bad) bad='$bad_out'"
  fail=$((fail + 1))
fi

# S6 row 21: L1 to L5 laws suite equiv classification (Path Code, Equiv, ua/Glue)
# and export -> add round-trip preserving both hashes and defs.kind = 'equiv'.
storechecks=$((storechecks + 1))
mkdir -p "$tmp/s6-laws-exp"
r_l1=0; build/langc add "$tmp/s6-laws.db" examples/laws-s6.lang >"$tmp/s6-l1.out" 2>"$tmp/s6-l1.err" || r_l1=$?
q_eq1=$(build/langc query "$tmp/s6-laws.db" name l5AssocEquiv)
q_eq2=$(build/langc query "$tmp/s6-laws.db" name l5KindEquiv)
q_eq3=$(build/langc query "$tmp/s6-laws.db" name l5KindUa)
q_eq4=$(build/langc query "$tmp/s6-laws.db" name l5CodeIdEquiv)
q_eq5=$(build/langc query "$tmp/s6-laws.db" name l5CodeUa)
q_tm1=$(build/langc query "$tmp/s6-laws.db" name a0)
r_l2=0; build/langc export "$tmp/s6-laws.db" "$tmp/s6-laws-exp" >"$tmp/s6-l2.out" 2>"$tmp/s6-l2.err" || r_l2=$?
r_l3=0; build/langc add "$tmp/s6-laws-rt.db" "$tmp/s6-laws-exp/laws-s6.lang" >"$tmp/s6-l3.out" 2>"$tmp/s6-l3.err" || r_l3=$?
build/storetool dump "$tmp/s6-laws.db" >"$tmp/s6-laws.dump"
build/storetool dump "$tmp/s6-laws-rt.db" >"$tmp/s6-laws-rt.dump"
rg '^(def|name) ' "$tmp/s6-laws.dump" >"$tmp/s6-laws.dn"
rg '^(def|name) ' "$tmp/s6-laws-rt.dump" >"$tmp/s6-laws-rt.dn"
if [ "$r_l1" -ne 0 ] || [ "$r_l2" -ne 0 ] || [ "$r_l3" -ne 0 ] ||
  ! printf '%s\n' "$q_eq1" | rg -q '"kind":"equiv"' ||
  ! printf '%s\n' "$q_eq2" | rg -q '"kind":"equiv"' ||
  ! printf '%s\n' "$q_eq3" | rg -q '"kind":"equiv"' ||
  ! printf '%s\n' "$q_eq4" | rg -q '"kind":"equiv"' ||
  ! printf '%s\n' "$q_eq5" | rg -q '"kind":"equiv"' ||
  ! printf '%s\n' "$q_tm1" | rg -q '"kind":"term"' ||
  ! cmp -s "$tmp/s6-laws.dn" "$tmp/s6-laws-rt.dn"; then
  echo "FAIL store S6 equiv roundtrip: rc=($r_l1,$r_l2,$r_l3) eq1=$q_eq1 eq2=$q_eq2 eq3=$q_eq3"
  fail=$((fail + 1))
fi

# S6 row 22: CLI atomic rewrite commit, txlog verb 'rewrite', checks.kind = 'law'
# rows under CHECKER_HASH, and export -> add hash stability after rewrite.
storechecks=$((storechecks + 1))
mkdir -p "$tmp/s6-rw-exp" "$tmp/s6-prop"
cat >"$tmp/rw.lang" <<'EOF'
def sz1 : Size := szS sz0
def sz2 : Size := szS sz1
def a0 : Code := codeAtom sz0
def a1 : Code := codeAtom sz1
def a2 : Code := codeAtom sz2
def target : Code := codeNode (codeNode a0 a1) a2
def wrap : Code := codeNode target a0
def lawL1 : Path Vec (embed target) (embed (codeNode a0 (codeNode a1 a2))) := fun (i : I) => embed target
EOF
r_rwa=0; build/langc add "$tmp/s6-rw.db" "$tmp/rw.lang" >"$tmp/s6-rwa.out" 2>"$tmp/s6-rwa.err" || r_rwa=$?
build/storetool seed-vec "$tmp/s6-rw.db" rw target models/coderankembed.prompt 0 20000
build/storetool seed-vec "$tmp/s6-rw.db" rw a0 models/coderankembed.prompt 1 20000
build/storetool seed-vec "$tmp/s6-rw.db" rw wrap models/coderankembed.prompt 2 20000
cat >"$tmp/s6-prop/rw.lang" <<'EOF'
def target : Code := codeNode a0 (codeNode a1 a2)
EOF
r_rw=0; rw_out=$(build/langc rewrite "$tmp/s6-rw.db" "$tmp/s6-prop/rw.lang" --query target --k 1 2>"$tmp/s6-rw.err") || r_rw=$?
rw_th=$(build/langc query "$tmp/s6-rw.db" name rw:target | awk -F'"' '{print $12}')
rw_hist=$(build/langc query "$tmp/s6-rw.db" history target)
build/storetool dump "$tmp/s6-rw.db" >"$tmp/s6-rw.dump"
r_rwe=0; build/langc export "$tmp/s6-rw.db" "$tmp/s6-rw-exp" >"$tmp/s6-rwe.out" 2>"$tmp/s6-rwe.err" || r_rwe=$?
r_rwr=0; build/langc add "$tmp/s6-rw-rt.db" "$tmp/s6-rw-exp/rw.lang" >"$tmp/s6-rwr.out" 2>"$tmp/s6-rwr.err" || r_rwr=$?
build/storetool dump "$tmp/s6-rw-rt.db" >"$tmp/s6-rw-rt.dump"
rg '^name ' "$tmp/s6-rw.dump" >"$tmp/s6-rw.names"
rg '^name ' "$tmp/s6-rw-rt.dump" >"$tmp/s6-rw-rt.names"
if [ "$r_rwa" -ne 0 ] || [ "$r_rw" -ne 0 ] || [ "$r_rwe" -ne 0 ] || [ "$r_rwr" -ne 0 ] ||
  ! printf '%s\n' "$rw_out" | rg -q '"verb":"rewrite"' ||
  ! printf '%s\n' "$rw_out" | rg -q '"laws":[1-9]' ||
  ! printf '%s\n' "$rw_hist" | rg -q '"verb":"rewrite"' ||
  ! rg -q "^check $rw_th $chash law ok$" "$tmp/s6-rw.dump" ||
  ! cmp -s "$tmp/s6-rw.names" "$tmp/s6-rw-rt.names"; then
  echo "FAIL store S6 rewrite commit: rc=($r_rwa,$r_rw,$r_rwe,$r_rwr) out='$rw_out' err='$(head -n 1 "$tmp/s6-rw.err")'"
  fail=$((fail + 1))
fi

# S6 row 23: rewrite refusals and full ROLLBACK (not retrieved, type-breaking
# without dependent update, law violation rollback, block-txlog rollback, bad URL).
storechecks=$((storechecks + 1))
build/storetool dump "$tmp/s6-rw.db" >"$tmp/s6-pre.dump"
build/storetool seed-vec "$tmp/s6-rw.db" rw target models/coderankembed.prompt 0 20000
build/storetool dump "$tmp/s6-rw.db" >"$tmp/s6-pre.dump"
mkdir -p "$tmp/s6-r1" "$tmp/s6-r2" "$tmp/s6-r3" "$tmp/s6-r4"
printf 'def a0 : Code := codeLeaf\n' >"$tmp/s6-r1/rw.lang"
printf 'def target : Size := sz0\n' >"$tmp/s6-r2/rw.lang"
printf 'def target : Code := codeAtom sz2\n' >"$tmp/s6-r3/rw.lang"
cat >"$tmp/s6-r4/rw.lang" <<'EOF'
def sz1 : Size := szS sz0
def sz2 : Size := szS sz1
def a0 : Code := codeAtom sz0
def a1 : Code := codeAtom sz1
def a2 : Code := codeAtom sz2
def target : Code := codeNode (codeNode a0 a1) a2
EOF
r_nr=0; out_nr=$(build/langc rewrite "$tmp/s6-rw.db" "$tmp/s6-r1/rw.lang" --query target --k 1 2>/dev/null) || r_nr=$?
r_tb=0; out_tb=$(build/langc rewrite "$tmp/s6-rw.db" "$tmp/s6-r2/rw.lang" --query target --k 1 2>/dev/null) || r_tb=$?
r_lv=0; out_lv=$(build/langc rewrite "$tmp/s6-rw.db" "$tmp/s6-r3/rw.lang" --query target --k 1 2>/dev/null) || r_lv=$?
r_rb=0; out_rb=$(build/storetool rewrite-block "$tmp/s6-rw.db" rw target "$tmp/s6-r4/rw.lang" 2>/dev/null) || r_rb=$?
r_bu=0; out_bu=$(build/langc rewrite "$tmp/s6-rw.db" "$tmp/s6-prop/rw.lang" --query target --k 1 --apply-url https://127.0.0.1:11434 2>/dev/null) || r_bu=$?
r_us=0; build/langc rewrite "$tmp/s6-rw.db" "$tmp/s6-prop/rw.lang" --query target 2>/dev/null || r_us=$?
build/storetool dump "$tmp/s6-rw.db" >"$tmp/s6-post.dump"
if [ "$r_nr" -ne 1 ] || ! printf '%s\n' "$out_nr" | rg -q '"constraint":"not retrieved","kind":"definition"' ||
  [ "$r_tb" -ne 1 ] || ! printf '%s\n' "$out_tb" | rg -q '"kind":"type constraint"' ||
  [ "$r_lv" -ne 1 ] || ! printf '%s\n' "$out_lv" | rg -q '"name":"lawL1","constraint":"re-check: PATH_END","kind":"law"' ||
  [ "$r_rb" -ne 1 ] || ! printf '%s\n' "$out_rb" | rg -q '"fault":"rewrite".*"kind":"db"' ||
  [ "$r_bu" -ne 1 ] || ! printf '%s\n' "$out_bu" | rg -q '"kind":"model"' ||
  [ "$r_us" -ne 2 ] ||
  ! cmp -s "$tmp/s6-pre.dump" "$tmp/s6-post.dump"; then
  echo "FAIL store S6 rewrite refusals: rc=($r_nr,$r_tb,$r_lv,$r_rb,$r_bu,$r_us) nr='$out_nr' tb='$out_tb' lv='$out_lv' rb='$out_rb'"
  fail=$((fail + 1))
fi

# S6 row 24: L4 two sequential rewrites equal one composed rewrite (hashes and txlog root_hash).
storechecks=$((storechecks + 1))
mkdir -p "$tmp/s6-c1" "$tmp/s6-c2" "$tmp/s6-cb"
cat >"$tmp/comp.lang" <<'EOF'
def sz1 : Size := szS sz0
def sz2 : Size := szS sz1
def a0 : Code := codeAtom sz0
def a1 : Code := codeAtom sz1
def a2 : Code := codeAtom sz2
def x : Code := a0
def y : Code := a1
def pairXY : Code := codeNode x y
EOF
build/langc add "$tmp/s6-seq.db" "$tmp/comp.lang" >/dev/null
build/langc add "$tmp/s6-cmp.db" "$tmp/comp.lang" >/dev/null
build/storetool seed-vec "$tmp/s6-seq.db" comp x models/coderankembed.prompt 0 20000
build/storetool seed-vec "$tmp/s6-seq.db" comp y models/coderankembed.prompt 0 15000
build/storetool seed-vec "$tmp/s6-cmp.db" comp x models/coderankembed.prompt 0 20000
build/storetool seed-vec "$tmp/s6-cmp.db" comp y models/coderankembed.prompt 0 15000
printf 'def x : Code := a2\n' >"$tmp/s6-c1/comp.lang"
printf 'def y : Code := a0\n' >"$tmp/s6-c2/comp.lang"
printf 'def x : Code := a2\ndef y : Code := a0\n' >"$tmp/s6-cb/comp.lang"
r_sq1=0; build/langc rewrite "$tmp/s6-seq.db" "$tmp/s6-c1/comp.lang" --query x --k 2 >/dev/null 2>"$tmp/s6-sq1.err" || r_sq1=$?
r_sq2=0; build/langc rewrite "$tmp/s6-seq.db" "$tmp/s6-c2/comp.lang" --query y --k 2 >/dev/null 2>"$tmp/s6-sq2.err" || r_sq2=$?
r_cmp=0; build/langc rewrite "$tmp/s6-cmp.db" "$tmp/s6-cb/comp.lang" --query x --k 2 >/dev/null 2>"$tmp/s6-cmp.err" || r_cmp=$?
build/storetool dump "$tmp/s6-seq.db" >"$tmp/s6-seq.dump"
build/storetool dump "$tmp/s6-cmp.db" >"$tmp/s6-cmp.dump"
rg '^name ' "$tmp/s6-seq.dump" >"$tmp/s6-seq.names"
rg '^name ' "$tmp/s6-cmp.dump" >"$tmp/s6-cmp.names"
seq_root=$(rg '^tx ' "$tmp/s6-seq.dump" | tail -n 1 | awk '{print $3}')
cmp_root=$(rg '^tx ' "$tmp/s6-cmp.dump" | tail -n 1 | awk '{print $3}')
seq_rw_tx=$(rg -c '^tx .*"verb":"rewrite"' "$tmp/s6-seq.dump" || echo 0)
cmp_rw_tx=$(rg -c '^tx .*"verb":"rewrite"' "$tmp/s6-cmp.dump" || echo 0)
if [ "$r_sq1" -ne 0 ] || [ "$r_sq2" -ne 0 ] || [ "$r_cmp" -ne 0 ] ||
  [ "$seq_rw_tx" -ne 2 ] || [ "$cmp_rw_tx" -ne 1 ] ||
  [ -z "$seq_root" ] || [ "$seq_root" != "$cmp_root" ] ||
  ! cmp -s "$tmp/s6-seq.names" "$tmp/s6-cmp.names"; then
  echo "FAIL store S6 L4 sequential rewrite composition: rc=($r_sq1,$r_sq2,$r_cmp) tx=($seq_rw_tx,$cmp_rw_tx) roots=($seq_root,$cmp_root)"
  fail=$((fail + 1))
fi

# S6 row 25: R1 static scan of src/db/: zero abort, exit, _Exit, assert,
# float, double, strtod, strtof, getenv or raise.
storechecks=$((storechecks + 1))
scan_db=0
rg -n '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' src/db/ >/dev/null 2>"$tmp/scan-db.err" || scan_db=$?
if [ "$scan_db" -ne 1 ]; then
  echo "FAIL store S6 db static scan: rc=$scan_db $(head -n 1 "$tmp/scan-db.err")"
  fail=$((fail + 1))
fi

# S7 row 26: --txn dry-run emit (deterministic bytes, DB unchanged) + apply-txn
# atomic commit matching direct rewrite DB state and post root_hash.
storechecks=$((storechecks + 1))
mkdir -p "$tmp/s7-prop" "$tmp/s7-noop" "$tmp/s7-exp"
cp "$tmp/rw.lang" "$tmp/s7-rw.lang"
build/langc add "$tmp/s7-direct.db" "$tmp/rw.lang" >/dev/null
build/langc add "$tmp/s7-txn.db" "$tmp/rw.lang" >/dev/null
build/storetool seed-vec "$tmp/s7-direct.db" rw target models/coderankembed.prompt 0 20000
build/storetool seed-vec "$tmp/s7-direct.db" rw a0 models/coderankembed.prompt 1 20000
build/storetool seed-vec "$tmp/s7-txn.db" rw target models/coderankembed.prompt 0 20000
build/storetool seed-vec "$tmp/s7-txn.db" rw a0 models/coderankembed.prompt 1 20000
printf 'def target : Code := codeNode a0 (codeNode a1 a2)\n' >"$tmp/s7-prop/rw.lang"
printf 'def target : Code := codeNode (codeNode a0 a1) a2\n' >"$tmp/s7-noop/rw.lang"
build/storetool dump "$tmp/s7-txn.db" >"$tmp/s7-pre.dump"
r_t1=0; build/langc rewrite "$tmp/s7-txn.db" "$tmp/s7-prop/rw.lang" --query target --k 1 --txn "$tmp/s7-1.txn" >"$tmp/s7-t1.out" 2>"$tmp/s7-t1.err" || r_t1=$?
r_t2=0; build/langc rewrite "$tmp/s7-txn.db" "$tmp/s7-prop/rw.lang" --query target --k 1 --txn "$tmp/s7-2.txn" >"$tmp/s7-t2.out" 2>"$tmp/s7-t2.err" || r_t2=$?
build/storetool dump "$tmp/s7-txn.db" >"$tmp/s7-dry.dump"
r_td=0; build/langc rewrite "$tmp/s7-direct.db" "$tmp/s7-prop/rw.lang" --query target --k 1 >"$tmp/s7-td.out" 2>"$tmp/s7-td.err" || r_td=$?
r_ta=0; ta_out=$(build/langc apply-txn "$tmp/s7-txn.db" "$tmp/s7-1.txn" 2>"$tmp/s7-ta.err") || r_ta=$?
build/storetool dump "$tmp/s7-direct.db" >"$tmp/s7-direct.dump"
build/storetool dump "$tmp/s7-txn.db" >"$tmp/s7-post.dump"
rg '^(def|ref|name|check) ' "$tmp/s7-direct.dump" >"$tmp/s7-direct.state"
rg '^(def|ref|name|check) ' "$tmp/s7-post.dump" >"$tmp/s7-post.state"
s7_dir_root=$(rg '^tx ' "$tmp/s7-direct.dump" | tail -n 1 | awk '{print $3}')
s7_txn_root=$(rg '^tx ' "$tmp/s7-post.dump" | tail -n 1 | awk '{print $3}')
r_te=0; build/langc export "$tmp/s7-txn.db" "$tmp/s7-exp" >"$tmp/s7-te.out" 2>"$tmp/s7-te.err" || r_te=$?
r_tr=0; build/langc add "$tmp/s7-rt.db" "$tmp/s7-exp/rw.lang" >"$tmp/s7-tr.out" 2>"$tmp/s7-tr.err" || r_tr=$?
build/storetool dump "$tmp/s7-rt.db" >"$tmp/s7-rt.dump"
rg '^name ' "$tmp/s7-post.dump" >"$tmp/s7-post.names"
rg '^name ' "$tmp/s7-rt.dump" >"$tmp/s7-rt.names"
if [ "$r_t1" -ne 0 ] || [ "$r_t2" -ne 0 ] || [ "$r_td" -ne 0 ] || [ "$r_ta" -ne 0 ] ||
  [ "$r_te" -ne 0 ] || [ "$r_tr" -ne 0 ] ||
  ! cmp -s "$tmp/s7-1.txn" "$tmp/s7-2.txn" ||
  ! cmp -s "$tmp/s7-pre.dump" "$tmp/s7-dry.dump" ||
  ! rg -q '^\{"schema":"graft-lang/txn/v1","checker_hash":"[0-9a-f]{64}","namespace":"rw","base_root":"[0-9a-f]{64}","targets":\[' "$tmp/s7-1.txn" ||
  ! printf '%s\n' "$ta_out" | rg -q '"verb":"apply-txn"' ||
  ! printf '%s\n' "$ta_out" | rg -q '"laws":[1-9]' ||
  [ -z "$s7_dir_root" ] || [ "$s7_dir_root" != "$s7_txn_root" ] ||
  ! cmp -s "$tmp/s7-direct.state" "$tmp/s7-post.state" ||
  ! cmp -s "$tmp/s7-post.names" "$tmp/s7-rt.names"; then
  echo "FAIL store S7 txn emit/apply: rc=($r_t1,$r_t2,$r_td,$r_ta,$r_te,$r_tr) out='$ta_out' roots=($s7_dir_root,$s7_txn_root)"
  fail=$((fail + 1))
fi

# S7 row 27: apply-txn replay idempotence (second apply faults stale codebase)
# and 0-repoint --txn refusal (empty transaction, no file written).
storechecks=$((storechecks + 1))
r_rep=0; out_rep=$(build/langc apply-txn "$tmp/s7-txn.db" "$tmp/s7-1.txn" 2>/dev/null) || r_rep=$?
build/storetool dump "$tmp/s7-txn.db" >"$tmp/s7-post-rep.dump"
build/langc add "$tmp/s7-noop.db" "$tmp/rw.lang" >/dev/null
build/storetool seed-vec "$tmp/s7-noop.db" rw target models/coderankembed.prompt 0 20000
build/storetool dump "$tmp/s7-noop.db" >"$tmp/s7-noop-pre.dump"
r_np=0; out_np=$(build/langc rewrite "$tmp/s7-noop.db" "$tmp/s7-noop/rw.lang" --query target --k 1 --txn "$tmp/s7-noop.txn" 2>/dev/null) || r_np=$?
build/storetool dump "$tmp/s7-noop.db" >"$tmp/s7-noop-post.dump"
if [ "$r_rep" -ne 1 ] ||
  ! printf '%s\n' "$out_rep" | rg -q '"fault":"apply-txn".*"constraint":"stale codebase","kind":"db"' ||
  ! cmp -s "$tmp/s7-post.dump" "$tmp/s7-post-rep.dump" ||
  [ "$r_np" -ne 1 ] || [ -e "$tmp/s7-noop.txn" ] ||
  ! printf '%s\n' "$out_np" | rg -q '"constraint":"empty transaction","kind":"txn"' ||
  ! cmp -s "$tmp/s7-noop-pre.dump" "$tmp/s7-noop-post.dump"; then
  echo "FAIL store S7 txn replay/empty: rc=($r_rep,$r_np) rep='$out_rep' np='$out_np'"
  fail=$((fail + 1))
fi

# S7 row 28: apply-txn rollback checks on malformed, truncated, schema,
# checker hash, empty repoints, claim mismatch and law violation (DB dump unchanged).
storechecks=$((storechecks + 1))
printf '{not json}\n' >"$tmp/s7-bad-mal.txn"
awk '{ printf "%s", substr($0, 1, int(length($0) / 2)) }' "$tmp/s7-1.txn" >"$tmp/s7-bad-trunc.txn"
awk '{ sub(/graft-lang\/txn\/v1/, "graft-lang/txn/v2"); print }' "$tmp/s7-1.txn" >"$tmp/s7-bad-schema.txn"
awk '{ sub(/"checker_hash":"[0-9a-f]{64}"/, "\"checker_hash\":\"0000000000000000000000000000000000000000000000000000000000000000\""); print }' "$tmp/s7-1.txn" >"$tmp/s7-bad-ch.txn"
awk '{ sub(/"repoints":\[[^\]]*\]/, "\"repoints\":[]"); print }' "$tmp/s7-1.txn" >"$tmp/s7-bad-empty.txn"
awk '{ sub(/"post_root":"[0-9a-f]{64}"/, "\"post_root\":\"0000000000000000000000000000000000000000000000000000000000000000\""); print }' "$tmp/s7-1.txn" >"$tmp/s7-bad-claim.txn"
awk '{ sub(/codeNode a0 \(codeNode a1 a2\)/, "codeAtom sz2"); print }' "$tmp/s7-1.txn" >"$tmp/s7-bad-law.txn"
build/storetool dump "$tmp/s7-noop.db" >"$tmp/s7-rb-pre.dump"
r_m=0; out_m=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-mal.txn" 2>/dev/null) || r_m=$?
r_trc=0; out_trc=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-trunc.txn" 2>/dev/null) || r_trc=$?
r_sc=0; out_sc=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-schema.txn" 2>/dev/null) || r_sc=$?
r_ch=0; out_ch=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-ch.txn" 2>/dev/null) || r_ch=$?
r_em=0; out_em=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-empty.txn" 2>/dev/null) || r_em=$?
r_cl=0; out_cl=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-claim.txn" 2>/dev/null) || r_cl=$?
r_lw=0; out_lw=$(build/langc apply-txn "$tmp/s7-noop.db" "$tmp/s7-bad-law.txn" 2>/dev/null) || r_lw=$?
build/storetool dump "$tmp/s7-noop.db" >"$tmp/s7-rb-post.dump"
if [ "$r_m" -ne 1 ] || ! printf '%s\n' "$out_m" | rg -q '"constraint":"malformed","kind":"txn"' ||
  [ "$r_trc" -ne 1 ] || ! printf '%s\n' "$out_trc" | rg -q '"constraint":"truncated","kind":"txn"' ||
  [ "$r_sc" -ne 1 ] || ! printf '%s\n' "$out_sc" | rg -q '"constraint":"schema","kind":"txn"' ||
  [ "$r_ch" -ne 1 ] || ! printf '%s\n' "$out_ch" | rg -q '"constraint":"checker hash","kind":"txn"' ||
  [ "$r_em" -ne 1 ] || ! printf '%s\n' "$out_em" | rg -q '"constraint":"empty transaction","kind":"txn"' ||
  [ "$r_cl" -ne 1 ] || ! printf '%s\n' "$out_cl" | rg -q '"constraint":"claim mismatch","kind":"txn"' ||
  [ "$r_lw" -ne 1 ] || ! printf '%s\n' "$out_lw" | rg -q '"name":"lawL1","constraint":"re-check: PATH_END","kind":"law"' ||
  ! cmp -s "$tmp/s7-rb-pre.dump" "$tmp/s7-rb-post.dump"; then
  echo "FAIL store S7 txn rollbacks: rc=($r_m,$r_trc,$r_sc,$r_ch,$r_em,$r_cl,$r_lw) m='$out_m' trc='$out_trc' sc='$out_sc' ch='$out_ch' em='$out_em' cl='$out_cl' lw='$out_lw'"
  fail=$((fail + 1))
fi

# S7/S8/S9 row 29: R1 static scan of target back ends (src/wasm.c, src/esm.c,
# src/riscv.c, src/evm.c, src/base/keccak.c).
storechecks=$((storechecks + 1))
scan_tgt=0
rg -n '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' src/wasm.c src/esm.c src/riscv.c src/evm.c src/base/keccak.c >/dev/null 2>"$tmp/scan-tgt.err" || scan_tgt=$?
if [ "$scan_tgt" -ne 1 ]; then
  echo "FAIL store S9 target static scan: rc=$scan_tgt $(head -n 1 "$tmp/scan-tgt.err")"
  fail=$((fail + 1))
fi

echo "store: $storechecks checks"

# Slice S9: --evm chain-agnostic EVM anchor contract (Q-S1-8 (a), Q-S9-1..4 (a)).
evmcli=0
evm_cli_usage() {
  _ecu_label="$1"
  shift
  status=0
  "$@" >"$tmp/evm-cli.out" 2>"$tmp/evm-cli.err" || status=$?
  first=$(head -n 1 "$tmp/evm-cli.err")
  case "$status:$first" in
    "2:langc: USAGE: "*) ;;
    *) echo "FAIL evm cli $_ecu_label: want exit 2 USAGE, got $status: $first"; fail=$((fail + 1)) ;;
  esac
  evmcli=$((evmcli + 1))
}
evm_cli_usage evm-wasm build/langc build examples/orbit.lang --evm --wasm -o "$tmp/evm-no.hex"
evm_cli_usage evm-esm build/langc build examples/orbit.lang --evm --esm -o "$tmp/evm-no.hex"
evm_cli_usage evm-riscv build/langc build examples/orbit.lang --evm --riscv -o "$tmp/evm-no.hex"
evm_cli_usage evm-runtime build/langc build examples/orbit.lang --evm --runtime -o "$tmp/evm-no.hex"
evm_cli_usage evm-txn build/langc build examples/orbit.lang --evm --txn "$tmp/no.txn" -o "$tmp/evm-no.hex"
evm_cli_usage evm-no-out build/langc build examples/orbit.lang --evm

printf 'sentinel-evm-keep\n' >"$tmp/evm-keep.hex"
status=0
build/langc build examples/algebra.lang --evm -o "$tmp/evm-keep.hex" 2>"$tmp/evm-ref1.err" || status=$?
first=$(head -n 1 "$tmp/evm-ref1.err")
case "$status:$first" in
  "1:langc: REFUSE_CELL: "*)
    [ "$(cat "$tmp/evm-keep.hex")" = "sentinel-evm-keep" ] || { echo "FAIL evm refused check overwrote OUT"; fail=$((fail + 1)); } ;;
  *) echo "FAIL evm refused check: want exit 1 REFUSE_CELL, got $status: $first"; fail=$((fail + 1)) ;;
esac
evmcli=$((evmcli + 1))

status=0
build/langc --kit build test/ir/closure.lang --evm -o "$tmp/evm-keep.hex" 2>"$tmp/evm-ref2.err" || status=$?
first=$(head -n 1 "$tmp/evm-ref2.err")
case "$status:$first" in
  "1:langc: REFUSE_RUNTIME_CLOSURE: "*)
    [ "$(cat "$tmp/evm-keep.hex")" = "sentinel-evm-keep" ] || { echo "FAIL evm refused lower overwrote OUT"; fail=$((fail + 1)); } ;;
  *) echo "FAIL evm refused lower: want exit 1 REFUSE_RUNTIME_CLOSURE, got $status: $first"; fail=$((fail + 1)) ;;
esac
evmcli=$((evmcli + 1))
echo "evm cli refusals: $evmcli checked"

# Emission, strict hex format, determinism, byte pin and independent verifier.
evmpin="66afd26f9d982977fd670dfb5c0f1b0b6f16183179c5fc20bd97808646eee649"
evmemit=0
evmbmis=0
for evmspec in "orbit:examples/orbit.lang" "zkcore:examples/zkcore.lang"; do
  evmtag=${evmspec%%:*}
  evmsrc=${evmspec#*:}
  evmout="$tmp/evm-$evmtag.hex"
  status=0
  build/langc $(difkit "$evmsrc") build "$evmsrc" --evm -o "$evmout" 2>"$tmp/evm-b.err" || status=$?
  evmgot=""
  if [ -f "$evmout" ]; then
    evmgot=$(shasum -a 256 "$evmout" | cut -c1-64)
  fi
  if [ "$status" -ne 0 ] || [ ! -f "$evmout" ] || [ "$evmgot" != "$evmpin" ] ||
    ! rg -q '^[0-9a-f]{986}$' "$evmout"; then
    echo "FAIL evm emit $evmsrc: rc=$status want $evmpin got ${evmgot:-missing}"
    fail=$((fail + 1))
    evmbmis=$((evmbmis + 1))
  fi
  evmv_rc=0
  evmv=$(build/evmtool verify "$evmout" 2>&1) || evmv_rc=$?
  if [ "$evmv_rc" -ne 0 ] || [ "$evmv" != "ok verify: creation 493 runtime 411 offset 82" ]; then
    echo "FAIL evm verify $evmsrc: rc=$evmv_rc got '$evmv'"
    fail=$((fail + 1))
  fi
  evmemit=$((evmemit + 1))
done
if ! cmp -s "$tmp/evm-orbit.hex" "$tmp/evm-zkcore.hex"; then
  echo "FAIL evm determinism: orbit and zkcore outputs differ"
  fail=$((fail + 1))
  evmbmis=$((evmbmis + 1))
fi
echo "evm bytes: $evmemit outputs pinned, $evmbmis mismatches"

# In-process verifier, interpreter suite and bad bytecode rows.
status=0
evmsuite_out=$(build/evmtool suite "$tmp/evm-orbit.hex" 2>&1) || status=$?
evmsuite_n=$(printf '%s\n' "$evmsuite_out" | awk '/^evm suite: / { print $3 }')
evmbad_n=$(printf '%s\n' "$evmsuite_out" | awk '/^evm bad rows: / { print $4 }')
if [ "$status" -ne 0 ] || [ "${evmsuite_n:-0}" -ne 54 ] || [ "${evmbad_n:-0}" -ne 36 ]; then
  echo "FAIL evmtool suite: rc=$status suite=${evmsuite_n:-0} bad=${evmbad_n:-0}"
  printf '%s\n' "$evmsuite_out" | rg '^FAIL ' || true
  fail=$((fail + 1))
fi

# CLI verify bad-file rows (6 rows).
evmbad_cli=0
evm_bad_cli() {
  _ebc_label="$1"
  _ebc_rc="$2"
  _ebc_code="$3"
  shift 3
  status=0
  "$@" >"$tmp/eb.out" 2>"$tmp/eb.err" || status=$?
  first=$(head -n 1 "$tmp/eb.err")
  case "$status:$first" in
    "$_ebc_rc:evmtool: $_ebc_code: "*) ;;
    *) echo "FAIL evm bad cli $_ebc_label: want exit $_ebc_rc $_ebc_code, got $status: $first"; fail=$((fail + 1)) ;;
  esac
  evmbad_cli=$((evmbad_cli + 1))
}
tr 'a-f' 'A-F' <"$tmp/evm-orbit.hex" >"$tmp/evm-upper.hex"
evm_bad_cli upper 1 EVM_HEX build/evmtool verify "$tmp/evm-upper.hex"
printf '00a\n' >"$tmp/evm-odd.hex"
evm_bad_cli odd 1 EVM_HEX build/evmtool verify "$tmp/evm-odd.hex"
tr -d '\n' <"$tmp/evm-orbit.hex" >"$tmp/evm-nonl.hex"
evm_bad_cli no-newline 1 EVM_HEX build/evmtool verify "$tmp/evm-nonl.hex"
awk '{ print "5f" substr($0, 3) }' "$tmp/evm-orbit.hex" >"$tmp/evm-ctor-push0.hex"
evm_bad_cli ctor-push0 1 EVM_OPCODE build/evmtool verify "$tmp/evm-ctor-push0.hex"
awk '{ print substr($0, 1, 164) "fe" substr($0, 167) }' "$tmp/evm-orbit.hex" >"$tmp/evm-rt-invalid.hex"
evm_bad_cli rt-invalid 1 EVM_OPCODE build/evmtool verify "$tmp/evm-rt-invalid.hex"
evm_bad_cli missing 2 IO build/evmtool verify "$tmp/no-such-evm.hex"
echo "evm suite: ${evmsuite_n:-0} checked"
echo "evm bad rows: $((${evmbad_n:-0} + evmbad_cli)) checked"

# U3: graft-lang/txn/v1 calldata encoding + integration (law-rehashed txn and multi-target txn + refusals).
evmtxn=0
status=0
cd1=$(build/evmtool calldata "$tmp/s7-1.txn" 2>"$tmp/evm-cd1.err") || status=$?
if [ "$status" -ne 0 ] || ! printf '%s\n' "$cd1" | rg -q '^d6cc9a68[0-9a-f]{832}$'; then
  echo "FAIL evm calldata s7-1: rc=$status len=${#cd1}"
  fail=$((fail + 1))
fi
evmtxn=$((evmtxn + 1))

status=0
tr1=$(build/evmtool txn-run "$tmp/evm-orbit.hex" "$tmp/s7-1.txn" 2>&1) || status=$?
tr1_n=$(printf '%s\n' "$tr1" | awk '/^evm txn integration: / { print $4 }')
if [ "$status" -ne 0 ] || [ "${tr1_n:-0}" -ne 8 ]; then
  echo "FAIL evm txn-run s7-1: rc=$status checked=${tr1_n:-0}"
  fail=$((fail + 1))
fi
evmtxn=$((evmtxn + ${tr1_n:-0}))

# Multi-repoint txn (3 repoints: pairXY, x, y).
build/langc add "$tmp/s9-multi.db" "$tmp/comp.lang" >/dev/null
build/storetool seed-vec "$tmp/s9-multi.db" comp x models/coderankembed.prompt 0 20000
build/storetool seed-vec "$tmp/s9-multi.db" comp y models/coderankembed.prompt 0 15000
r_s9m=0; build/langc rewrite "$tmp/s9-multi.db" "$tmp/s6-cb/comp.lang" --query x --k 2 --txn "$tmp/s9-multi.txn" >"$tmp/s9-m.out" 2>"$tmp/s9-m.err" || r_s9m=$?
status=0
cd3=$(build/evmtool calldata "$tmp/s9-multi.txn" 2>"$tmp/evm-cd3.err") || status=$?
if [ "$r_s9m" -ne 0 ] || [ "$status" -ne 0 ] || ! printf '%s\n' "$cd3" | rg -q '^d6cc9a68[0-9a-f]{832}$'; then
  echo "FAIL evm calldata s9-multi: r_s9m=$r_s9m rc=$status len=${#cd3}"
  fail=$((fail + 1))
fi
evmtxn=$((evmtxn + 1))

status=0
tr3=$(build/evmtool txn-run "$tmp/evm-orbit.hex" "$tmp/s9-multi.txn" 2>&1) || status=$?
tr3_n=$(printf '%s\n' "$tr3" | awk '/^evm txn integration: / { print $4 }')
if [ "$status" -ne 0 ] || [ "${tr3_n:-0}" -ne 8 ]; then
  echo "FAIL evm txn-run s9-multi: rc=$status checked=${tr3_n:-0}"
  fail=$((fail + 1))
fi
evmtxn=$((evmtxn + ${tr3_n:-0}))

# Negative calldata refusals: malformed, empty repoints, 65 repoints (> max 64).
evm_bad_txn() {
  _ebt_label="$1"
  _ebt_path="$2"
  status=0
  build/evmtool calldata "$_ebt_path" >"$tmp/ebt.out" 2>"$tmp/ebt.err" || status=$?
  first=$(head -n 1 "$tmp/ebt.err")
  case "$status:$first" in
    "1:evmtool: EVM_TXN: "*) ;;
    *) echo "FAIL evm calldata refusal $_ebt_label: want exit 1 EVM_TXN, got $status: $first"; fail=$((fail + 1)) ;;
  esac
  evmtxn=$((evmtxn + 1))
}
evm_bad_txn malformed "$tmp/s7-bad-mal.txn"
evm_bad_txn empty "$tmp/s7-bad-empty.txn"
awk '
  BEGIN {
    z = "0000000000000000000000000000000000000000000000000000000000000000"
    r = ""
    for (i = 0; i < 65; i++) {
      if (i > 0) r = r ","
      r = r "{\"name\":\"n" i "\",\"old\":\"" z "\",\"new\":\"" z "\"}"
    }
    print "{\"schema\":\"graft-lang/txn/v1\",\"checker_hash\":\"" z "\",\"namespace\":\"m\",\"base_root\":\"" z "\",\"targets\":[],\"defs\":[],\"new_hashes\":[],\"repoints\":[" r "],\"post_root\":\"" z "\",\"counts\":{\"defs\":0,\"types\":0,\"refs\":0,\"names\":0,\"repointed\":65,\"rehashed\":0,\"rechecked\":0,\"laws\":0},\"l2_checks\":0,\"law_cost\":0,\"law_verdict\":\"ok\"}"
  }
' </dev/null >"$tmp/s9-bad-65.txn"
evm_bad_txn over64 "$tmp/s9-bad-65.txn"
echo "evm txn checks: $evmtxn checked"

# Optional geth evm differential (Constantinople config; skips cleanly if evm absent).
if command -v evm >/dev/null 2>&1; then
  evmgeth=0
  build/evmtool dump-txn "$tmp/evm-orbit.hex" "$tmp/s7-1.txn" >"$tmp/evm-dump.txt"
  g_cre=$(awk '$1 == "creation" { print $2 }' "$tmp/evm-dump.txt")
  g_rt=$(awk '$1 == "runtime" { print $2 }' "$tmp/evm-dump.txt")
  g_base=$(awk '$1 == "base_root" { print $2 }' "$tmp/evm-dump.txt")
  g_post=$(awk '$1 == "post_root" { print $2 }' "$tmp/evm-dump.txt")
  g_cd=$(awk '$1 == "calldata" { print $2 }' "$tmp/evm-dump.txt")
  g_top0=$(awk '$1 == "topic0" { print $2 }' "$tmp/evm-dump.txt")
  g_key0=$(awk '$1 == "key0" { print $2 }' "$tmp/evm-dump.txt")
  g_new0=$(awk '$1 == "new0" { print $2 }' "$tmp/evm-dump.txt")
  g_slot0=$(awk '$1 == "slot0" { print $2 }' "$tmp/evm-dump.txt")
  g_esel=$(awk '$1 == "err_sel" { print $2 }' "$tmp/evm-dump.txt")
  g_cfg='{"chainId":1,"homesteadBlock":0,"eip150Block":0,"eip155Block":0,"eip158Block":0,"byzantiumBlock":0,"constantinopleBlock":0,"petersburgBlock":0}'
  g_recv=00000000000000000000000000000000000000aa
  g_own=00000000000000000000000000000000000000bb
  g_str=00000000000000000000000000000000000000cc
  g_zero=0000000000000000000000000000000000000000000000000000000000000000
  g_slot_one=0000000000000000000000000000000000000000000000000000000000000001
  g_slot_two=0000000000000000000000000000000000000000000000000000000000000002
  g_val_pad() {
    awk -v k="\"0x$1\":" -v z="$g_zero" '
      $1 == k { v = $2; gsub(/[",]/, "", v); printf "%s\n", tolower(substr(z v, length(v) + 1)); exit }
    ' "$2"
  }

  # 1. Constantinople deploy with genesis = base_root.
  printf '{"config":%s,"timestamp":"0x1","gasLimit":"0x1c9c380","difficulty":"0x0","alloc":{"0x%s":{"balance":"0x100"}}}\n' \
    "$g_cfg" "$g_own" >"$tmp/g-pre0.json"
  evm run --prestate "$tmp/g-pre0.json" --create --code "0x${g_cre}${g_base}" --sender "0x$g_own" --dump >"$tmp/g-c1.out" 2>"$tmp/g-c1.err" || true
  g_out_rt=$(awk 'NF { last = $0 } END { print tolower(substr(last, 3)) }' "$tmp/g-c1.out")
  g_d0=$(g_val_pad "$g_zero" "$tmp/g-c1.out")
  g_d1=$(g_val_pad "$g_slot_one" "$tmp/g-c1.out")
  if [ "$g_out_rt" != "$g_rt" ] || [ "$g_d0" != "$g_base" ] || [ "$g_d1" != "000000000000000000000000$g_own" ]; then
    echo "FAIL evm geth deploy: rt_match=$([ "$g_out_rt" = "$g_rt" ] && echo 1 || echo 0) s0=$g_d0 s1=$g_d1"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  # 2. Constructor callvalue != 0 reverts with GraftError(3).
  g_cv=$(evm run --prestate "$tmp/g-pre0.json" --create --code "0x${g_cre}${g_base}" --sender "0x$g_own" --value 1 2>/dev/null || true)
  if ! printf '%s\n' "$g_cv" | rg -q "^0x${g_esel}0{63}3$"; then
    echo "FAIL evm geth ctor value: got '$g_cv'"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  # 3. Constructor missing 32-byte arg reverts with GraftError(2).
  g_ca=$(evm run --prestate "$tmp/g-pre0.json" --create --code "0x${g_cre}" --sender "0x$g_own" 2>/dev/null || true)
  if ! printf '%s\n' "$g_ca" | rg -q "^0x${g_esel}0{63}2$"; then
    echo "FAIL evm geth ctor arg: got '$g_ca'"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  # Runtime prestate at deployed genesis state (slot 0 = base_root, slot 1 = owner).
  printf '{"config":%s,"timestamp":"0x1","gasLimit":"0x1c9c380","difficulty":"0x0","alloc":{"0x%s":{"balance":"0x0","code":"0x%s","storage":{"0x%s":"0x%s","0x0000000000000000000000000000000000000000000000000000000000000001":"0x000000000000000000000000%s"}}}}\n' \
    "$g_cfg" "$g_recv" "$g_rt" "$g_zero" "$g_base" "$g_own" >"$tmp/g-pre1.json"

  # 4. View root() == base_root.
  g_vr=$(evm run --prestate "$tmp/g-pre1.json" --receiver "0x$g_recv" --sender "0x$g_str" --input 0xebf0c717 2>/dev/null || true)
  [ "$g_vr" = "0x$g_base" ] || { echo "FAIL evm geth root(): got '$g_vr'"; fail=$((fail + 1)); }
  evmgeth=$((evmgeth + 1))

  # 5. View owner() == 0x00..bb.
  g_vo=$(evm run --prestate "$tmp/g-pre1.json" --receiver "0x$g_recv" --sender "0x$g_str" --input 0x8da5cb5b 2>/dev/null || true)
  [ "$g_vo" = "0x000000000000000000000000$g_own" ] || { echo "FAIL evm geth owner(): got '$g_vo'"; fail=$((fail + 1)); }
  evmgeth=$((evmgeth + 1))

  # 6. Anchor call by owner: sets slot 0 = post_root, slot 2 = 1, slot0 = new0, emits LOG2.
  evm run --prestate "$tmp/g-pre1.json" --receiver "0x$g_recv" --sender "0x$g_own" --input "0x$g_cd" --debug --dump --nostack >"$tmp/g-anc.out" 2>"$tmp/g-anc.err" || true
  g_logc=$(awk '/^LOG2:/ { n++ } END { print n + 0 }' "$tmp/g-anc.err")
  g_lt0=$(awk '$1 == "00000000" && NF == 2 { print $2; exit }' "$tmp/g-anc.err")
  g_lt1=$(awk '$1 == "00000001" && NF == 2 { print $2; exit }' "$tmp/g-anc.err")
  g_ld=$(awk 'p && /\|/ { for (i = 2; i <= 17; i++) printf "%s", $i } /^LOG2:/ { p = 1 }' "$tmp/g-anc.err")
  g_a0=$(g_val_pad "$g_zero" "$tmp/g-anc.out")
  g_a2=$(g_val_pad "$g_slot_two" "$tmp/g-anc.out")
  g_an=$(g_val_pad "$g_slot0" "$tmp/g-anc.out")
  if rg -q 'error:' "$tmp/g-anc.out" || [ "$g_logc" -ne 1 ] ||
    [ "$g_lt0" != "$g_top0" ] || [ "$g_lt1" != "$g_post" ] ||
    [ "$g_ld" != "${g_base}${g_slot_one}" ] ||
    [ "$g_a0" != "$g_post" ] || [ "$g_a2" != "$g_slot_one" ] || [ "$g_an" != "$g_new0" ]; then
    echo "FAIL evm geth anchor: logc=$g_logc t0=$g_lt0 t1=$g_lt1 a0=$g_a0 a2=$g_a2 an=$g_an"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  # Post-anchor prestate: slot 0 = post_root, slot 1 = owner, slot 2 = 1, slot0 = new0.
  printf '{"config":%s,"timestamp":"0x1","gasLimit":"0x1c9c380","difficulty":"0x0","alloc":{"0x%s":{"balance":"0x0","code":"0x%s","storage":{"0x%s":"0x%s","0x0000000000000000000000000000000000000000000000000000000000000001":"0x000000000000000000000000%s","0x0000000000000000000000000000000000000000000000000000000000000002":"0x0000000000000000000000000000000000000000000000000000000000000001","0x%s":"0x%s"}}}}\n' \
    "$g_cfg" "$g_recv" "$g_rt" "$g_zero" "$g_post" "$g_own" "$g_slot0" "$g_new0" >"$tmp/g-pre2.json"

  # 7. View nameHash(key0) == new0 on post-anchor state.
  g_vn=$(evm run --prestate "$tmp/g-pre2.json" --receiver "0x$g_recv" --sender "0x$g_str" --input "0x2d3e7ae6$g_key0" 2>/dev/null || true)
  [ "$g_vn" = "0x$g_new0" ] || { echo "FAIL evm geth nameHash(): got '$g_vn' want '0x$g_new0'"; fail=$((fail + 1)); }
  evmgeth=$((evmgeth + 1))

  # 8. Replay on post-anchor state -> GraftError(5).
  g_rp=$(evm run --prestate "$tmp/g-pre2.json" --receiver "0x$g_recv" --sender "0x$g_own" --input "0x$g_cd" 2>/dev/null || true)
  if ! printf '%s\n' "$g_rp" | rg -q "^0x${g_esel}0{63}5$"; then
    echo "FAIL evm geth replay: got '$g_rp'"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  # 9. Non-owner on genesis state -> GraftError(4).
  g_no=$(evm run --prestate "$tmp/g-pre1.json" --receiver "0x$g_recv" --sender "0x$g_str" --input "0x$g_cd" 2>/dev/null || true)
  if ! printf '%s\n' "$g_no" | rg -q "^0x${g_esel}0{63}4$"; then
    echo "FAIL evm geth non-owner: got '$g_no'"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  # 10. Unknown selector -> GraftError(1).
  g_us=$(evm run --prestate "$tmp/g-pre1.json" --receiver "0x$g_recv" --sender "0x$g_own" --input 0xdeadbeef 2>/dev/null || true)
  if ! printf '%s\n' "$g_us" | rg -q "^0x${g_esel}0{63}1$"; then
    echo "FAIL evm geth unknown selector: got '$g_us'"
    fail=$((fail + 1))
  fi
  evmgeth=$((evmgeth + 1))

  echo "evm geth differential: $evmgeth checked"
else
  echo "evm geth differential: skipped (evm not on PATH)"
fi

# S10: M3 agent CLI (langc fmt, langc check --json, langc mcp; Q-S10-1 to Q-S10-4).
# R1 static scan over src/fmt.c, src/check_json.c, src/jsonin.c, src/mcp.c.
s10_rc=0
rg -n '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' \
    src/fmt.c src/check_json.c src/jsonin.c src/mcp.c >/dev/null 2>&1 || s10_rc=$?
if [ "$s10_rc" -ne 1 ]; then
  echo "FAIL s10 R1 static scan: banned call or float/double in S10 agent sources"
  fail=$((fail + 1))
fi

# U1 + U4: fmttool unit and fixed-point across domain + all 34 examples.
status=0
fmt_unit_out=$(build/fmttool unit 2>&1) || status=$?
if [ "$status" -ne 0 ] || [ "$fmt_unit_out" != "fmttool unit: ok" ]; then
  echo "FAIL fmttool unit: rc=$status out=$fmt_unit_out"
  fail=$((fail + 1))
fi

status=0
fmt_fix_out=$(build/fmttool fixed domain/domain.lang examples/*.lang 2>&1) || status=$?
if [ "$status" -ne 0 ] || ! printf '%s\n' "$fmt_fix_out" | rg -q '^[0-9]+ files / 0 skipped / 0 diffs$'; then
  echo "FAIL fmttool fixed: rc=$status out=$fmt_fix_out"
  fail=$((fail + 1))
fi
echo "fmt fixed: $fmt_fix_out"

# U1 CLI checks: fmt stdout, --check fixed point and FMT_DIFF, add hash invariance, refusals.
fmt_cli=0
mkdir -p "$tmp/s10-fmt"
for fprog in examples/laws-s6.lang examples/orbit.lang; do
  fbase=${fprog#examples/}
  status=0
  build/langc fmt "$fprog" >"$tmp/s10-fmt/$fbase" 2>"$tmp/s10-fmt.err" || status=$?
  if [ "$status" -ne 0 ] || [ -s "$tmp/s10-fmt.err" ]; then
    echo "FAIL fmt cli $fprog: rc=$status err=$(cat "$tmp/s10-fmt.err")"
    fail=$((fail + 1))
  fi
  fmt_cli=$((fmt_cli + 1))

  status=0
  build/langc fmt --check "$tmp/s10-fmt/$fbase" >"$tmp/s10-fc.out" 2>"$tmp/s10-fc.err" || status=$?
  if [ "$status" -ne 0 ] || [ -s "$tmp/s10-fc.out" ] || [ -s "$tmp/s10-fc.err" ]; then
    echo "FAIL fmt --check canonical $fprog: rc=$status"
    fail=$((fail + 1))
  fi
  fmt_cli=$((fmt_cli + 1))

  status=0
  build/langc fmt --check "$fprog" >"$tmp/s10-fd.out" 2>"$tmp/s10-fd.err" || status=$?
  first=$(head -n 1 "$tmp/s10-fd.err")
  case "$status:$first" in
    "1:langc: FMT_DIFF: "*) ;;
    *) echo "FAIL fmt --check diff $fprog: rc=$status err=$first"; fail=$((fail + 1)) ;;
  esac
  fmt_cli=$((fmt_cli + 1))

  # DB add hash invariance: original vs formatted source produce identical root_hash.
  rm -f "$tmp/s10-orig.db" "$tmp/s10-can.db"
  build/langc add "$tmp/s10-orig.db" "$fprog" >/dev/null
  build/langc add "$tmp/s10-can.db" "$tmp/s10-fmt/$fbase" >/dev/null
  r_orig=$(build/langc query "$tmp/s10-orig.db" history | rg -o '"root":"[0-9a-f]{64}"')
  r_can=$(build/langc query "$tmp/s10-can.db" history | rg -o '"root":"[0-9a-f]{64}"')
  if [ -z "$r_orig" ] || [ "$r_orig" != "$r_can" ]; then
    echo "FAIL fmt add hash invariance $fprog: orig=$r_orig can=$r_can"
    fail=$((fail + 1))
  fi
  fmt_cli=$((fmt_cli + 1))
done

fmt_cli_refuse() {
  _fcr_label="$1"
  _fcr_rc="$2"
  _fcr_code="$3"
  shift 3
  status=0
  "$@" >"$tmp/fcr.out" 2>"$tmp/fcr.err" || status=$?
  first=$(head -n 1 "$tmp/fcr.err")
  case "$status:$first" in
    "${_fcr_rc}:langc: ${_fcr_code}: "*) ;;
    *) echo "FAIL fmt cli refusal $_fcr_label: want rc=$_fcr_rc $_fcr_code, got rc=$status: $first"; fail=$((fail + 1)) ;;
  esac
  fmt_cli=$((fmt_cli + 1))
}
printf 'def bad : Nat := $\n' >"$tmp/s10-lex.lang"
printf 'def := 1\n' >"$tmp/s10-parse.lang"
fmt_cli_refuse lex 1 LEX_CHAR build/langc fmt "$tmp/s10-lex.lang"
fmt_cli_refuse parse 1 PARSE_EXPECT build/langc fmt "$tmp/s10-parse.lang"
fmt_cli_refuse missing 2 IO build/langc fmt "$tmp/no-such-fmt.lang"
fmt_cli_refuse check-no-file 2 USAGE build/langc fmt --check
fmt_cli_refuse dup-check 2 USAGE build/langc fmt --check --check examples/orbit.lang
fmt_cli_refuse check-after 2 USAGE build/langc fmt examples/orbit.lang --check
fmt_cli_refuse inplace-refuse 2 USAGE build/langc fmt -i examples/orbit.lang
fmt_cli_refuse check-on-other 2 USAGE build/langc check --check examples/orbit.lang
echo "fmt cli checks: $fmt_cli checked"

# U2: langc check --json positive across all 34 examples + refusals + IO + USAGE + hint completeness.
cjson=0
for prog in examples/*.lang; do
  status=0
  build/langc $(kit examples/kit.txt "${prog#examples/}") check --json "$prog" >"$tmp/cj.out" 2>"$tmp/cj.err" || status=$?
  lines=$(wc -l <"$tmp/cj.out" | tr -d ' ')
  if [ "$status" -ne 0 ] || [ -s "$tmp/cj.err" ] || [ "$lines" -ne 1 ] ||
     ! rg -q '^\{"schema":"graft-check-v1","ok":true,"counts":\{"parsed":[0-9]+,"typed":[0-9]+,"laws":[0-9]+\},"diagnostics":\[\]\}$' "$tmp/cj.out"; then
    echo "FAIL check --json $prog: rc=$status lines=$lines out=$(cat "$tmp/cj.out") err=$(cat "$tmp/cj.err")"
    fail=$((fail + 1))
  fi
  cjson=$((cjson + 1))
done

# Pin exact counts on examples/laws-s6.lang.
cj_laws=$(build/langc check --json examples/laws-s6.lang 2>"$tmp/cjl.err")
if [ "$cj_laws" != '{"schema":"graft-check-v1","ok":true,"counts":{"parsed":74,"typed":74,"laws":36},"diagnostics":[]}' ] || [ -s "$tmp/cjl.err" ]; then
  echo "FAIL check --json laws-s6 pin: got=$cj_laws"
  fail=$((fail + 1))
fi
cjson=$((cjson + 1))

# Refusal schema checks (lex, parse, check: axiom, cell, trap, type mismatch) + IO + USAGE.
cj_refuse() {
  _cjr_label="$1"
  _cjr_rc="$2"
  _cjr_code="$3"
  _cjr_pat="$4"
  shift 4
  status=0
  "$@" >"$tmp/cjr.out" 2>"$tmp/cjr.err" || status=$?
  lines=$(wc -l <"$tmp/cjr.out" | tr -d ' ')
  first=$(head -n 1 "$tmp/cjr.err")
  if [ "$status" -ne "$_cjr_rc" ] || [ "$lines" -ne 1 ] ||
     ! rg -q '^\{"schema":"graft-check-v1","ok":false,"counts":\{"parsed":[0-9]+,"typed":[0-9]+,"laws":[0-9]+\},"diagnostics":\[\{"code":"'"$_cjr_code"'","def":"[^"]*","line":[0-9]+,"col":[0-9]+,"message":".+","hint":".+"\}\]\}$' "$tmp/cjr.out" ||
     ! rg -q -F "$_cjr_pat" "$tmp/cjr.out"; then
    echo "FAIL check --json refusal $_cjr_label: rc=$status out=$(cat "$tmp/cjr.out") err=$first"
    fail=$((fail + 1))
  fi
  case "$first" in
    "langc: ${_cjr_code}: "*) ;;
    *) echo "FAIL check --json stderr $_cjr_label: got=$first"; fail=$((fail + 1)) ;;
  esac
  cjson=$((cjson + 1))
}
printf 'def ok1 : Path Size sz0 sz0 := refl\ndef badTy : Size := termKind\n' >"$tmp/s10-ty.lang"
cj_refuse lex 1 LEX_CHAR '"parsed":0,"typed":0,"laws":0' build/langc check --json "$tmp/s10-lex.lang"
cj_refuse parse 1 PARSE_EXPECT '"line":1,"col":5,' build/langc check --json "$tmp/s10-parse.lang"
cj_refuse axiom 1 REFUSE_AXIOM '"def":"postulatedEquiv","line":2,"col":1,' build/langc check --json test/check/s6-axiom-equiv.lang
cj_refuse cell 1 REFUSE_CELL '"def":"xs","line":2,"col":1,' build/langc check --json test/check/guest-list.lang
cj_refuse trap 1 REFUSE_TRAP '"def":"a","line":2,"col":1,' build/langc --kit check --json test/check/trap-add-over.lang
cj_refuse law 1 PATH_END '"def":"badOnClaim","line":5,"col":1,' build/langc check --json test/check/s4-apply-l2-bad.lang
cj_refuse mismatch 1 TYPE_MISMATCH '"parsed":2,"typed":1,"laws":1' build/langc check --json "$tmp/s10-ty.lang"
cj_refuse io 2 IO '"def":"","line":0,"col":0,' build/langc check --json "$tmp/no-such-cj.lang"

cj_usage() {
  _cju_label="$1"
  shift
  status=0
  "$@" >"$tmp/cju.out" 2>"$tmp/cju.err" || status=$?
  first=$(head -n 1 "$tmp/cju.err")
  case "$status:$first" in
    "2:langc: USAGE: "*) ;;
    *) echo "FAIL check --json usage $_cju_label: rc=$status err=$first"; fail=$((fail + 1)) ;;
  esac
  if [ -s "$tmp/cju.out" ]; then
    echo "FAIL check --json usage $_cju_label: stdout not empty"
    fail=$((fail + 1))
  fi
  cjson=$((cjson + 1))
}
cj_usage no-file build/langc check --json
cj_usage dup-json build/langc check --json --json examples/orbit.lang
cj_usage trailing-json build/langc check examples/orbit.lang --json
cj_usage other-cmd build/langc ir --json examples/orbit.lang

# Hint-table completeness across every literal diagnostic code in src/.
all_codes=$(rg --no-filename -o '(diag_fail|FAIL)\([^"]*"([A-Z][A-Z0-9_]*)"' -r '$2' src | sort -u)
status=0
# shellcheck disable=SC2086
hints_out=$(build/fmttool hints $all_codes 2>&1) || status=$?
if [ "$status" -ne 0 ] || ! printf '%s\n' "$hints_out" | rg -q '^hints: [0-9]+ checked / 0 missing$'; then
  echo "FAIL hint completeness: rc=$status out=$hints_out"
  fail=$((fail + 1))
fi
cjson=$((cjson + 1))
echo "check --json: $cjson checked ($hints_out)"

# U3 + U4: mcptool unit, live stdio serve + DB read-only shasum invariance, CLI refusals.
status=0
mcp_unit_out=$(build/mcptool unit 2>&1) || status=$?
if [ "$status" -ne 0 ] || [ "$mcp_unit_out" != "mcptool unit: ok" ]; then
  echo "FAIL mcptool unit: rc=$status out=$mcp_unit_out"
  fail=$((fail + 1))
fi

mkdir -p "$tmp/s10-mcp"
cat >"$tmp/s10-mcp/sample.lang" <<'EOF'
def Bit : Type 0 := Kind
def pick : Bit -> Size -> Size -> Size := fun (b : Bit) (x y : Size) => fold x y x b
def swap : Bit -> Bit := fun (b : Bit) => fold typeKind testKind termKind b
def a1 : Size := sz0
def a2 : Size := a1
def a3 : Size := a2
def f2 : Size -> Size := fun (x : Size) => a3
EOF
build/langc add "$tmp/s10-mcp.db" "$tmp/s10-mcp/sample.lang" >/dev/null
mcp_sha_before=$(shasum -a 256 "$tmp/s10-mcp.db" | awk '{ print $1 }')
status=0
mcp_serve_out=$(build/mcptool serve build/langc "$tmp/s10-mcp.db" "$tmp/s10-mcp-missing.db" 2>&1) || status=$?
mcp_sha_after=$(shasum -a 256 "$tmp/s10-mcp.db" | awk '{ print $1 }')
if [ "$status" -ne 0 ] || ! printf '%s\n' "$mcp_serve_out" | rg -q '^mcp: [0-9]+ requests / [0-9]+ tool calls / [0-9]+ error checks$'; then
  echo "FAIL mcptool serve: rc=$status out=$mcp_serve_out"
  fail=$((fail + 1))
fi
if [ "$mcp_sha_before" != "$mcp_sha_after" ]; then
  echo "FAIL mcp db mutated: before=$mcp_sha_before after=$mcp_sha_after"
  fail=$((fail + 1))
fi

mcp_cli=0
mcp_usage() {
  _mu_label="$1"
  shift
  status=0
  "$@" >"$tmp/mu.out" 2>"$tmp/mu.err" || status=$?
  first=$(head -n 1 "$tmp/mu.err")
  case "$status:$first" in
    "2:langc: USAGE: "*) ;;
    *) echo "FAIL mcp cli usage $_mu_label: rc=$status err=$first"; fail=$((fail + 1)) ;;
  esac
  mcp_cli=$((mcp_cli + 1))
}
mcp_usage db-no-path build/langc --db
mcp_usage db-non-mcp build/langc --db "$tmp/s10-mcp.db" check examples/orbit.lang
mcp_usage dup-db build/langc --db "$tmp/s10-mcp.db" --db "$tmp/s10-mcp.db" mcp
mcp_usage dup-kit build/langc --kit --kit mcp
mcp_usage extra-arg build/langc mcp extra
echo "$mcp_serve_out; cli refusals: $mcp_cli checked"

# S11: M3 docs and offline token comparison (SKILL.md, AGENTS.md, README.md, docs/TOKENS.md; Q-S11-1 to Q-S11-4).
s11_rc=0
rg -n '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' \
    test/skilltool.c test/tokcount.c >/dev/null 2>&1 || s11_rc=$?
if [ "$s11_rc" -ne 1 ]; then
  echo "FAIL s11 R1 static scan: banned call or float/double in S11 tools"
  fail=$((fail + 1))
fi

# U1 + U4 (Q-S11-1 (a)): SKILL.md front matter, sections, verbatim g1..g5 blocks,
# check + fmt --check, full `$ build/langc ...` command block replay, and 4-target verification.
skill_failed=0
status=0
skill_tool_out=$(build/skilltool SKILL.md examples/skill 2>&1) || status=$?
if [ "$status" -ne 0 ] || [ "$skill_tool_out" != "skilltool: 5 program blocks equal their files" ]; then
  echo "FAIL skilltool: rc=$status out=$skill_tool_out"
  skill_failed=$((skill_failed + 1))
fi

skill_examples=0
for sg in g1 g2 g3 g4 g5; do
  sp="examples/skill/$sg.lang"
  skill_examples=$((skill_examples + 1))
  if [ "$(build/langc check "$sp" 2>&1)" != "ok" ]; then
    echo "FAIL skill check $sp"
    skill_failed=$((skill_failed + 1))
  fi
  status=0
  build/langc fmt --check "$sp" >"$tmp/sk-fmt.out" 2>"$tmp/sk-fmt.err" || status=$?
  if [ "$status" -ne 0 ] || [ -s "$tmp/sk-fmt.out" ] || [ -s "$tmp/sk-fmt.err" ]; then
    echo "FAIL skill fmt --check $sp: rc=$status err=$(head -n 1 "$tmp/sk-fmt.err")"
    skill_failed=$((skill_failed + 1))
  fi
done

mkdir -p "$tmp/skill-cmds"
awk -v dir="$tmp/skill-cmds" '
  BEGIN { in_fence = 0; idx = 0; active = 0 }
  /^```/ {
    in_fence = !in_fence
    if (!in_fence) active = 0
    next
  }
  in_fence && substr($0, 1, 14) == "$ build/langc " {
    idx++
    active = 1
    cmdf = sprintf("%s/%03d.cmd", dir, idx)
    wantf = sprintf("%s/%03d.want", dir, idx)
    print substr($0, 3) > cmdf
    close(cmdf)
    printf "" > wantf
    close(wantf)
    next
  }
  in_fence && active {
    wantf = sprintf("%s/%03d.want", dir, idx)
    print $0 >> wantf
    close(wantf)
  }
' SKILL.md

rm -f build/skill-g4.db build/skill-g5.wasm build/skill-g5.mjs build/skill-g5.elf build/skill-g5.evm.hex
skill_cmds=0
for scmdf in "$tmp/skill-cmds"/*.cmd; do
  [ -f "$scmdf" ] || continue
  swantf="${scmdf%.cmd}.want"
  scmd=$(cat "$scmdf")
  skill_cmds=$((skill_cmds + 1))
  want_rc=0
  if rg -q -F '"ok":false' "$swantf"; then
    want_rc=1
  fi
  status=0
  # shellcheck disable=SC2086
  set -- $scmd
  "$@" >"$tmp/sk-cmd.out" 2>"$tmp/sk-cmd.err" || status=$?
  if [ "$status" -ne "$want_rc" ] || ! cmp -s "$swantf" "$tmp/sk-cmd.out"; then
    echo "FAIL skill cmd ($scmd): want rc=$want_rc got rc=$status"
    skill_failed=$((skill_failed + 1))
  elif [ "$want_rc" -eq 0 ] && [ -s "$tmp/sk-cmd.err" ]; then
    echo "FAIL skill cmd stderr ($scmd): $(head -n 1 "$tmp/sk-cmd.err")"
    skill_failed=$((skill_failed + 1))
  elif [ "$want_rc" -eq 1 ]; then
    case "$(head -n 1 "$tmp/sk-cmd.err")" in
      'langc: '*) ;;
      *) echo "FAIL skill cmd err prefix ($scmd): $(head -n 1 "$tmp/sk-cmd.err")"; skill_failed=$((skill_failed + 1)) ;;
    esac
  fi
done

if [ "$skill_cmds" -eq 0 ]; then
  echo "FAIL skill: no command blocks found in SKILL.md"
  skill_failed=$((skill_failed + 1))
fi

# Verify all four G5 build targets produced by SKILL.md commands.
skill_targets=0
if wasm-validate build/skill-g5.wasm 2>"$tmp/sk-t.err" &&
   [ -z "$(build/notraptool build/skill-g5.wasm 2>&1)" ] &&
   [ "$(node test/run-wasm.mjs build/skill-g5.wasm cbCount)" = "3" ] &&
   [ "$(node test/run-wasm.mjs build/skill-g5.wasm topCount)" = "2" ] &&
   [ "$(node test/run-wasm.mjs build/skill-g5.wasm rwCount)" = "3" ]; then
  skill_targets=$((skill_targets + 1))
else
  echo "FAIL skill g5 wasm verification"
  skill_failed=$((skill_failed + 1))
fi
if [ -z "$(build/esmtool build/skill-g5.mjs 2>&1)" ] &&
   ! rg -q '\bthrow\b' build/skill-g5.mjs &&
   [ "$(node test/run-esm.mjs build/skill-g5.mjs cbCount)" = "3" ] &&
   [ "$(node test/run-esm.mjs build/skill-g5.mjs topCount)" = "2" ] &&
   [ "$(node test/run-esm.mjs build/skill-g5.mjs rwCount)" = "3" ]; then
  skill_targets=$((skill_targets + 1))
else
  echo "FAIL skill g5 esm verification"
  skill_failed=$((skill_failed + 1))
fi
if build/rvtool build/skill-g5.elf --check >/dev/null 2>&1 &&
   [ "$(printf 'cbCount\ntopCount\nrwCount\n' | build/rvtool build/skill-g5.elf --run 2>/dev/null | tr '\n' ' ')" = "3 2 3 " ]; then
  skill_targets=$((skill_targets + 1))
else
  echo "FAIL skill g5 riscv verification"
  skill_failed=$((skill_failed + 1))
fi
if build/evmtool verify build/skill-g5.evm.hex >/dev/null 2>&1; then
  skill_targets=$((skill_targets + 1))
else
  echo "FAIL skill g5 evm verification"
  skill_failed=$((skill_failed + 1))
fi
rm -f build/skill-g4.db build/skill-g5.wasm build/skill-g5.mjs build/skill-g5.elf build/skill-g5.evm.hex
fail=$((fail + skill_failed))
echo "skill: $skill_examples examples checked, $skill_cmds commands replayed, $skill_targets targets verified, $skill_failed failed"

# U3 + U4 (Q-S11-2 (a), Q-S11-3 (a), Q-S11-4 (a)): docs/TOKENS.md offline count reproduction.
tokens_files=0
tokens_bad=0
for tg in g1 g2 g3 g4 g5; do
  for tf in "examples/skill/$tg.lang" "test/baseline/$tg.py" "test/baseline/$tg.rs"; do
    if [ -s "$tf" ]; then
      tokens_files=$((tokens_files + 1))
    else
      echo "FAIL tokens: missing or empty $tf"
      tokens_bad=1
    fi
  done
done
tokens_rc=0
build/tokcount examples/skill test/baseline >"$tmp/tok.table" 2>"$tmp/tok.err" || tokens_rc=$?
awk '$0 == "<!-- tokcount:end -->" { on = 0 } on { print } $0 == "<!-- tokcount:begin -->" { on = 1 }' docs/TOKENS.md >"$tmp/tok.doc"
if [ "$tokens_rc" -ne 0 ] || [ -s "$tmp/tok.err" ] || [ ! -s "$tmp/tok.doc" ] || ! cmp -s "$tmp/tok.table" "$tmp/tok.doc"; then
  echo "FAIL tokens: docs/TOKENS.md table does not match build/tokcount output"
  tokens_bad=1
fi
if ! rg -q -F 'not the counts of a model tokenizer' docs/TOKENS.md; then
  echo "FAIL tokens: docs/TOKENS.md missing offline-estimate disclaimer"
  tokens_bad=1
fi
fail=$((fail + tokens_bad))
if [ "$tokens_bad" -eq 0 ]; then
  echo "tokens: $tokens_files files counted, table reproduced"
else
  echo "tokens: $tokens_files files counted, table NOT reproduced"
fi

# S12: M3 discovery and x402 payment manifests (langc serve, server.json,
# docs/openapi.yaml, llms.txt, .well-known/ai-donate.json, funding.json; Q-S12-1 to Q-S12-4).
s12_rc=0
rg -n '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' \
    src/serve.c src/serve_cfg.c src/serve_net.c src/base64.c src/rvexec.c \
    gen/assets.c test/servetool.c test/disctool.c >/dev/null 2>&1 || s12_rc=$?
if [ "$s12_rc" -ne 1 ]; then
  echo "FAIL s12 R1 static scan: banned call or float/double in S12 serve sources or tools"
  fail=$((fail + 1))
fi

# S13: R1 static scan over all 35 remaining shipped src/ files (Q-S13-2 (a)).
# Explicit paths (no glob) so any renamed or missing file fails with rc 2.
# The single allowed hit is the pinned comment in src/front/eval.c:1614 (a CHECKER_FILES member).
s13_expect='src/front/eval.c:1614:   Bound: |sim| <= 768 * 2^30 < 2^40, no float, no overflow. */'
printf '%s\n' "$s13_expect" >"$tmp/s13-r1.expect"
s13_rc=0
rg -n -H --no-heading --color=never '\b(abort|exit|_Exit|assert|strtod|strtof|getenv|raise)[[:space:]]*\(|\b(float|double)\b' \
    src/assets.h src/base/keccak.h src/base/sha256.c src/base/sha256.h \
    src/base64.h src/check_json.h src/esm.h src/evm.h src/fmt.h \
    src/front/ast.h src/front/base.c src/front/base.h src/front/check.c \
    src/front/check.h src/front/core.h src/front/eval.c src/front/front.c \
    src/front/front.h src/front/lexer.c src/front/lexer.h src/front/lower.c \
    src/front/lower.h src/front/parser.c src/front/parser.h \
    src/ir.h src/jsonin.h src/main.c src/mcp.h src/riscv.h src/rvexec.h \
    src/serve.h src/serve_cfg.h src/serve_net.h src/target.h src/wasmop.h \
    >"$tmp/s13-r1.txt" 2>"$tmp/s13-r1.err" || s13_rc=$?
if [ "$s13_rc" -ne 0 ] || [ -s "$tmp/s13-r1.err" ] || ! cmp -s "$tmp/s13-r1.txt" "$tmp/s13-r1.expect"; then
  echo "FAIL s13 R1 shipped scan: rc=$s13_rc hits=$(wc -l <"$tmp/s13-r1.txt" | tr -d ' ') err=$(head -n 1 "$tmp/s13-r1.err")"
  fail=$((fail + 1))
else
  echo "r1 shipped scan: 35 files checked, 1 allowed comment"
fi

serve_rows=0
for sv_f in test/serve/row-*.in; do
  sv_name=$(basename "$sv_f" .in)
  sv_code=$(printf '%s\n' "$sv_name" | cut -d- -f2)
  status=0
  build/langc serve --stdio --config docs/serve.example.json <"$sv_f" >"$tmp/sv.out" 2>"$tmp/sv.err" || status=$?
  sv_line=$(head -n 1 "$tmp/sv.out" | cut -c1-12)
  if [ "$status" -ne 0 ] || [ -s "$tmp/sv.err" ] || [ "$sv_line" != "HTTP/1.1 $sv_code" ]; then
    echo "FAIL serve stdio $sv_name: rc=$status line=$sv_line err=$(head -n 1 "$tmp/sv.err")"
    fail=$((fail + 1))
  else
    case "$sv_name" in
      row-402-check-laws)
        if ! rg -q -F 'PAYMENT-REQUIRED: ' "$tmp/sv.out" || ! rg -q -F '"amount":"10000"' "$tmp/sv.out"; then
          echo "FAIL serve stdio $sv_name: missing PAYMENT-REQUIRED or price 10000"
          fail=$((fail + 1))
        fi
        ;;
      row-402-replay-apply)
        if ! rg -q -F 'PAYMENT-REQUIRED: ' "$tmp/sv.out" || ! rg -q -F '"amount":"50000"' "$tmp/sv.out"; then
          echo "FAIL serve stdio $sv_name: missing PAYMENT-REQUIRED or price 50000"
          fail=$((fail + 1))
        fi
        ;;
      row-402-xpayment)
        if ! rg -q -F 'PAYMENT-REQUIRED: ' "$tmp/sv.out" || ! rg -q -F 'X-PAYMENT is not supported' "$tmp/sv.out"; then
          echo "FAIL serve stdio $sv_name: missing X-PAYMENT v1 refusal"
          fail=$((fail + 1))
        fi
        ;;
      row-503-verify-txn-nodb)
        if ! rg -q -F 'verify-txn requires --db PATH' "$tmp/sv.out"; then
          echo "FAIL serve stdio $sv_name: missing --db refusal message"
          fail=$((fail + 1))
        fi
        ;;
    esac
    serve_rows=$((serve_rows + 1))
  fi
done

# --db enables /v1/verify-txn 402 offer in --stdio (never pays, DB unchanged).
status=0
build/langc --db "$tmp/s10-mcp.db" serve --stdio --config docs/serve.example.json \
  <test/serve/row-503-verify-txn-nodb.in >"$tmp/sv.out" 2>"$tmp/sv.err" || status=$?
sv_line=$(head -n 1 "$tmp/sv.out" | cut -c1-12)
if [ "$status" -ne 0 ] || [ -s "$tmp/sv.err" ] || [ "$sv_line" != "HTTP/1.1 402" ] ||
   ! rg -q -F 'PAYMENT-REQUIRED: ' "$tmp/sv.out" || ! rg -q -F '"amount":"20000"' "$tmp/sv.out"; then
  echo "FAIL serve stdio verify-txn-db-402: rc=$status line=$sv_line"
  fail=$((fail + 1))
else
  serve_rows=$((serve_rows + 1))
fi

# Reversed flag order and --log append in --stdio.
rm -f "$tmp/s12-stdio.log"
status=0
build/langc serve --config docs/serve.example.json --stdio --log "$tmp/s12-stdio.log" \
  <test/serve/row-200-server.in >"$tmp/sv.out" 2>"$tmp/sv.err" || status=$?
st2=0
build/langc serve --stdio --log "$tmp/s12-stdio.log" --config docs/serve.example.json \
  <test/serve/row-402-check-laws.in >"$tmp/sv2.out" 2>"$tmp/sv2.err" || st2=$?
printf '%s\n%s\n' \
  '{"route":"/server.json","status":200,"settled":false}' \
  '{"route":"/v1/check-laws","status":402,"settled":false}' >"$tmp/s12-stdio.want"
if [ "$status" -ne 0 ] || [ "$st2" -ne 0 ] || [ -s "$tmp/sv.err" ] || [ -s "$tmp/sv2.err" ] ||
   ! cmp -s "$tmp/s12-stdio.want" "$tmp/s12-stdio.log"; then
  echo "FAIL serve stdio flag-order/log: rc=$status/$st2"
  fail=$((fail + 1))
else
  serve_rows=$((serve_rows + 1))
fi

# Serve CLI usage and config refusals (exit 2, empty stdout).
serve_cli=0
serve_refuse() {
  _sr_label="$1"
  _sr_code="$2"
  shift 2
  status=0
  "$@" </dev/null >"$tmp/sr.out" 2>"$tmp/sr.err" || status=$?
  first=$(head -n 1 "$tmp/sr.err")
  case "$status:$first" in
    "2:langc: $_sr_code: "*)
      if [ -s "$tmp/sr.out" ]; then
        echo "FAIL serve cli $_sr_label: non-empty stdout"
        fail=$((fail + 1))
      fi
      ;;
    *)
      echo "FAIL serve cli $_sr_label: rc=$status err=$first"
      fail=$((fail + 1))
      ;;
  esac
  serve_cli=$((serve_cli + 1))
}
printf '%s\n' '{"network":"eip155:84532","asset":"0x036CbD53842c5426634e7929541eC2318f3dCF7e","payTo":"0x000000000000000000000000000000000000dEaD","prices":{"/v1/verify-txn":"20000","/v1/check-laws":"10000","/v1/replay-apply":"50000"},"facilitatorUrl":"http://example.invalid:4021"}' >"$tmp/s12-bad-cfg.json"
serve_refuse no-args USAGE build/langc serve
serve_refuse no-cfg USAGE build/langc serve --stdio
serve_refuse no-mode USAGE build/langc serve --config docs/serve.example.json
serve_refuse both-modes USAGE build/langc serve --stdio --port 8402 --config docs/serve.example.json
serve_refuse port-zero USAGE build/langc serve --port 0 --config docs/serve.example.json
serve_refuse port-lead-zero USAGE build/langc serve --port 08402 --config docs/serve.example.json
serve_refuse port-high USAGE build/langc serve --port 65536 --config docs/serve.example.json
serve_refuse dup-stdio USAGE build/langc serve --stdio --stdio --config docs/serve.example.json
serve_refuse extra-arg USAGE build/langc serve --stdio --config docs/serve.example.json extra
serve_refuse missing-cfg IO build/langc serve --stdio --config "$tmp/s12-missing.json"
serve_refuse non-loopback-fac USAGE build/langc serve --stdio --config "$tmp/s12-bad-cfg.json"
echo "serve stdio: $serve_rows rows checked; cli refusals: $serve_cli checked"

status=0
serve_pay_out=$(build/servetool "$tmp/s12-pay.log" "$tmp" 2>&1) || status=$?
if [ "$status" -ne 0 ] || ! printf '%s\n' "$serve_pay_out" | rg -q '^serve pay: [0-9]+ rows checked$'; then
  echo "FAIL servetool: rc=$status out=$serve_pay_out"
  fail=$((fail + 1))
else
  echo "$serve_pay_out"
fi

status=0
disc_out=$(build/disctool "$tmp" 2>&1) || status=$?
if [ "$status" -ne 0 ] || [ "$disc_out" != "discovery: 5 files checked, 4 served routes matched, 0 failed" ]; then
  echo "FAIL disctool: rc=$status out=$disc_out"
  fail=$((fail + 1))
else
  echo "$disc_out"
fi

rm -rf "$tmp"

if rg -n -g '!design/DESIGN.md' '\x{2013}|\x{2014}' . >/dev/null; then
  echo "FAIL: an em-dash or en-dash is in the kit"
  fail=$((fail + 1))
fi
echo "gate: $fail failures"
[ "$fail" -eq 0 ]
