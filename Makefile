# Builds the graft-lang kernel on the tcc-wasm host with TinyCC. S2 ports
# the Cubical TT kernel and R1 no-trap checker from notary-lang 1bcab14.
# See README.md.
TCC ?= tcc
CC ?= cc
CFLAGS = -std=c99 -Wall -Werror -Isrc
CLANG_FLAGS = -std=c99 -Wall -Wextra -Wswitch-enum -Werror -fsyntax-only -Isrc
FRONT = src/front/base.c src/front/lexer.c src/front/parser.c src/front/front.c src/front/eval.c src/front/check.c src/front/lower.c
BASE = src/base/sha256.c src/base/keccak.c
DB_SRC = src/db/db.c src/db/tree.c src/db/store.c src/db/export.c src/db/query.c src/db/txn.c
DB_OBJ = build/db/db.o build/db/tree.o build/db/store.o build/db/export.o build/db/query.o build/db/txn.o
MODEL_SRC = src/model/model.c src/model/http.c src/model/embed.c src/model/apply.c src/model/bind.c src/model/rewrite.c
MODEL_OBJ = build/model/model.o build/model/http.o build/model/embed.o build/model/apply.o build/model/bind.o build/model/rewrite.o
TARGET = src/wasm.c src/esm.c src/riscv.c src/evm.c
AGENT = src/fmt.c src/check_json.c src/jsonin.c src/mcp.c
SERVE = src/serve.c src/serve_cfg.c src/serve_net.c src/base64.c src/rvexec.c
SRC = src/main.c $(BASE) $(FRONT) $(TARGET) $(AGENT) $(SERVE)
FRONT_TOOL = test/fronttool.c $(BASE) $(filter-out src/front/front.c src/front/lower.c,$(FRONT))
PATH_TOOL = test/pathtool.c $(BASE) $(filter-out src/front/front.c src/front/lower.c,$(FRONT))
NOTRAP_TOOL = test/notraptool.c
ESM_TOOL = test/esmtool.c
RV_TOOL = test/rvtool.c src/rvexec.c $(BASE)
RVCHECK_TOOL = test/rvchecktool.c src/riscv.c
EVM_TOOL = test/evmtool.c src/evm.c $(BASE) $(DB_SRC) $(filter-out src/front/lower.c,$(FRONT))
STORE_TOOL = test/storetool.c $(BASE) $(DB_SRC) $(filter-out src/front/lower.c,$(FRONT))
MODEL_TOOL = test/modeltool.c $(BASE) $(DB_SRC) $(MODEL_SRC) $(filter-out src/front/lower.c,$(FRONT))
FMT_TOOL = test/fmttool.c src/fmt.c src/check_json.c $(BASE) $(filter-out src/front/lower.c,$(FRONT))
MCP_TOOL = test/mcptool.c src/jsonin.c src/front/base.c
SKILL_TOOL = test/skilltool.c
TOK_TOOL = test/tokcount.c
SERVE_SRC = $(filter-out src/main.c,$(SRC))
SERVE_TOOL = test/servetool.c $(SERVE_SRC)
DISC_TOOL = test/disctool.c $(SERVE_SRC)
CHECKER_TOOL = src/db/checkerhashtool.c $(BASE)
CHECKER_FILES = domain/domain.lang src/db/tree.c src/db/tree.h $(filter-out src/front/lower.c src/front/lower.h,$(wildcard src/front/*.c src/front/*.h))
HEADERS = $(wildcard src/*.h src/base/*.h src/front/*.h src/db/*.h src/model/*.h)

.PHONY: build check check-clang clean probe-sqlite
.DELETE_ON_ERROR:

build: build/langc build/fronttool build/pathtool build/notraptool build/esmtool build/rvtool build/rvchecktool build/evmtool build/storetool build/modeltool build/fmttool build/mcptool build/skilltool build/tokcount build/servetool build/disctool build/checker_hash.h

build/domain.c: domain/domain.lang gen/embed.c
	mkdir -p build
	$(TCC) -run gen/embed.c domain/domain.lang build/domain.c

ASSETS = llms.txt docs/openapi.yaml .well-known/ai-donate.json server.json

build/assets.c: $(ASSETS) gen/assets.c
	mkdir -p build
	$(TCC) -run gen/assets.c build/assets.c asset_llms llms.txt asset_openapi docs/openapi.yaml asset_donate .well-known/ai-donate.json asset_server server.json

build/checkerhashtool: $(CHECKER_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/checkerhashtool $(CHECKER_TOOL)

build/checker_hash.h: build/checkerhashtool $(CHECKER_FILES)
	build/checkerhashtool header . build/checker_hash.h

build/db/%.o: src/db/%.c $(HEADERS) vendor/sqlite/sqlite3.h
	mkdir -p build/db
	$(TCC) $(CFLAGS) -Ivendor/sqlite -c -o $@ $<

build/model/%.o: src/model/%.c $(HEADERS) vendor/sqlite/sqlite3.h
	mkdir -p build/model
	$(TCC) $(CFLAGS) -Ivendor/sqlite -c -o $@ $<

build/langc: $(SRC) $(HEADERS) build/domain.c build/assets.c build/checker_hash.h $(DB_OBJ) $(MODEL_OBJ) build/probe/sqlite3.o
	$(TCC) $(CFLAGS) -Ivendor/sqlite -Ibuild -o build/langc $(SRC) $(DB_OBJ) $(MODEL_OBJ) build/domain.c build/assets.c build/probe/sqlite3.o

build/fronttool: $(FRONT_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/fronttool $(FRONT_TOOL)

build/pathtool: $(PATH_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/pathtool $(PATH_TOOL)

build/notraptool: $(NOTRAP_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/notraptool $(NOTRAP_TOOL)

build/esmtool: $(ESM_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/esmtool $(ESM_TOOL)

build/rvtool: $(RV_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/rvtool $(RV_TOOL)

build/rvchecktool: $(RVCHECK_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/rvchecktool $(RVCHECK_TOOL)

build/evmtool: test/evmtool.c src/evm.c $(BASE) $(DB_OBJ) $(filter-out src/front/lower.c,$(FRONT)) $(HEADERS) build/domain.c build/checker_hash.h build/probe/sqlite3.o
	mkdir -p build
	$(TCC) $(CFLAGS) -Ivendor/sqlite -Ibuild -o build/evmtool test/evmtool.c src/evm.c $(BASE) $(DB_OBJ) $(filter-out src/front/lower.c,$(FRONT)) build/domain.c build/probe/sqlite3.o

build/storetool: test/storetool.c $(BASE) $(DB_OBJ) $(filter-out src/front/lower.c,$(FRONT)) $(HEADERS) build/domain.c build/checker_hash.h build/probe/sqlite3.o
	mkdir -p build
	$(TCC) $(CFLAGS) -Ivendor/sqlite -Ibuild -o build/storetool test/storetool.c $(BASE) $(DB_OBJ) $(filter-out src/front/lower.c,$(FRONT)) build/domain.c build/probe/sqlite3.o

build/modeltool: test/modeltool.c $(BASE) $(DB_OBJ) $(MODEL_OBJ) $(filter-out src/front/lower.c,$(FRONT)) $(HEADERS) build/domain.c build/checker_hash.h build/probe/sqlite3.o
	mkdir -p build
	$(TCC) $(CFLAGS) -Ivendor/sqlite -Ibuild -o build/modeltool test/modeltool.c $(BASE) $(DB_OBJ) $(MODEL_OBJ) $(filter-out src/front/lower.c,$(FRONT)) build/domain.c build/probe/sqlite3.o

build/fmttool: $(FMT_TOOL) $(HEADERS) build/domain.c
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/fmttool $(FMT_TOOL) build/domain.c

build/mcptool: $(MCP_TOOL) $(HEADERS)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/mcptool $(MCP_TOOL)

build/skilltool: $(SKILL_TOOL)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/skilltool $(SKILL_TOOL)

build/tokcount: $(TOK_TOOL)
	mkdir -p build
	$(TCC) $(CFLAGS) -o build/tokcount $(TOK_TOOL)

build/servetool: $(SERVE_TOOL) $(HEADERS) build/domain.c build/assets.c build/checker_hash.h $(DB_OBJ) $(MODEL_OBJ) build/probe/sqlite3.o
	mkdir -p build
	$(TCC) $(CFLAGS) -Ivendor/sqlite -Ibuild -o build/servetool $(SERVE_TOOL) $(DB_OBJ) $(MODEL_OBJ) build/domain.c build/assets.c build/probe/sqlite3.o

build/disctool: $(DISC_TOOL) $(HEADERS) build/domain.c build/assets.c build/checker_hash.h $(DB_OBJ) $(MODEL_OBJ) build/probe/sqlite3.o
	mkdir -p build
	$(TCC) $(CFLAGS) -Ivendor/sqlite -Ibuild -o build/disctool $(DISC_TOOL) $(DB_OBJ) $(MODEL_OBJ) build/domain.c build/assets.c build/probe/sqlite3.o

# The SQLite amalgamation probe of slice S1. PIN gives the SQLite version.
SQLITE_FLAGS = -DSQLITE_THREADSAFE=0 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_DQS=0 -DSQLITE_DEFAULT_MEMSTATUS=0 -DSQLITE_DISABLE_INTRINSIC

build/probe/sqlite3.o: vendor/sqlite/sqlite3.c vendor/sqlite/sqlite3.h
	mkdir -p build/probe
	$(TCC) $(SQLITE_FLAGS) -c -o build/probe/sqlite3.o vendor/sqlite/sqlite3.c

build/probe/sqlite-probe: probe/sqlite-probe.c src/db/schema.h build/probe/sqlite3.o
	$(TCC) $(CFLAGS) -Ivendor/sqlite -o build/probe/sqlite-probe probe/sqlite-probe.c build/probe/sqlite3.o

probe-sqlite: build/probe/sqlite-probe
	@tmp=$$(mktemp -d "$${TMPDIR:-/tmp}/graft-sqlite.XXXXXXXX") || exit; \
	trap 'rm -rf "$$tmp"' EXIT; \
	out=$$(build/probe/sqlite-probe "$$tmp/graft.db"); status=$$?; \
	printf '%s\n' "$$out"; \
	[ "$$status" -eq 0 ] || exit "$$status"; \
	case "$$out" in "PROBE OK "*" foreign_keys 1") ;; *) exit 1 ;; esac

check-clang: build/domain.c build/assets.c build/checker_hash.h
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite -Ibuild $(SRC) $(DB_SRC) $(MODEL_SRC) build/domain.c build/assets.c
	$(CC) $(CLANG_FLAGS) $(FRONT_TOOL)
	$(CC) $(CLANG_FLAGS) $(PATH_TOOL)
	$(CC) $(CLANG_FLAGS) $(NOTRAP_TOOL)
	$(CC) $(CLANG_FLAGS) $(ESM_TOOL)
	$(CC) $(CLANG_FLAGS) $(RV_TOOL)
	$(CC) $(CLANG_FLAGS) $(RVCHECK_TOOL)
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite -Ibuild $(EVM_TOOL) build/domain.c
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite -Ibuild $(STORE_TOOL) build/domain.c
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite -Ibuild $(MODEL_TOOL) build/domain.c
	$(CC) $(CLANG_FLAGS) $(FMT_TOOL) build/domain.c
	$(CC) $(CLANG_FLAGS) $(MCP_TOOL)
	$(CC) $(CLANG_FLAGS) $(SKILL_TOOL)
	$(CC) $(CLANG_FLAGS) $(TOK_TOOL)
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite -Ibuild $(SERVE_TOOL) $(DB_SRC) $(MODEL_SRC) build/domain.c build/assets.c
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite -Ibuild $(DISC_TOOL) $(DB_SRC) $(MODEL_SRC) build/domain.c build/assets.c
	$(CC) $(CLANG_FLAGS) $(CHECKER_TOOL)
	$(CC) $(CLANG_FLAGS) -Ivendor/sqlite probe/sqlite-probe.c

check: build/langc build/fronttool build/pathtool build/notraptool build/esmtool build/rvtool build/rvchecktool build/evmtool build/storetool build/modeltool build/fmttool build/mcptool build/skilltool build/tokcount build/servetool build/disctool build/probe/sqlite-probe check-clang
	sh test/gate.sh
	sh test/review.sh
	build/fronttool
	build/pathtool

clean:
	rm -rf build
