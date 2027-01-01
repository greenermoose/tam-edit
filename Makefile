CC ?= cc
PKG_CONFIG ?= pkg-config
LUA ?= lua5.5
TIMING ?= 1
export TIMING

# The timer needs Lua 5.5 with the bit and ffi modules that tam-moon installs.
# Without them, or with "make MAKE_TIMER=", the same stages run without
# progress lines, times, stall checks or the block on sudo and pkexec in tests.
ifneq ($(origin MAKE_TIMER),command line)
MAKE_TIMER  := $(LUA) $(CURDIR)/tools/make-timer.lua
ifneq ($(shell TAM_MAKE_STAGE_WAIT_FILE= $(MAKE_TIMER) wait true >/dev/null 2>&1 && echo yes),yes)
MAKE_TIMER  :=
ifeq ($(MAKELEVEL),0)
$(warning no timing, stall checks or root block: $(LUA) cannot load bit and ffi; install tam-moon)
endif
endif
endif
RUN_SESSION  = $(if $(MAKE_TIMER),$(MAKE_TIMER) session,sh -c 'shift; exec "$$@"' _)
RUN_STAGE    = $(if $(MAKE_TIMER),$(MAKE_TIMER) run,sh -c 'shift; exec "$$@"' _)
RUN_EACH     = $(if $(MAKE_TIMER),$(MAKE_TIMER) each,sh -c 'shift; for c; do sh -c "$$c" || exit 1; done' _)
# Build stages use every CPU, or share the jobs of an outer "make -j".
JOBS        ?= $(shell nproc)
PAR          = $(if $(findstring jobserver,$(MAKEFLAGS)),,-j$(JOBS))

CFLAGS ?= -O2 -Wall -Wextra -Wpedantic
override CFLAGS += -std=c17 -g -Isrc -Idata -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE \
	-DTAM_EDIT_VERSION=\"$(VERSION)\"
LDFLAGS ?=

# Single source of the version. See "Milestones and versions" in ROADMAP.md.
VERSION := $(shell tr -d '[:space:]' < VERSION)
PREFIX ?= $(HOME)/.local

# Where libtam is: LIBTAM_PREFIX when you name it, then PKG_CONFIG_PATH, then
# the development install in ~/.local.
ifneq ($(LIBTAM_PREFIX),)
ifeq ($(wildcard $(LIBTAM_PREFIX)/lib/pkgconfig/libtam.pc),)
$(error LIBTAM_PREFIX=$(LIBTAM_PREFIX) has no lib/pkgconfig/libtam.pc)
endif
endif
export PKG_CONFIG_PATH := $(if $(LIBTAM_PREFIX),$(LIBTAM_PREFIX)/lib/pkgconfig:)$(if $(PKG_CONFIG_PATH),$(PKG_CONFIG_PATH):)$(HOME)/.local/lib/pkgconfig

# libtam, and tam-atom for the window. Both are linked in.
LIBTAM_MIN    := 0.64.0
LIBTAM_CFLAGS := $(shell $(PKG_CONFIG) --cflags libtam-tui 2>/dev/null)
LIBTAM_LIBS   := $(shell $(PKG_CONFIG) --libs libtam-tui 2>/dev/null)
LIBTAM_OK     := $(shell $(PKG_CONFIG) --atleast-version=$(LIBTAM_MIN) libtam-tui 2>/dev/null && echo yes)
# tam-atom's grid came with 0.6.36, so its header is the version check.
ATOM_PREFIX   ?= $(or $(shell $(PKG_CONFIG) --variable=prefix tam-atom 2>/dev/null),$(HOME)/.local)
ATOM_CFLAGS    = -I$(ATOM_PREFIX)/include
ATOM_OK       := $(shell test -f $(ATOM_PREFIX)/include/atom/grid.h && echo yes)
LIBATOM       ?= $(ATOM_PREFIX)/lib/libatom.a
LIBTAM_ARCHIVES := $(shell $(PKG_CONFIG) --variable=archives libtam-tui 2>/dev/null)

BUILD = build
# A tam-pane build for the headless check; skipped when it is missing.
TAM_PANE ?= ../tam-pane/build/tam-pane
BIN = $(BUILD)/tam-edit
TEST_BIN = $(BUILD)/test_editor
TEST_ASAN_BIN = $(BUILD)/test_asan

CORE_SRCS = src/editor.c src/cursor.c src/undo.c src/actions.c src/prompt.c src/clipboard.c src/render.c src/buffer.c src/pane.c src/mouse.c src/config.c src/colorscheme.c src/regex.c src/syntax.c src/encoding.c src/shell.c src/search.c src/complete.c src/text.c
DATA_SRCS = data/syntax_data.c data/colorschemes_data.c data/help_data.c
SRCS = src/main.c src/window.c $(CORE_SRCS)
OBJS = $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
DATA_OBJS = $(patsubst data/%.c,$(BUILD)/data_%.o,$(DATA_SRCS))
TEST_SRCS = $(CORE_SRCS) $(DATA_SRCS) tests/test_editor.c tests/test_milestone1.c tests/test_milestone2.c tests/test_milestone3.c tests/test_milestone4.c tests/test_milestone5.c tests/test_mouse.c

.PHONY: all _all test _test test-asan _test-asan test-pty _test-pty fuzz _fuzz clean _clean install _install uninstall _uninstall check-deps _check-deps gen-data _gen-data

all:
	+@$(RUN_SESSION) "tam-edit: all" $(MAKE) --no-print-directory _all

_all:
	+@$(RUN_STAGE) "Build tam-edit" $(MAKE) $(PAR) --no-print-directory $(BIN)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.c Makefile | $(BUILD)
	@test -n "$(LIBTAM_OK)" || { \
		echo "tam-edit: libtam-tui $(LIBTAM_MIN) or later not found; add its pkg-config directory to PKG_CONFIG_PATH" >&2; \
		exit 1; }
	@test -n "$(ATOM_OK)" || { \
		echo "tam-edit: tam-atom 0.6.36 or later not found; set ATOM_PREFIX to where it is installed" >&2; \
		exit 1; }
	$(CC) $(CFLAGS) $(LIBTAM_CFLAGS) $(ATOM_CFLAGS) -MMD -MP -c $< -o $@

# The version is compiled into these.
$(BUILD)/main.o $(BUILD)/text.o $(BUILD)/window.o: VERSION

$(BUILD)/data_%.o: data/%.c Makefile | $(BUILD)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

$(BIN): $(OBJS) $(DATA_OBJS) $(LIBATOM) $(LIBTAM_ARCHIVES)
	$(CC) $(CFLAGS) $(LDFLAGS) $(OBJS) $(DATA_OBJS) $(LIBATOM) $(LIBTAM_LIBS) -lm -o $@

gen-data:
	+@$(RUN_SESSION) "tam-edit: gen-data" $(MAKE) --no-print-directory _gen-data

_gen-data:
	@$(RUN_STAGE) "Generate runtime data" go run ./tools/gen_runtime_data.go

# One object for each file, so that make can compile them side by side.
TEST_OBJS = $(filter-out $(BUILD)/main.o $(BUILD)/window.o,$(OBJS)) $(DATA_OBJS) \
            $(patsubst %.c,$(BUILD)/test-obj/%.o,$(filter tests/%.c,$(TEST_SRCS)))
TEST_ASAN_OBJS = $(TEST_SRCS:%.c=$(BUILD)/test-asan-obj/%.o)

$(BUILD)/test-obj/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) $(LIBTAM_CFLAGS) $(ATOM_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/test-asan-obj/%.o: %.c Makefile
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -fsanitize=address,undefined $(LIBTAM_CFLAGS) $(ATOM_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/test-asan-obj/src/text.o $(BUILD)/test-asan-obj/src/window.o: VERSION

$(TEST_BIN): $(TEST_OBJS) $(LIBTAM_ARCHIVES) | $(BUILD)
	$(CC) $(CFLAGS) $(LDFLAGS) $(TEST_OBJS) $(LIBTAM_LIBS) -o $@

$(TEST_ASAN_BIN): $(TEST_ASAN_OBJS) $(LIBTAM_ARCHIVES) | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined $(LDFLAGS) $(TEST_ASAN_OBJS) $(LIBTAM_LIBS) -o $@

test:
	+@$(RUN_SESSION) "tam-edit: test" $(MAKE) --no-print-directory _test

_test:
	+@$(RUN_STAGE) "Build unit tests" $(MAKE) $(PAR) --no-print-directory $(TEST_BIN) $(BUILD)/test_window $(BIN)
	@$(RUN_STAGE) "Unit tests" $(abspath $(TEST_BIN))
	@$(RUN_STAGE) "Window tests" $(abspath $(BUILD)/test_window)
	@$(RUN_STAGE) "Headless check" sh tests/headless.sh $(BIN) $(TAM_PANE)

# The window, drawn into memory, against the same core as the terminal.
WINDOW_TEST_SRCS = src/window.c tests/test_window.c
TEST_WINDOW_OBJS = $(filter-out $(BUILD)/main.o,$(OBJS)) $(DATA_OBJS) $(BUILD)/test-obj/tests/test_window.o
TEST_WINDOW_ASAN_OBJS = $(patsubst %.c,$(BUILD)/test-asan-obj/%.o,$(CORE_SRCS) $(DATA_SRCS) $(WINDOW_TEST_SRCS))

$(BUILD)/test_window: $(TEST_WINDOW_OBJS) $(LIBATOM) $(LIBTAM_ARCHIVES) | $(BUILD)
	$(CC) $(CFLAGS) $(LDFLAGS) $(TEST_WINDOW_OBJS) $(LIBATOM) $(LIBTAM_LIBS) -lm -o $@

$(BUILD)/test_window_asan: $(TEST_WINDOW_ASAN_OBJS) $(LIBATOM) $(LIBTAM_ARCHIVES) | $(BUILD)
	$(CC) $(CFLAGS) -fsanitize=address,undefined $(LDFLAGS) $(TEST_WINDOW_ASAN_OBJS) $(LIBATOM) $(LIBTAM_LIBS) -lm -o $@

test-asan:
	+@$(RUN_SESSION) "tam-edit: test-asan" $(MAKE) --no-print-directory _test-asan

_test-asan:
	+@$(RUN_STAGE) "Build ASan tests" $(MAKE) $(PAR) --no-print-directory $(TEST_ASAN_BIN) $(BUILD)/test_window_asan
	@$(RUN_STAGE) "ASan tests" $(abspath $(TEST_ASAN_BIN))
	@$(RUN_STAGE) "ASan window tests" $(abspath $(BUILD)/test_window_asan)

test-pty:
	+@$(RUN_SESSION) "tam-edit: test-pty" $(MAKE) --no-print-directory _test-pty

_test-pty:
	+@$(RUN_STAGE) "Build tam-edit" $(MAKE) $(PAR) --no-print-directory $(BIN)
	@$(RUN_STAGE) "PTY smoke tests" $(LUA) tests/test_pty_smoke.lua

FUZZ_CFLAGS = $(CFLAGS) -fsanitize=address,undefined $(LIBTAM_CFLAGS)
fuzz:
	+@$(RUN_SESSION) "tam-edit: fuzz" $(MAKE) --no-print-directory _fuzz

_fuzz:
	@$(RUN_STAGE) "Build and run fuzz harnesses" sh -c '\
		mkdir -p $(BUILD) && \
		$(CC) $(FUZZ_CFLAGS) tests/fuzz/fuzz_regex.c $(CORE_SRCS) $(DATA_SRCS) $(LIBTAM_LIBS) -o $(BUILD)/fuzz_regex && \
		$(CC) $(FUZZ_CFLAGS) tests/fuzz/fuzz_config.c $(CORE_SRCS) $(DATA_SRCS) $(LIBTAM_LIBS) -o $(BUILD)/fuzz_config && \
		$(CC) $(FUZZ_CFLAGS) tests/fuzz/fuzz_syntax.c $(CORE_SRCS) $(DATA_SRCS) $(LIBTAM_LIBS) -o $(BUILD)/fuzz_syntax && \
		$(CC) $(FUZZ_CFLAGS) tests/fuzz/fuzz_input.c $(CORE_SRCS) $(DATA_SRCS) $(LIBTAM_LIBS) -o $(BUILD)/fuzz_input && \
		$(abspath $(BUILD)/fuzz_regex) tests/fuzz/seeds/regex && \
		$(abspath $(BUILD)/fuzz_config) tests/fuzz/seeds/config && \
		$(abspath $(BUILD)/fuzz_syntax) tests/fuzz/seeds/syntax && \
		$(abspath $(BUILD)/fuzz_input) tests/fuzz/seeds/input && \
		echo "tam-edit: all 4 fuzz harnesses passed (ASan+UBSan)"'

# The finished binary must not pull in a shared libtam, ncurses or terminfo.
check-deps:
	+@$(RUN_SESSION) "tam-edit: check-deps" $(MAKE) --no-print-directory _check-deps

_check-deps:
	+@$(RUN_STAGE) "Build tam-edit" $(MAKE) $(PAR) --no-print-directory $(BIN)
	@$(RUN_STAGE) "Check shared dependencies" sh -c '\
		if ldd $(BIN) | grep -Eq "libtam|libncurses|libtinfo|libtcell"; then \
			echo "tam-edit: unexpected shared dependency" >&2; \
			ldd $(BIN) >&2; \
			exit 1; \
		fi; \
		echo "tam-edit: only the C library is linked"'

clean:
	+@$(RUN_SESSION) "tam-edit: clean" $(MAKE) --no-print-directory _clean

_clean:
	@$(RUN_STAGE) "Remove build output" rm -rf $(BUILD)

install:
	+@$(RUN_SESSION) "tam-edit: install" $(MAKE) --no-print-directory _install

_install:
	+@$(RUN_STAGE) "Build tam-edit" $(MAKE) $(PAR) --no-print-directory $(BIN)
	@$(RUN_STAGE) "Install tam-edit" sh -c '\
		install -d $(DESTDIR)$(PREFIX)/bin $(DESTDIR)$(PREFIX)/share/man/man1 $(DESTDIR)$(PREFIX)/share/applications && \
		install -m 755 $(BIN) $(DESTDIR)$(PREFIX)/bin/tam-edit && \
		install -m 644 docs/tam-edit.1 $(DESTDIR)$(PREFIX)/share/man/man1/tam-edit.1 && \
		install -m 644 data/tam-edit.desktop $(DESTDIR)$(PREFIX)/share/applications/tam-edit.desktop && \
		install -Dm644 keys/tam-edit.keys $(DESTDIR)$(PREFIX)/share/tamlinux/keys/tam-edit.keys'

uninstall:
	+@$(RUN_SESSION) "tam-edit: uninstall" $(MAKE) --no-print-directory _uninstall

_uninstall:
	@$(RUN_STAGE) "Uninstall tam-edit" rm -f $(DESTDIR)$(PREFIX)/bin/tam-edit \
		$(DESTDIR)$(PREFIX)/share/man/man1/tam-edit.1 \
		$(DESTDIR)$(PREFIX)/share/applications/tam-edit.desktop \
		$(DESTDIR)$(PREFIX)/share/tamlinux/keys/tam-edit.keys

-include $(OBJS:.o=.d) $(TEST_OBJS:.o=.d) $(TEST_ASAN_OBJS:.o=.d) $(TEST_WINDOW_OBJS:.o=.d) $(TEST_WINDOW_ASAN_OBJS:.o=.d)
