CC ?= cc
CFLAGS ?= -O2
WARNINGS = -std=c11 -Wall -Wextra -Werror -pedantic
COMPONENTS = cpu loader ipc scheduler mailbox guestdata instrumentation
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
	rm -f build/macpad-smoke
