# Builds the launcher for Linux x86-64. Needs a C compiler and SDL2's headers; it uses the system's SDL2 when it runs.
CC      ?= cc
CFLAGS  ?= -O2
CFLAGS  += -std=gnu11 -D_GNU_SOURCE -Wall -Wextra -Wno-format-truncation -Ithird_party/nuklear -isystem third_party/stb $(shell sdl2-config --cflags)
LDLIBS  += $(shell sdl2-config --libs) -lm
OBJ     := $(patsubst src/%.c,build/%.o,$(wildcard src/*.c))

build/launcher: $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^ $(LDLIBS)
build/%.o: src/%.c $(wildcard src/*.h third_party/*/*.h)
	@mkdir -p build
	$(CC) $(CFLAGS) -c -o $@ $<
test: build/launcher
	python3 tests/test_launcher.py
clean:
	rm -rf build
.PHONY: test clean
