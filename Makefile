CC ?= cc
CFLAGS ?= -O2
WARNINGS = -std=c11 -Wall -Wextra -Werror -pedantic
SOURCES = smoke/main.c cpu/mp_cpu.c loader/mp_macho.c loader/mp_fixture.c ipc/mp_ipc.c
.PHONY: all demo test clean
all: build/macpad-smoke
build/macpad-smoke: $(SOURCES) $(wildcard cpu/*.h loader/*.h ipc/*.h)
	mkdir -p build
	$(CC) $(CFLAGS) $(WARNINGS) -Icpu -Iipc -Iloader $(SOURCES) -o $@
demo: build/macpad-smoke
	./build/macpad-smoke
test: demo
	sh cpu/test.sh
	sh ipc/test.sh
	sh loader/test.sh
clean:
	rm -f build/macpad-smoke
