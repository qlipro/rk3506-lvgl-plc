CC ?= cc
CFLAGS ?= -std=c99 -O2 -g
WARNINGS = -Wall -Wextra -Wpedantic -Werror
CPPFLAGS = -I.
SRC = plc_il.c plc_vm.c
JSON_SRC = plc_json.c
PROGRAM_SRC = plc_program.c plc_compile.c plc_layout.c
STORE_SRC = plc_store.c
IOMAP_SRC = plc_io_map.c
IOHW_SRC = plc_io_hw.c
RUNTIME_SRC = plc_runtime.c
HEADERS = plc.h plc_runtime.h plc_json.h plc_program.h plc_store.h plc_layout.h \
	plc_io_map.h plc_io_hw.h

.PHONY: all test sanitize clean board_check

all: test_plc plc_check test_plc_runtime test_plc_json test_plc_project test_plc_store test_plc_compile test_plc_layout test_plc_io_map test_plc_io_hw board_selftest

test_plc: test_plc.c $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc.c $(SRC)

plc_check: plc_check.c $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ plc_check.c $(SRC)

test_plc_runtime: test_plc_runtime.c $(SRC) $(RUNTIME_SRC) $(IOHW_SRC) $(IOMAP_SRC) $(JSON_SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_runtime.c $(SRC) $(RUNTIME_SRC) $(IOHW_SRC) $(IOMAP_SRC) $(JSON_SRC) -lpthread

test_plc_json: test_plc_json.c $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_json.c $(JSON_SRC) $(SRC)

test_plc_project: test_plc_project.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_project.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC)

test_plc_store: test_plc_store.c $(STORE_SRC) $(PROGRAM_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_store.c $(STORE_SRC) $(PROGRAM_SRC) $(JSON_SRC) $(SRC)

test_plc_layout: test_plc_layout.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_layout.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC)

test_plc_compile: test_plc_compile.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_compile.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC)

test_plc_io_map: test_plc_io_map.c $(IOMAP_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_io_map.c $(IOMAP_SRC) $(JSON_SRC) $(SRC)

test_plc_io_hw: test_plc_io_hw.c $(IOHW_SRC) $(IOMAP_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ test_plc_io_hw.c $(IOHW_SRC) $(IOMAP_SRC) $(JSON_SRC) $(SRC)

board_selftest: board_selftest.c $(STORE_SRC) $(PROGRAM_SRC) $(JSON_SRC) $(SRC) $(HEADERS)
	$(CC) $(CFLAGS) $(WARNINGS) $(CPPFLAGS) -o $@ board_selftest.c $(STORE_SRC) $(PROGRAM_SRC) $(JSON_SRC) $(SRC)

# Host run against a scratch directory; on the board use PLC_PROJECT_DIR.
board_check: board_selftest
	rm -rf /tmp/plc_board_check
	PLC_PROJECT_DIR=/tmp/plc_board_check ./board_selftest

test: test_plc test_plc_runtime test_plc_json test_plc_project test_plc_store test_plc_compile test_plc_layout test_plc_io_map test_plc_io_hw
	./test_plc
	./test_plc_runtime
	./test_plc_json
	./test_plc_project
	./test_plc_store
	./test_plc_compile
	./test_plc_layout
	./test_plc_io_map
	./test_plc_io_hw

SAN_FLAGS = -fsanitize=address,undefined -fno-omit-frame-pointer

sanitize:
	$(CC) -std=c99 -O1 -g $(WARNINGS) $(SAN_FLAGS) $(CPPFLAGS) \
		-o test_plc_san test_plc.c $(SRC)
	./test_plc_san
	$(CC) -std=c99 -O1 -g $(WARNINGS) $(SAN_FLAGS) $(CPPFLAGS) \
		-o test_plc_runtime_san test_plc_runtime.c $(SRC) $(RUNTIME_SRC) $(IOHW_SRC) $(IOMAP_SRC) $(JSON_SRC) -lpthread
	./test_plc_runtime_san
	$(CC) -std=c99 -O1 -g $(WARNINGS) $(SAN_FLAGS) $(CPPFLAGS) \
		-o test_plc_json_san test_plc_json.c $(JSON_SRC) $(SRC)
	./test_plc_json_san
	$(CC) -std=c99 -O1 -g $(WARNINGS) $(SAN_FLAGS) $(CPPFLAGS) \
		-o test_plc_project_san test_plc_project.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC)
	./test_plc_project_san
	$(CC) -std=c99 -O1 -g $(WARNINGS) $(SAN_FLAGS) $(CPPFLAGS) \
		-o test_plc_store_san test_plc_store.c $(STORE_SRC) $(PROGRAM_SRC) $(JSON_SRC) $(SRC)
	./test_plc_store_san
	$(CC) -std=c99 -O1 -g $(WARNINGS) $(SAN_FLAGS) $(CPPFLAGS) \
		-o test_plc_compile_san test_plc_compile.c $(PROGRAM_SRC) $(JSON_SRC) $(SRC)
	./test_plc_compile_san

clean:
	rm -f test_plc plc_check test_plc_runtime test_plc_json test_plc_project \
		test_plc_store test_plc_compile board_selftest test_plc_io_map \
		test_plc_io_hw \
		test_plc_san \
		test_plc_runtime_san \
		test_plc_json_san test_plc_project_san test_plc_store_san \
		test_plc_compile_san
