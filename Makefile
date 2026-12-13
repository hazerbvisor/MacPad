CC ?= cc
CFLAGS ?= -O2
WARNINGS = -std=c11 -Wall -Wextra -Werror -pedantic
COMPONENTS = cpu loader ipc scheduler mailbox guestdata instrumentation startup surfaces image linking jitcache jitverify jitreplay
INCLUDES = $(addprefix -I,$(COMPONENTS) demo)
SOURCES = smoke/main.c demo/mp_demo.c cpu/mp_cpu.c loader/mp_macho.c loader/mp_fixture.c ipc/mp_ipc.c scheduler/mp_scheduler.c mailbox/mp_mailbox.c guestdata/mp_guestdata.c instrumentation/mp_trace.c
HEADERS = $(foreach dir,$(COMPONENTS) demo,$(wildcard $(dir)/*.h))
.PHONY: all demo trace test clean
all: build/macpad-smoke
build/macpad-smoke: $(SOURCES) $(HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) $(INCLUDES) $(SOURCES) -o $@
demo: build/macpad-smoke
	./build/macpad-smoke
trace: build/macpad-smoke
	@./build/macpad-smoke --trace
test: demo
	@set -e; for dir in $(COMPONENTS); do sh "$$dir/test.sh"; done
clean:
	rm -f build/macpad-smoke build/test-linked

LINKED_INCLUDES = -Icpu -Iimage -Ilinking -Istartup
LINKED_SOURCES = tests/dynamic/main.c cpu/mp_cpu.c image/mp_image.c linking/mp_link.c startup/mp_startup.c
LINKED_HEADERS = $(wildcard cpu/*.h image/*.h linking/*.h startup/*.h)
.PHONY: test-linked
build/test-linked: $(LINKED_SOURCES) $(LINKED_HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) $(LINKED_INCLUDES) $(LINKED_SOURCES) -o $@
test-linked: build/test-linked
	sh fixtures/dynamic/build.sh build/dynamic
	./build/test-linked build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib
	sh image/test.sh build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib

JIT_REPLAY_PAYLOAD ?= build/jit-replay-payload
.PHONY: test-linked-replay
test-linked-replay:
	@set -eu; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	  $(CC) $(CFLAGS) $(WARNINGS) -Icpu cpu/mp_cpu.c jitreplay/generate.c -o "$$tmp/generate-replay"; \
	  "$$tmp/generate-replay" "$(JIT_REPLAY_PAYLOAD)/blocks.hex" "$$tmp/replay-blocks.S" "$$tmp/replay-table.c"; \
	  $(CC) $(CFLAGS) $(WARNINGS) -DMP_LINKED_REPLAY $(LINKED_INCLUDES) -Ijitreplay \
	    $(LINKED_SOURCES) jitreplay/mp_replay.c "$$tmp/replay-blocks.S" "$$tmp/replay-table.c" -o "$$tmp/test-linked-replay"; \
	  "$$tmp/test-linked-replay" "$(JIT_REPLAY_PAYLOAD)/mp-probe" "$(JIT_REPLAY_PAYLOAD)/libMacPadProbe.dylib"
