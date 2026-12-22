CC      = gcc
CFLAGS  = -std=c11 -O2 -Wall -Wextra -Werror -D_DEFAULT_SOURCE -Iinclude
SAN     = -g -fsanitize=address,undefined -fno-sanitize-recover=all
PY      = python3
SRC     = src/vm_model.c src/container_model.c src/bench.c src/linux_inspector.c src/json_out.c
HDR     = $(wildcard include/*.h)
ALL_SRC = src/main.c $(SRC)

.PHONY: all test run cli bench asan clean

all: build/vmvc

build:
	mkdir -p build

build/vmvc: $(ALL_SRC) $(HDR) | build
	$(CC) $(CFLAGS) $(ALL_SRC) -o $@

# Tests link main.c without its main() so they can call the dispatcher directly.
build/test_vmvc: tests/test_vmvc.c $(ALL_SRC) $(HDR) | build
	$(CC) $(CFLAGS) -DVMVC_NO_MAIN tests/test_vmvc.c $(ALL_SRC) -o $@

build/test_vmvc_asan: tests/test_vmvc.c $(ALL_SRC) $(HDR) | build
	$(CC) $(CFLAGS) $(SAN) -DVMVC_NO_MAIN tests/test_vmvc.c $(ALL_SRC) -o $@

test: build/vmvc build/test_vmvc asan
	./build/test_vmvc
	$(PY) tests/test_web_api.py

asan: build/test_vmvc_asan
	./build/test_vmvc_asan

run: build/vmvc
	$(PY) visualizer/run.py

cli: build/vmvc
	./build/vmvc --serve

bench: build/vmvc
	printf 'bench run 30\nquit\n' | ./build/vmvc --serve

clean:
	rm -rf build visualizer/__pycache__ tests/__pycache__
