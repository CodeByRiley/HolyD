# HolyD , standalone build.
#
#   make            build holyd (Linux) or holyd.exe (Windows)
#   make test       run every script under tests/
#   make gui        build, then open the windowing sample
#   make compile HD=path/to/script.hd   build that script into a binary
#   make run     HD=path/to/script.hd   build it and run it
#   make difftest   run tests/ on the VM and compiled, and diff them
#   make clean
#
# Host implementations:
#   - Windows: src/runtime/ffi/ffi_win32.c
#   - Linux:   src/runtime/ffi/ffi_linux.c, over src/platform/sdl/window.c
#   - TOS:     src/runtime/ffi/ffi_tos.c (built inside the TOS tree; see README.md)

UNAME_S := $(shell uname -s 2>/dev/null || echo Windows)

ifeq ($(OS),Windows_NT)
    HOST_OS ?= windows
else ifeq ($(UNAME_S),Linux)
    HOST_OS ?= linux
endif

CC      ?= gcc
CFLAGS  ?= -std=gnu11 -O2 -Wall -Wextra

ifeq ($(HOST_OS),windows)
	EXE_EXT := .exe
	FFI_SRC := src/runtime/ffi/ffi_win32.c
	LIBS    := -lgdi32 -luser32 -lws2_32
	DEFINES := -DHOLYD_HOST_WINDOWS
else ifeq ($(HOST_OS),linux)
	EXE_EXT :=
	FFI_SRC := src/runtime/ffi/ffi_linux.c src/platform/sdl/window.c
	LIBS    := -lm -pthread
	DEFINES := -DHOLYD_HOST_LINUX -D_GNU_SOURCE
	CFLAGS += $(shell pkg-config --cflags sdl3)
	LIBS   += $(shell pkg-config --libs sdl3)
else
	$(error Unsupported host OS: $(HOST_OS))
endif

BIN     ?= holyd$(EXE_EXT)

# Platform adapters under src/platform select HolyD's standalone graphics,
# image, font, and keycode implementations. Gaia (formerly TOS)
# defines HOLYD_TARGET_TOS=1 and selects its own libgaia interfaces instead.
INCLUDES := -I src

# What a transpiled program links against: value semantics, the natives, and
# the host. No lexer, parser or VM , generated C is already past those.
RUNTIME_SRCS := \
	src/runtime/runtime.c \
	src/runtime/eval.c \
	src/runtime/ffi/ffi.c \
	$(FFI_SRC) \
	src/platform/standalone/gfx.c \
	src/platform/standalone/bmp.c

SRCS := \
	src/main.c \
	src/driver/cli.c \
	src/driver/driver.c \
	src/driver/test_runner.c \
	src/semantic/resolve.c \
	src/semantic/typecheck.c \
	src/runtime/vm/compiler.c \
	src/backend/target.c \
	src/backend/c/emit_c.c \
	src/backend/x64/abi/abi.c \
	src/backend/x64/assembly/asm_writer.c \
	src/backend/x64/assembly/emit_asm.c \
	src/backend/x64/codegen/codegen.c \
	src/backend/pe/emit_pe.c \
	src/frontend/lexer/lexer.c \
	src/frontend/parser/parser.c \
	src/frontend/ast/ast.c \
	src/frontend/ast/type_syntax.c \
	$(RUNTIME_SRCS)

.PHONY: all
all: $(BIN)

$(BIN): $(SRCS)
	$(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) $(SRCS) -o $@ $(LIBS)

# --test scans the tests/ directory and waits for each script, so everything
# in there has to finish on its own. Scripts that wait on a person or on the
# network live in samples/ and are run by path.
.PHONY: test
test: $(BIN)
	./$(BIN) --test tests

.PHONY: gui
gui: $(BIN)
	./$(BIN) samples/gui.hd

# Compile one script into a standalone executable, through either backend.
#
#   make compile HD=samples/gui.hd              -> build/gui (or .exe)
#   make compile HD=samples/gui.hd OUT=g        -> g
#   make compile HD=tests/hello.hd BACKEND=asm  -> via x86-64 assembly
#   make run     HD=tests/hello.hd              -> build it, then run it
BUILD_DIR ?= build
HD        ?= tests/hello.hd
BACKEND   ?= c
HD_NAME    = $(basename $(notdir $(HD)))
OUT       ?= $(BUILD_DIR)/$(HD_NAME)$(EXE_EXT)

ifeq ($(BACKEND),asm)
EMIT_FLAG  = --emit-asm
GEN_SRC    = $(BUILD_DIR)/$(HD_NAME).s
else
EMIT_FLAG  = --emit-c
GEN_SRC    = $(BUILD_DIR)/$(HD_NAME).c
endif

.PHONY: compile
compile: $(BIN)
	@test -f "$(HD)" || { echo "make compile: no such script: $(HD)"; exit 1; }
	@mkdir -p $(BUILD_DIR)
	./$(BIN) $(EMIT_FLAG) $(HD) -o $(GEN_SRC)
	$(CC) $(CFLAGS) $(DEFINES) $(INCLUDES) $(GEN_SRC) $(RUNTIME_SRCS) -o $(OUT) $(LIBS)
	@echo "make compile: $(OUT)"

.PHONY: run
run: compile
	@./$(OUT)

# Runs every script under tests/ twice , once on the VM, once compiled , and
# fails if the two disagree on stdout or exit status. `difftest-asm` does the
# same through the assembly backend, and `difftest-all` runs both, which is
# what tells a codegen bug apart from a runtime one.
.PHONY: difftest
difftest: $(BIN)
	./tools/difftest.sh

.PHONY: difftest-asm
difftest-asm: $(BIN)
	BACKEND=asm ./tools/difftest.sh

.PHONY: difftest-all
difftest-all: difftest difftest-asm

.PHONY: clean
clean:
	rm -f holyd holyd.exe $(BIN) a.exe a.out
	rm -rf $(BUILD_DIR)
	rm -f tests/*.hd.c samples/*.hd.c tests/*.hd.s samples/*.hd.s
