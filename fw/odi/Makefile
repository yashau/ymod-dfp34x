# odi: the stick's management CLI.
#
#   make                 host build of odi (CC, CFLAGS, LDFLAGS honoured)
#   make test            host tests (unit, CLI, boot) under ASan and UBSan, GCC
#   make CC=mips-linux-muslsf-gcc CFLAGS='-Os -march=mips1 ...' LDFLAGS=-static
#                        the stick's binary (the cross flags come from fw/build)
#
# Checks (all in the lint image: fw/lint.sh <target>; see fw/README.md):
#
#   make check           everything CI runs: lint, sanitize, fuzz-ci, cov
#   make lint            boundary (engine names), GCC -fanalyzer, clang-tidy, scan-build, cppcheck
#   make sanitize        the host tests under: ASan+UBSan with GCC and clang,
#                        MSan (clang), Valgrind memcheck
#   make fuzz-ci         every fuzzer for FUZZ_TIME (60) seconds, ASan+UBSan;
#                        -jN runs N at once
#   make fuzz FUZZER=toml [FUZZ_TIME=3600]   one fuzzer, longer
#   make afl FUZZER=toml [FUZZ_TIME=3600]    the same harness under AFL++
#   make cov             llvm-cov report of the host tests (build/cov/);
#                        fails below COV_MIN (80) % of lines
#   make format          clang-format the sources in place
#   make format-check    fail if they are not formatted
#
# The format targets use mise's clang-format (mise.toml), not the lint
# image's: formatting changes between clang-format versions, and mise pins
# one that runs without Docker.
#
# MODEL picks the stick model, a directory of fw/models (default: the name in
# fw/models/default); its model.conf gives odi the device id, the display
# name and the stock version.
#
# Test builds use the host compilers (HOSTCC = GCC, CLANG).

CC ?= cc
HOSTCC ?= gcc
CLANG ?= clang
CFLAGS ?= -Os
LDFLAGS ?=
CLANG_TIDY ?= clang-tidy
CLANG_FORMAT ?= clang-format
SCAN_BUILD ?= scan-build
CPPCHECK ?= cppcheck
VALGRIND ?= valgrind
LLVM_PROFDATA ?= llvm-profdata
LLVM_COV ?= llvm-cov
AFL_CC ?= afl-clang-fast
AFL_FUZZ ?= afl-fuzz
FUZZ_TIME ?= 60
# cov fails when the host tests cover fewer lines of src/ than this (%)
COV_MIN ?= 80
FUZZER ?= toml

# ---- stick model ----

# fw/models; elsewhere when fw/odi is built from a copy
MODELS ?= ../models
MODEL ?= $(shell cat $(MODELS)/default)
KNOWN_MODELS = $(patsubst $(MODELS)/%/model.conf,%,$(wildcard $(MODELS)/*/model.conf))
ifeq ($(filter $(MODEL),$(KNOWN_MODELS)),)
$(error unknown MODEL '$(MODEL)'; known models: $(KNOWN_MODELS))
endif
include $(MODELS)/$(MODEL)/model.conf
# the tests' shell suites expect this model's
export MODEL_DEVICE MODEL_NAME MODEL_STOCK_VERSION MODEL_BOARD MODEL_DATAPATH MODEL_LAN_DEV
# src/board.h and src/datapath.h (dp_<name>.c and dp_<name>_*.c) for this model
BOARD_SRC = src/board_$(MODEL_BOARD).c
DATAPATH_SRC = src/dp_$(MODEL_DATAPATH).c $(sort $(wildcard src/dp_$(MODEL_DATAPATH)_*.c))
# pf_rtk lets the OLT clear odi's storm meters (dp_storm_check) and turn the
# host port off (dp_port_check); its switch may refuse a rule to the CPU
# (DP_MGMT_REFUSED)
DP_CHECKS = -DODI_DP_STORM_CHECK -DODI_DP_PORT_CHECK -DODI_DP_MGMT_REFUSED
DP_DEF = $(if $(filter rtk,$(MODEL_DATAPATH)),$(DP_CHECKS))
# boot.c maps the LAN port to its device; eth0 has it from the kernel's start
LAN_MAP = $(if $(filter-out eth0,$(MODEL_LAN_DEV)),-DODI_LAN_MAP)
MODEL_DEF = -DODI_DEVICE='"$(MODEL_DEVICE)"' -DODI_MODEL_NAME='"$(MODEL_NAME)"' \
	-DOMCI_STOCK_SW_VERSION='"$(MODEL_STOCK_VERSION)"' -DODI_LAN_DEV='"$(MODEL_LAN_DEV)"' $(LAN_MAP)

# ---- warnings: every build (host, cross, tests, fuzzers) uses them ----
#
# The GCC set must hold for the cross GCC 9.4 as well as the host GCC.
WARN_COMMON = -std=c99 -D_GNU_SOURCE -Wall -Wextra -Werror -Wpedantic \
	-Wshadow -Wconversion -Wsign-conversion -Wcast-qual -Wformat=2 \
	-Wnull-dereference -Wdouble-promotion -Wstrict-prototypes -Wmissing-prototypes \
	-Wold-style-definition -Wvla -Wimplicit-fallthrough -Wundef -Wwrite-strings \
	-Wpointer-arith -Wredundant-decls -Winit-self -Wfloat-equal -Walloca
WARN_GCC = -Wcast-align=strict -Wlogical-op -Wduplicated-cond -Wduplicated-branches \
	-Wjump-misses-init -Wformat-signedness -Wformat-overflow=2 -Wtrampolines
# -Wno-c11-extensions: with _GNU_SOURCE, glibc 2.43 makes strchr() and
# friends const-preserving macros built on _Generic, which clang's
# -Wpedantic flags in -std=c99 even though they come from a system header.
# The code itself stays C99: GCC's -Wpedantic, which ignores system
# headers, still checks it.
WARN_CLANG = -Wno-c11-extensions -Wcast-align -Wcomma -Wconditional-uninitialized -Wloop-analysis \
	-Wmissing-variable-declarations -Wshift-sign-overflow -Wunreachable-code-aggressive \
	-Wassign-enum -Wextra-semi-stmt -Wtautological-constant-in-range-compare \
	-Wimplicit-int-float-conversion -Wformat-type-confusion
is_clang = $(shell $(1) --version 2>/dev/null | grep -q clang && echo y)
warn = $(WARN_COMMON) $(if $(call is_clang,$(1)),$(WARN_CLANG),$(WARN_GCC)) $(DBG_DEF) $(MODEL_DEF) $(DP_DEF)

# DEBUG=1: the debug build (src/dbg.h, src/ladder.h): -DODI_DEBUG, src/dbg.c
# and src/ladder.c in every build this make runs. A normal build has none
# of them, so its odi is the same bytes whether or not the debug code
# exists. test and lint also cover the debug build (test-debug,
# lint-debug).
#
# FLAVOUR_STAMP holds the flavour and the model's values the build outputs
# were made with and changes only when they do, so that switching between
# DEBUG=1 and a normal make, or between models, rebuilds them rather than
# reusing the other's.
DEBUG ?=
DBG_DEF = $(if $(filter 1,$(DEBUG)),-DODI_DEBUG)
DBG_SRC = $(if $(filter 1,$(DEBUG)),src/dbg.c src/ladder.c)
FLAVOUR = $(if $(filter 1,$(DEBUG)),debug,normal) $(MODEL_DEVICE) $(MODEL_NAME) $(MODEL_STOCK_VERSION) $(MODEL_BOARD) $(MODEL_DATAPATH) $(MODEL_LAN_DEV)
FLAVOUR_STAMP ?= build/flavour
ifneq ($(FLAVOUR_STAMP),)
$(shell mkdir -p $(dir $(FLAVOUR_STAMP)) && { [ "$$(cat $(FLAVOUR_STAMP) 2>/dev/null)" = "$(FLAVOUR)" ] || \
	echo "$(FLAVOUR)" > $(FLAVOUR_STAMP); })
endif

# Host test builds: optimised enough for _FORTIFY_SOURCE, every UBSan
# finding fatal.
HARDEN = -O1 -g -fno-omit-frame-pointer -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=3 \
	-fstack-protector-strong
ASAN = $(HARDEN) -fsanitize=address,undefined -fno-sanitize-recover=all
# clang adds the integer checks GCC's UBSan lacks (unsigned wrap is not UB,
# so only the implicit-conversion and nullability ones).
ASAN_CLANG = $(ASAN) -fsanitize=float-divide-by-zero,implicit-conversion,local-bounds,nullability
MSAN = -O1 -g -fno-omit-frame-pointer -fsanitize=memory -fsanitize-memory-track-origins=2 \
	-fno-sanitize-recover=all
COV = -O0 -g -fprofile-instr-generate -fcoverage-mapping
# The fake hardware backend (tests, fuzzers, analysis of that build). Test
# builds never touch the host's /dev/log, /proc/kmsg or /dev/kmsg:
# sys_path() defaults to files in the run directory there (ODI_DEVLOG and
# friends point elsewhere).
FAKE = -DODI_FAKE_HW -DODI_FAKE_DP_$(MODEL_DATAPATH) -DODI_FAKE_BOARD_$(MODEL_BOARD)
# its forwarding engine (tests/fake_dp.h), and what this model alone tests in unit
FAKE_DP_rg = tests/fake_rg.c
FAKE_DP_rtk = tests/fake_rtk.c tests/rtk_switch.c
FAKE_DP = $(FAKE_DP_$(MODEL_DATAPATH))
FAKE_SRC = tests/fake_hw.c $(FAKE_DP)

LIB = src/toml.c src/reg.c src/cfg.c src/rtdrv.c src/omci.c src/ubootenv.c src/ctl.c \
      src/confirm.c src/apply.c src/util.c src/show.c src/import.c src/flash.c \
      src/md5.c src/fw.c src/image.c src/boot.c src/daemon.c src/guard.c src/clock.c src/log.c \
      src/logd.c src/dns.c src/sntp.c src/safe.c src/backup.c src/snmp_ber.c src/snmp_mib.c \
      src/snmp_agent.c src/events.c src/metrics.c src/reference.c src/pin.c \
      src/attn.c src/attnd.c src/l2hint.c src/pvid.c src/sds.c src/cli.c src/res.c src/tool.c $(BOARD_SRC) $(DATAPATH_SRC) $(DBG_SRC)
HDR = $(wildcard src/*.h)
ODI_SRC = $(LIB) src/main.c src/hw_linux.c
HOST_SRC = $(ODI_SRC) $(FAKE_SRC)
UNIT_SRC = $(LIB) src/hw_linux.c tests/unit.c tests/unit_net.c tests/unit_cli.c $(FAKE_SRC)
# unit.c #includes unit_snmp.c, unit_health.c, unit_attn.c, unit_res.c,
# unit_sds.c and, for a model with RG, unit_rg.c.
TEST_HDR = $(HDR) $(wildcard tests/*.h) tests/unit_snmp.c tests/unit_health.c tests/unit_attn.c \
	tests/unit_res.c tests/unit_sds.c tests/unit_rg.c
FUZZERS = toml xml env rtdrv cli snmp manifest image apply metrics syslog dns sntp res
# Every C file the analysers look at.
ALL_C = $(ODI_SRC) tests/unit.c tests/unit_net.c tests/unit_cli.c $(FAKE_SRC) $(FUZZERS:%=fuzz/fuzz_%.c) fuzz/fuzz.h \
	fuzz/replay.c $(HDR) tests/fake_hw.h tests/check.h
B = build

all: odi

odi: $(ODI_SRC) $(HDR) $(FLAVOUR_STAMP)
	$(CC) $(CFLAGS) $(call warn,$(CC)) $(LDFLAGS) -o $@ $(ODI_SRC) -lm

# ---- host tests ----

# The tests put odi's directories in $TMPDIR. odi refuses a path of more
# than 127 bytes (the stick's are short) and a UNIX socket's holds 107, so
# they get a long $TMPDIR by a short name: a link to it in build/, one per
# $TMPDIR, for makes that run side by side.
ifneq ($(filter /%,$(TMPDIR)),)
TMP_LINK := build/tmp.$(shell printf %s '$(TMPDIR)' | cksum | cut -d' ' -f1)
$(shell mkdir -p build; [ -L $(TMP_LINK) ] || ln -sn '$(TMPDIR)' $(TMP_LINK))
export TMPDIR := $(TMP_LINK)
endif

# odi with the fake backend, for the CLI tests.
odi-host: $(HOST_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
	$(HOSTCC) $(ASAN) $(call warn,$(HOSTCC)) $(FAKE) -o $@ $(HOST_SRC) -lm

unit: $(UNIT_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
	$(HOSTCC) $(ASAN) $(call warn,$(HOSTCC)) $(FAKE) -o $@ $(UNIT_SRC) -lm

# dp_rtk.c with a fake switch and pf_rtk.ko of its own (tests/unit_rtk.c), and
# the shared code with it in this model's datapath's place.
RTK_SRC = src/dp_rtk.c $(sort $(wildcard src/dp_rtk_*.c))
UNIT_RTK_SRC = $(filter-out $(DATAPATH_SRC),$(LIB)) $(RTK_SRC) src/hw_linux.c tests/unit_rtk.c tests/rtk_switch.c
RTK_DEF = $(filter-out $(DP_DEF),$(DP_CHECKS))
# what the analysers do not see in this model's build
RTK_C = $(RTK_SRC) src/apply.c src/daemon.c tests/unit_rtk.c $(filter-out $(FAKE_DP),tests/rtk_switch.c)
unit-rtk: $(UNIT_RTK_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
	$(HOSTCC) $(ASAN) $(call warn,$(HOSTCC)) $(RTK_DEF) -o $@ $(UNIT_RTK_SRC) -lm

# The fuzz harnesses built with fuzz/replay.c instead of libFuzzer, to
# replay the seed corpora (reproducers of fixed bugs included).
FUZZ_DEPS = fuzz/fuzz.h $(LIB) src/hw_linux.c src/main.c $(FAKE_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
FUZZ_LIB = $(LIB) src/hw_linux.c $(FAKE_SRC)
$(B)/replay/fuzz_%: fuzz/fuzz_%.c fuzz/replay.c $(FUZZ_DEPS)
	@mkdir -p $(B)/replay
	$(HOSTCC) $(ASAN) $(call warn,$(HOSTCC)) $(FAKE) -o $@ $< fuzz/replay.c $(FUZZ_LIB) -lm

fuzz-replay: $(FUZZERS:%=$(B)/replay/fuzz_%)
	@set -e; for f in $(FUZZERS); do \
		$(B)/replay/fuzz_$$f fuzz/corpus/$$f/* 2> $(B)/replay/$$f.err || \
			{ cat $(B)/replay/$$f.err; exit 1; }; \
		echo "fuzz-replay: $$f: $$(ls fuzz/corpus/$$f | wc -l) inputs ok"; done

# The shell suites, each run as `sh <suite> <odi-host>` by every variant.
# tests/debug.sh checks the debug log in a debug build (ODI_DEBUG_BUILD=1)
# and its absence in a normal one.
SUITES = tests/cli.sh tests/banks.sh tests/boot.sh tests/guard.sh tests/lognet.sh tests/attn.sh tests/debug.sh
run_suites = set -e; for t in $(SUITES); do ODI_DEBUG_BUILD=$(DEBUG) $(1) sh $$t $(2); done

# A $TMPDIR longer than any path odi takes.
LONG_TMP = $(CURDIR)/$(B)/$(shell printf %0130d 0)
test-tmpdir: $(B)/replay/fuzz_apply
	@mkdir -p $(LONG_TMP)
	@TMPDIR=$(LONG_TMP) $(MAKE) --no-print-directory fuzz-replay FUZZERS=apply

test: unit unit-rtk odi-host odi fuzz-replay test-tmpdir
	./unit
	./unit-rtk
	@$(call run_suites,,./odi-host)
	sh tests/coverage.sh ./odi-host
	@$(if $(filter 1,$(DEBUG)),,$(MAKE) --no-print-directory test-debug)

# Every suite again on the debug build (DEBUG=1) of odi-host.
$(B)/debug/odi-host: $(HOST_SRC) src/dbg.c src/ladder.c $(TEST_HDR) $(FLAVOUR_STAMP)
	@mkdir -p $(B)/debug
	$(HOSTCC) $(ASAN) $(call warn,$(HOSTCC)) -DODI_DEBUG $(FAKE) -o $@ \
		$(filter-out src/dbg.c src/ladder.c,$(HOST_SRC)) src/dbg.c src/ladder.c -lm
test-debug: $(B)/debug/odi-host
	@set -e; for t in $(SUITES); do ODI_DEBUG_BUILD=1 sh $$t $(B)/debug/odi-host; done

# The same suites built another way into $(B)/<variant>/: the variant's
# unit and odi-host. RUN wraps every program the suites start.
define suite
$(B)/$(1)/unit: $(UNIT_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
	@mkdir -p $(B)/$(1)
	$(2) $(3) $(call warn,$(2)) $(FAKE) -o $$@ $(UNIT_SRC) -lm
$(B)/$(1)/odi-host: $(HOST_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
	@mkdir -p $(B)/$(1)
	$(2) $(3) $(call warn,$(2)) $(FAKE) -o $$@ $(HOST_SRC) -lm
$(B)/$(1)/unit-rtk: $(UNIT_RTK_SRC) $(TEST_HDR) $(FLAVOUR_STAMP)
	@mkdir -p $(B)/$(1)
	$(2) $(3) $(call warn,$(2)) $(RTK_DEF) -o $$@ $(UNIT_RTK_SRC) -lm
endef
$(eval $(call suite,clang,$(CLANG),$(ASAN_CLANG)))
$(eval $(call suite,msan,$(CLANG),$(MSAN)))
$(eval $(call suite,valgrind,$(HOSTCC),$(HARDEN)))
$(eval $(call suite,cov,$(CLANG),$(COV)))

test-clang: $(B)/clang/unit $(B)/clang/unit-rtk $(B)/clang/odi-host
	$(B)/clang/unit
	$(B)/clang/unit-rtk
	@$(call run_suites,,$(B)/clang/odi-host)

test-msan: $(B)/msan/unit $(B)/msan/unit-rtk $(B)/msan/odi-host
	$(B)/msan/unit
	$(B)/msan/unit-rtk
	@$(call run_suites,,$(B)/msan/odi-host)

# Valgrind on every process, the suites' odi-host runs included (through
# a wrapper, so their output stays clean: reports go to a log each).
VG = $(VALGRIND) -q --error-exitcode=99 --leak-check=full --errors-for-leak-kinds=definite \
	--track-origins=yes --track-fds=yes --suppressions=$(CURDIR)/tests/valgrind.supp
# Valgrind is slow, so the unit tests and each suite are a target of their
# own: with -jN, N run at once.
VG_SUITES = $(SUITES:tests/%.sh=test-valgrind-%)
.PHONY: valgrind-log test-valgrind-unit $(VG_SUITES)
valgrind-log:
	@rm -rf $(B)/valgrind/log; mkdir -p $(B)/valgrind/log
test-valgrind-unit: $(B)/valgrind/unit $(B)/valgrind/unit-rtk
	$(VG) $(B)/valgrind/unit
	$(VG) $(B)/valgrind/unit-rtk
$(VG_SUITES): test-valgrind-%: $(B)/valgrind/odi-host valgrind-log
	@ODI_DEBUG_BUILD=$(DEBUG) VG='$(VG)' VG_ODI=$$(pwd)/$(B)/valgrind/odi-host \
		VG_LOG=$$(pwd)/$(B)/valgrind/log sh tests/$*.sh tests/valgrind.sh
test-valgrind: test-valgrind-unit $(VG_SUITES)
	@# A report is any line but blank ones and the "FILE DESCRIPTORS: n open"
	@# header, which Valgrind prints even when every fd it lists is
	@# suppressed (tests/valgrind.supp).
	@if grep -v -e '^==[0-9]*== *$$' -e '^==[0-9]*== FILE DESCRIPTORS: [0-9]* open ([0-9]* inherited) at exit\.$$' \
		$(B)/valgrind/log/vg.* | grep .; then echo "valgrind: errors above" >&2; exit 1; fi
	@echo "valgrind: $$(ls $(B)/valgrind/log/vg.* | wc -l) odi-host runs, no errors"

sanitize: test test-clang test-msan test-valgrind

# ---- coverage ----

cov: $(B)/cov/unit $(B)/cov/odi-host
	@rm -rf $(B)/cov/prof; mkdir -p $(B)/cov/prof
	LLVM_PROFILE_FILE=$$(pwd)/$(B)/cov/prof/unit.%p.profraw $(B)/cov/unit > /dev/null
	@$(call run_suites,LLVM_PROFILE_FILE=$$(pwd)/$(B)/cov/prof/sh.%p.profraw,$(B)/cov/odi-host)
	$(LLVM_PROFDATA) merge -sparse -o $(B)/cov/odi.profdata $(B)/cov/prof/*.profraw
	$(LLVM_COV) report $(B)/cov/odi-host -object $(B)/cov/unit -instr-profile=$(B)/cov/odi.profdata \
		$(ODI_SRC) > $(B)/cov/report.txt
	$(LLVM_COV) show $(B)/cov/odi-host -object $(B)/cov/unit -instr-profile=$(B)/cov/odi.profdata \
		-format=html -output-dir=$(B)/cov/html $(ODI_SRC)
	@cat $(B)/cov/report.txt
	@awk '/^TOTAL/ { printf "coverage (src/, host tests): lines %s, functions %s, branches %s\n", \
		$$10, $$7, $$13 }' $(B)/cov/report.txt | tee $(B)/cov/summary.txt
	@awk -v min=$(COV_MIN) '/^TOTAL/ { l = $$10; sub(/%/, "", l); \
		if (l + 0 < min) { printf "coverage: lines %s%% is below the floor %s%%\n", l, min; exit 1 } \
		printf "coverage: lines %s%%, floor %s%%\n", l, min }' $(B)/cov/report.txt

# ---- static analysis ----

# Every finding fails the build. Each tool covers the fake-backend build
# (src/ with -DODI_FAKE_HW: the tests and fuzzers) and the stick's
# (src/ without it): hw_linux.c differs.
ANALYZE_FLAGS = -O2 -fanalyzer $(call warn,$(HOSTCC))
analyze:
	@mkdir -p $(B)/analyzer
	@set -e; for f in $(ODI_SRC); do echo "gcc -fanalyzer $$f"; \
		$(HOSTCC) $(ANALYZE_FLAGS) -c -o $(B)/analyzer/x.o $$f; \
		$(HOSTCC) $(ANALYZE_FLAGS) $(FAKE) -c -o $(B)/analyzer/x.o $$f; done
	@set -e; for f in tests/unit.c tests/unit_net.c tests/unit_cli.c $(FAKE_SRC) $(FUZZERS:%=fuzz/fuzz_%.c) fuzz/replay.c; do \
		echo "gcc -fanalyzer $$f"; \
		$(HOSTCC) $(ANALYZE_FLAGS) $(FAKE) -c -o $(B)/analyzer/x.o $$f; done
	@set -e; for f in $(RTK_C); do echo "gcc -fanalyzer $$f"; \
		$(HOSTCC) $(ANALYZE_FLAGS) $(RTK_DEF) -c -o $(B)/analyzer/x.o $$f; done

TIDY_C = $(ODI_SRC) tests/unit.c tests/unit_net.c tests/unit_cli.c $(FAKE_SRC) $(FUZZERS:%=fuzz/fuzz_%.c) fuzz/replay.c
tidy:
	$(CLANG_TIDY) --quiet --warnings-as-errors='*' $(TIDY_C) -- $(call warn,$(CLANG)) $(FAKE)
	$(CLANG_TIDY) --quiet --warnings-as-errors='*' src/hw_linux.c src/main.c -- $(call warn,$(CLANG))
	$(CLANG_TIDY) --quiet --warnings-as-errors='*' $(RTK_C) -- $(call warn,$(CLANG)) $(RTK_DEF)

# scan-build: the clang static analyser over both builds. scan-build runs
# make with CC pointing at its compiler wrapper; scan-objs compiles with it.
SCAN = $(SCAN_BUILD) --status-bugs -o $(B)/scan --use-cc=$(CLANG) \
	-enable-checker security,unix,nullability,optin.portability.UnixAPI,valist
scan:
	@rm -rf $(B)/scan; mkdir -p $(B)/scan
	$(SCAN) $(MAKE) -B --no-print-directory scan-objs
scan-objs:
	@mkdir -p $(B)/scan-obj
	@set -e; for f in $(ODI_SRC); do echo "scan-build $$f"; \
		$(CC) $(call warn,$(CC)) -c -o $(B)/scan-obj/x.o $$f; done
	@set -e; for f in $(ODI_SRC) tests/unit.c tests/unit_net.c tests/unit_cli.c $(FAKE_SRC) $(FUZZERS:%=fuzz/fuzz_%.c) \
		fuzz/replay.c; do echo "scan-build -DODI_FAKE_HW $$f"; \
		$(CC) $(call warn,$(CC)) $(FAKE) -c -o $(B)/scan-obj/x.o $$f; done
	@set -e; for f in $(RTK_C); do echo "scan-build $$f"; \
		$(CC) $(call warn,$(CC)) $(RTK_DEF) -c -o $(B)/scan-obj/x.o $$f; done

# pf_rtk's release build calls no rt_pvid_get and rt_pvid_set (rtdrv.c): RG's
# init and the debug ladder do, and their builds' runs still find what no one
# calls.
RTDRV_UNUSED = $(if $(DEBUG),,$(if $(filter rtk,$(MODEL_DATAPATH)),--suppress=unusedFunction:src/rtdrv.c))
CPPCHECK_FLAGS = --enable=all --inconclusive --check-level=exhaustive --error-exitcode=1 \
	--std=c99 --platform=unix64 --library=posix --inline-suppr --quiet \
	--suppressions-list=cppcheck.supp -D_GNU_SOURCE $(DBG_DEF) $(MODEL_DEF) $(DP_DEF) -I src -I tests
# A fresh build dir per run (it holds the whole-program data that
# unusedFunction needs): a cached result for an unchanged file would leave
# that file's suppressions unmatched, and cppcheck reports those.
cppcheck:
	@rm -rf $(B)/cppcheck; mkdir -p $(B)/cppcheck/real $(B)/cppcheck/fake $(B)/cppcheck/rtk
	$(CPPCHECK) $(CPPCHECK_FLAGS) --cppcheck-build-dir=$(B)/cppcheck/real $(RTDRV_UNUSED) $(ODI_SRC)
	@# The fake's callbacks take what struct hw's function pointers declare, so their
	@# parameters cannot be made const alone.
	$(CPPCHECK) $(CPPCHECK_FLAGS) --cppcheck-build-dir=$(B)/cppcheck/fake \
		--suppress=constParameterCallback:tests/fake_hw.c $(RTDRV_UNUSED) $(FAKE) $(ODI_SRC) tests/unit.c tests/unit_net.c tests/unit_cli.c $(FAKE_SRC) \
		$(FUZZERS:%=fuzz/fuzz_%.c) fuzz/replay.c
	@# Without the rest of odi, so nothing about what is unused.
	$(CPPCHECK) $(CPPCHECK_FLAGS) --cppcheck-build-dir=$(B)/cppcheck/rtk --suppress=unusedFunction \
		$(RTK_DEF) $(RTK_C)

FORMAT_FILES = $(sort $(wildcard src/*.c src/*.h tests/*.c tests/*.h fuzz/*.c fuzz/*.h))
format:
	$(CLANG_FORMAT) -i $(FORMAT_FILES)
format-check:
	$(CLANG_FORMAT) --dry-run --Werror $(FORMAT_FILES)

# Only src/dp_* and src/board_* may name a forwarding engine's calls, files or
# modules (datapath.h); the code, not its comments, which GCC strips.
boundary:
	@bad=; for f in $(filter-out src/dp_% src/board_%,$(wildcard src/*.c src/*.h)); do \
		if $(HOSTCC) -fpreprocessed -dD -E -P $$f | \
			grep -E 'rtk_rg|/proc/rg|RT_RG_|pf_rg|pf_rtk|dp_rg|dp_rtk'; then \
			echo "$$f: names a forwarding engine (above); that is for src/dp_* and src/board_*" >&2; \
			bad=1; fi; done; [ -z "$$bad" ]

lint: boundary analyze tidy scan cppcheck $(if $(filter 1,$(DEBUG)),,lint-debug)
# The same analysers over the debug build (its own build directory).
lint-debug:
	$(MAKE) --no-print-directory DEBUG=1 B=$(B)/debug FLAVOUR_STAMP= analyze tidy scan cppcheck

# ---- fuzzing ----
#
# One libFuzzer harness per parser of untrusted input (fuzz/fuzz_*.c),
# seeds in fuzz/corpus/<name>/. New inputs go to $(B)/fuzz/corpus/<name>/,
# crashes to $(B)/fuzz/crash-*; the checked-in seeds are never written.
FUZZ_FLAGS = -O1 -g -fno-omit-frame-pointer -fsanitize=fuzzer,address,undefined \
	-fno-sanitize-recover=all $(call warn,$(CLANG)) $(FAKE)
$(B)/fuzz/fuzz_%: fuzz/fuzz_%.c $(FUZZ_DEPS)
	@mkdir -p $(B)/fuzz
	$(CLANG) $(FUZZ_FLAGS) -o $@ $< $(FUZZ_LIB) -lm

fuzz-build: $(FUZZERS:%=$(B)/fuzz/fuzz_%)

FUZZ_ARGS = -max_total_time=$(FUZZ_TIME) -print_final_stats=1 -timeout=10 -rss_limit_mb=1024 \
	-artifact_prefix=$(B)/fuzz/
# Run each harness for FUZZ_TIME seconds; a summary of exec rates at the end.
# Each is one process on one core: with -jN, N run at once (CI: -j$(nproc)).
fuzz-ci-%: $(B)/fuzz/fuzz_%
	@mkdir -p $(B)/fuzz/corpus/$*
	@echo "== fuzz $* ($(FUZZ_TIME) s)"
	@$(B)/fuzz/fuzz_$* $(FUZZ_ARGS) $(B)/fuzz/corpus/$* fuzz/corpus/$* > $(B)/fuzz/$*.log 2>&1 \
		|| { tail -60 $(B)/fuzz/$*.log; echo "== fuzz $* FAILED"; exit 1; }
	@echo "== fuzz $* done: $$(grep -E 'cov:' $(B)/fuzz/$*.log | tail -1)"

fuzz-ci: $(FUZZERS:%=fuzz-ci-%)
	@for f in $(FUZZERS); do printf '%-8s %s exec/s, %s runs\n' $$f \
		"$$(sed -n 's/^stat::average_exec_per_sec: *//p' $(B)/fuzz/$$f.log)" \
		"$$(sed -n 's/^stat::number_of_executed_units: *//p' $(B)/fuzz/$$f.log)"; done \
		| tee $(B)/fuzz/summary.txt

fuzz: $(B)/fuzz/fuzz_$(FUZZER)
	@mkdir -p $(B)/fuzz/corpus/$(FUZZER)
	$(B)/fuzz/fuzz_$(FUZZER) $(FUZZ_ARGS) $(B)/fuzz/corpus/$(FUZZER) fuzz/corpus/$(FUZZER)

# Run crash files through a fuzzer once: make fuzz-run FUZZER=toml FILES=...
fuzz-run: $(B)/fuzz/fuzz_$(FUZZER)
	$(B)/fuzz/fuzz_$(FUZZER) -runs=0 $(FILES)

# AFL++ on the same harness (afl-clang-fast links its libFuzzer driver).
$(B)/afl/fuzz_%: fuzz/fuzz_%.c $(FUZZ_DEPS)
	@mkdir -p $(B)/afl
	AFL_USE_ASAN=1 AFL_USE_UBSAN=1 $(AFL_CC) -O1 -g -fsanitize=fuzzer $(call warn,$(CLANG)) \
		$(FAKE) -o $@ $< $(FUZZ_LIB) -lm
afl: $(B)/afl/fuzz_$(FUZZER)
	AFL_SKIP_CPUFREQ=1 AFL_NO_UI=1 AFL_I_DONT_CARE_ABOUT_MISSING_CRASHES=1 \
		$(AFL_FUZZ) -V $(FUZZ_TIME) -i fuzz/corpus/$(FUZZER) -o $(B)/afl/out-$(FUZZER) \
		-- $(B)/afl/fuzz_$(FUZZER)

check: lint sanitize fuzz-ci cov

clean:
	rm -rf odi odi-host unit unit-rtk $(B)

.PHONY: all test test-debug test-tmpdir lint-debug test-clang test-msan test-valgrind sanitize cov boundary analyze tidy scan scan-objs cppcheck \
	format format-check lint fuzz-build fuzz-ci fuzz fuzz-replay fuzz-run afl check clean
