# Host-side tests of the GSU core (gcc or clang, Linux / WSL / MinGW).
#
#   make test                    unit tests + golden regression test
#   make diff ORACLE_DIR=...     differential test against the legacy module
#   make golden-update           regenerate golden.h from the current core
#   make bench [ORACLE_DIR=...]  speed, optionally compared with the legacy module
#   make sanitize                the same tests under ASan + UBSan
#   make clean
#
# ORACLE_DIR is the directory holding the legacy sfxemu.c / sfxinst.c
# (SNEmul for DOS). It is only needed by "diff" and, optionally, "bench".
# Under WSL a Windows path such as E:\dir is written /mnt/e/dir.

CC      ?= gcc
OPT     ?= -O2
WARN    := -std=c99 -Wall -Wextra -Werror
CFLAGS  := $(OPT) $(WARN) $(EXTRA)
B       := build

# The legacy module is 1999 C: no warnings, plain char must be signed.
ORACLE_CFLAGS := -std=gnu89 -w $(OPT) -fsigned-char

DIFF_N   ?= 20000
SEED     ?= 1
GOLDEN_N ?= 400

.PHONY: all test diff bench sanitize golden-update clean need-oracle

all: test

$(B):
	mkdir -p $(B)

# ---- the core, in its different builds ----
$(B)/gsu.o: ../gsu.c ../gsu.h | $(B)
	$(CC) $(CFLAGS) -c $< -o $@

$(B)/gsu_cov.o: ../gsu.c ../gsu.h | $(B)
	$(CC) $(CFLAGS) -DGSU_COVERAGE -c $< -o $@

# bug-for-bug with the legacy module: only for the differential test
$(B)/gsu_legacy.o: ../gsu.c ../gsu.h | $(B)
	$(CC) $(CFLAGS) -DGSU_COVERAGE -DGSU_LEGACY_COMPAT -c $< -o $@

# ---- self-contained tests ----
$(B)/test_unit: test_unit.c gsu_asm.h ../gsu.h $(B)/gsu.o
	$(CC) $(CFLAGS) test_unit.c $(B)/gsu.o -o $@

$(B)/test_golden: test_golden.c golden.h testlib.h ../gsu.h $(B)/gsu_cov.o
	$(CC) $(CFLAGS) -DGSU_COVERAGE test_golden.c $(B)/gsu_cov.o -o $@

test: $(B)/test_unit $(B)/test_golden
	$(B)/test_unit
	$(B)/test_golden

golden-update: $(B)/test_golden
	$(B)/test_golden --generate $(GOLDEN_N) > golden.h.new
	mv golden.h.new golden.h
	$(MAKE) $(B)/test_golden
	$(B)/test_golden

# ---- differential test against the legacy module ----
need-oracle:
	@test -n "$(ORACLE_DIR)" && test -f "$(ORACLE_DIR)/sfxinst.c" || \
	  { echo "set ORACLE_DIR to the directory of the legacy sfxemu.c / sfxinst.c"; exit 1; }

$(B)/oracle_sfxemu.o: $(ORACLE_DIR)/sfxemu.c | $(B)
	$(CC) $(ORACLE_CFLAGS) -I"$(ORACLE_DIR)" -c "$<" -o $@

$(B)/oracle_sfxinst.o: $(ORACLE_DIR)/sfxinst.c | $(B)
	$(CC) $(ORACLE_CFLAGS) -I"$(ORACLE_DIR)" -c "$<" -o $@

$(B)/oracle_lge.o: oracle_lge.c oracle.h | $(B)
	$(CC) $(ORACLE_CFLAGS) -I"$(ORACLE_DIR)" -I. -c $< -o $@

ORACLE_OBJS := $(B)/oracle_lge.o $(B)/oracle_sfxemu.o $(B)/oracle_sfxinst.o

$(B)/test_diff: test_diff.c testlib.h oracle.h ../gsu.h $(B)/gsu_legacy.o $(ORACLE_OBJS)
	$(CC) $(CFLAGS) -DGSU_COVERAGE test_diff.c $(B)/gsu_legacy.o $(ORACLE_OBJS) -o $@

diff: need-oracle $(B)/test_diff
	$(B)/test_diff -n $(DIFF_N) -s $(SEED)

# ---- speed ----
ifneq ($(ORACLE_DIR),)
BENCH_ORACLE := -DWITH_ORACLE $(ORACLE_OBJS)
BENCH_DEPS   := $(ORACLE_OBJS)
endif

$(B)/bench: bench.c testlib.h ../gsu.h $(B)/gsu.o $(BENCH_DEPS)
	$(CC) $(CFLAGS) bench.c $(B)/gsu.o $(BENCH_ORACLE) -o $@

bench: $(B)/bench
	$(B)/bench

# ---- sanitizers ----
sanitize:
	$(MAKE) B=build-san OPT="-O1 -g" EXTRA="-fsanitize=address,undefined -fno-sanitize-recover=all" test

clean:
	rm -rf build build-san
