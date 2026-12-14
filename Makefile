CC ?= cc
CFLAGS ?= -O2
WARNINGS = -std=c11 -Wall -Wextra -Werror -pedantic
COMPONENTS = cpu loader ipc scheduler mailbox guestdata instrumentation startup surfaces image linking jitcache jitverify jitreplay guestfs services cachemeta guestinput jitnative guestcall guestfault guestargs guestdisplay darwinmsg darwinabi cachelookup guestnames bootsvc bootplan clockpage bootloader entryproof guestauth reloc12 darwinfiles cachemap cacherequest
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
test: demo test-guest-launch test-service-bootstrap
	@set -e; for dir in $(COMPONENTS); do sh "$$dir/test.sh"; done
clean:
	rm -f build/macpad-smoke build/test-linked build/test-linked-native build/test-guest-launch build/test-loader-entry build/test-loader-transfer build/test-rebase-entry

LINKED_INCLUDES = -Icpu -Iimage -Ilinking -Istartup -Iguestargs
LINKED_SOURCES = tests/dynamic/main.c cpu/mp_cpu.c image/mp_image.c linking/mp_link.c startup/mp_startup.c guestargs/mp_guestargs.c
LINKED_HEADERS = $(wildcard cpu/*.h image/*.h linking/*.h startup/*.h guestargs/*.h)
.PHONY: test-linked
build/test-linked: $(LINKED_SOURCES) $(LINKED_HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) $(LINKED_INCLUDES) $(LINKED_SOURCES) -o $@
test-linked: build/test-linked
	sh fixtures/dynamic/build.sh build/dynamic
	./build/test-linked build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib
	sh image/test.sh build/dynamic/mp-probe build/dynamic/libMacPadProbe.dylib

.PHONY: test-linked-chained
test-linked-chained: build/test-linked
	sh fixtures/dynamic/build.sh build/dynamic-chained --chained
	./build/test-linked --expect-chained build/dynamic-chained/mp-probe build/dynamic-chained/libMacPadProbe.dylib
	sh image/test.sh build/dynamic-chained/mp-probe build/dynamic-chained/libMacPadProbe.dylib
	sh linking/test.sh build/dynamic-chained/mp-probe build/dynamic-chained/libMacPadProbe.dylib

JIT_REPLAY_PAYLOAD ?= build/jit-replay-payload
LINKED_EXPECT ?=
.PHONY: test-linked-replay
test-linked-replay:
	@set -eu; tmp=$$(mktemp -d); trap 'rm -rf "$$tmp"' EXIT; \
	  $(CC) $(CFLAGS) $(WARNINGS) -Icpu cpu/mp_cpu.c jitreplay/generate.c -o "$$tmp/generate-replay"; \
	  "$$tmp/generate-replay" "$(JIT_REPLAY_PAYLOAD)/blocks.hex" "$$tmp/replay-blocks.S" "$$tmp/replay-table.c"; \
	  $(CC) $(CFLAGS) $(WARNINGS) -DMP_LINKED_REPLAY $(LINKED_INCLUDES) -Ijitreplay \
	    $(LINKED_SOURCES) jitreplay/mp_replay.c "$$tmp/replay-blocks.S" "$$tmp/replay-table.c" -o "$$tmp/test-linked-replay"; \
	  "$$tmp/test-linked-replay" $(LINKED_EXPECT) "$(JIT_REPLAY_PAYLOAD)/mp-probe" "$(JIT_REPLAY_PAYLOAD)/libMacPadProbe.dylib"

NATIVE_LINKED_SOURCES = $(LINKED_SOURCES) jitnative/mp_native.c jitcache/mp_jitcache.c
NATIVE_LINKED_HEADERS = $(LINKED_HEADERS) $(wildcard jitnative/*.h jitcache/*.h)
.PHONY: test-linked-native
build/test-linked-native: $(NATIVE_LINKED_SOURCES) $(NATIVE_LINKED_HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) -DMP_LINKED_NATIVE $(LINKED_INCLUDES) -Ijitnative -Ijitcache $(NATIVE_LINKED_SOURCES) -o $@
test-linked-native: build/test-linked-native
	./build/test-linked-native "$(JIT_REPLAY_PAYLOAD)/mp-probe" "$(JIT_REPLAY_PAYLOAD)/libMacPadProbe.dylib"


GUEST_LAUNCH_SOURCES = tests/guestlaunch/main.c cpu/mp_cpu.c guestdata/mp_guestdata.c guestfs/mp_guestfs.c guestcall/mp_guestcall.c guestfault/mp_guestfault.c ipc/mp_ipc.c scheduler/mp_scheduler.c services/mp_services.c surfaces/mp_surface.c
GUEST_LAUNCH_HEADERS = $(wildcard cpu/*.h guestdata/*.h guestfs/*.h guestcall/*.h guestfault/*.h ipc/*.h scheduler/*.h services/*.h surfaces/*.h)
.PHONY: test-guest-launch
build/test-guest-launch: $(GUEST_LAUNCH_SOURCES) $(GUEST_LAUNCH_HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) -Icpu -Iguestdata -Iguestfs -Iguestcall -Iguestfault -Iipc -Ischeduler -Iservices -Isurfaces $(GUEST_LAUNCH_SOURCES) -o $@
test-guest-launch: build/test-guest-launch
	./build/test-guest-launch

LOADER_ENTRY_SOURCES = tests/loaderentry/main.c cpu/mp_cpu.c image/mp_image.c startup/mp_startup.c guestargs/mp_entry.c
LOADER_ENTRY_HEADERS = $(wildcard cpu/*.h image/*.h startup/*.h guestargs/*.h)
.PHONY: test-loader-entry
build/test-loader-entry: $(LOADER_ENTRY_SOURCES) $(LOADER_ENTRY_HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) -Icpu -Iimage -Istartup -Iguestargs $(LOADER_ENTRY_SOURCES) -o $@
test-loader-entry: build/test-loader-entry
	sh fixtures/dynamic/build.sh build/dyld-start-app
	sh tests/fixtures/dyld-start/build.sh build/dyld-start
	python3 tests/fixtures/dyld-start/fixture.py --check-rejections build/dyld-start/mp-dyld
	./build/test-loader-entry build/dyld-start-app/mp-probe build/dyld-start/mp-dyld
	sh image/test.sh build/dyld-start/mp-dyld

.PHONY: test-loader-transfer
TRANSFER_ABI = darwinabi/mp_darwin.c clockpage/mp_clockpage.c bootsvc/mp_bootsvc.c
build/test-loader-transfer: $(LOADER_ENTRY_SOURCES) $(LOADER_ENTRY_HEADERS) $(TRANSFER_ABI) $(TRANSFER_ABI:.c=.h) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) -DMP_TEST_LOADER_TRANSFER -Icpu -Iimage -Istartup -Iguestargs -Idarwinabi -Iclockpage -Ibootsvc $(LOADER_ENTRY_SOURCES) $(TRANSFER_ABI) -o $@
test-loader-transfer: build/test-loader-transfer
	sh tests/fixtures/dyld-start/build.sh build/dyld-transfer --transfer
	./build/test-loader-transfer build/dyld-transfer/mp-app build/dyld-transfer/mp-dyld
	./build/test-loader-transfer build/dyld-transfer/mp-app-padded build/dyld-transfer/mp-dyld
	sh tests/fixtures/dyld-start/build.sh build/dyld-clock --transfer-clock
	./build/test-loader-transfer --boot-clock build/dyld-clock/mp-app build/dyld-clock/mp-dyld
	./build/test-loader-transfer --boot-clock build/dyld-clock/mp-app-padded build/dyld-clock/mp-dyld
	python3 -B tests/fixtures/dyld-start/test_stops.py build/test-loader-transfer build/dyld-transfer build/dyld-clock
	sh darwinabi/test.sh --linked

.PHONY: test-service-bootstrap
test-service-bootstrap:
	sh tests/fixtures/service-bootstrap/test.sh

REBASE_ENTRY_SOURCES = tests/rebaseentry/main.c cpu/mp_cpu.c image/mp_image.c image/mp_chain_inventory.c
REBASE_ENTRY_HEADERS = $(wildcard cpu/*.h image/*.h)
.PHONY: test-rebase-entry
build/test-rebase-entry: $(REBASE_ENTRY_SOURCES) $(REBASE_ENTRY_HEADERS) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) -Icpu -Iimage $(REBASE_ENTRY_SOURCES) -o $@
test-rebase-entry: build/test-rebase-entry
	sh tests/fixtures/self-rebase/build.sh build/self-rebase
	./build/test-rebase-entry build/self-rebase/mp-rebase
	sh tests/fixtures/self-rebase/test.sh build/self-rebase/mp-rebase
	sh image/test_chain_inventory.sh build/self-rebase/mp-rebase

.PHONY: test-rebase-chain
test-rebase-chain:
	sh tests/fixtures/self-rebase-chain/test.sh
