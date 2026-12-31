# SPDX-FileCopyrightText: 2025 Dyne.org foundation
# SPDX-License-Identifier: GPL-3.0-or-later

CC ?= gcc
CCACHE ?= $(if $(filter ccache,$(notdir $(firstword $(CC)))),,$(shell command -v ccache 2>/dev/null))
TIME ?=
NODE ?= node
CC_TARGET := $(shell $(CC) -dumpmachine)
ifneq (,$(or $(findstring mingw,$(CC_TARGET)),$(findstring windows,$(CC_TARGET))))
POOL_LIBS := -lbcrypt
endif

CFLAGS ?= -Wall -Wextra -g -fsanitize=address -fsanitize=undefined	\
-fsanitize=float-divide-by-zero -fsanitize=float-cast-overflow			\
-fsanitize=leak -fno-sanitize-recover=all

LUASRC=lua-5.4.7
LUAURL=https://www.lua.org

# EMSCRIPTEN settings
JS_INIT_MEM :=8MB
JS_MAX_MEM := 256MB
JS_STACK_SIZE := 7MB
ld_emsdk_settings := -I ${EMSCRIPTEN}/system/include/libc
ld_emsdk_settings += -s MODULARIZE=1 -s SINGLE_FILE=1
ld_emsdk_settings += -s EXIT_RUNTIME=1
ld_emsdk_settings += -s INITIAL_MEMORY=${JS_INIT_MEM} -s MAXIMUM_MEMORY=${JS_MAX_MEM}
ld_emsdk_settings += -s STACK_SIZE=${JS_STACK_SIZE} -s MALLOC=dlmalloc --no-heap-copy -sALLOW_MEMORY_GROWTH=1
ld_emsdk_settings += -s EXPORTED_RUNTIME_METHODS='["ccall","cwrap"]'
ld_emsdk_settings += -s EXPORTED_FUNCTIONS='["_malloc","_free","_calloc","_realloc","_main"]'
ld_emsdk_optimizations := -g -sUSE_SDL=0 -sEVAL_CTORS=1
cc_emsdk_optimizations := -g -sUSE_SDL=0 -sEVAL_CTORS=1
emsdk_cflags  := ${cc_emsdk_optimizations}
emsdk_ldflags := ${ld_emsdk_optimizations} ${ld_emsdk_settings}

.PHONY: check check-bounds check-denial check-lua wasm clean
.DEFAULT_GOAL := sfpool_test

TESTS := sfpool_test sfpool_bounds_test sfpool_no_fallback_test sfpool_no_fallback_release sfpool_realloc_oom_test sfutil_zero_test sfpool_multi
ifneq (,$(findstring linux,$(CC_TARGET)))
TESTS += sfpool_random_test
endif

%.o: %.c sfpool.h
	$(CCACHE) $(CC) $(CPPFLAGS) $(CFLAGS) -UNDEBUG -I. -c $< -o $@

sfpool_test: sfpool_test.o
sfpool_bounds_test: sfpool_bounds_test.o
sfpool_no_fallback_test: sfpool_no_fallback_test.o
sfpool_no_fallback_release: sfpool_no_fallback_release.o
sfpool_realloc_oom_test: sfpool_realloc_oom_test.o
sfutil_zero_test: sfutil_zero_test.o
sfpool_multi: sfpool_multi_a.o sfpool_multi_b.o
sfpool_random_test: sfpool_random_test.o

$(TESTS):
	$(CC) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(LDLIBS) $(POOL_LIBS)

sfpool_no_fallback_release.o: sfpool_no_fallback_test.c sfpool.h
	$(CCACHE) $(CC) $(CPPFLAGS) $(CFLAGS) -DNDEBUG -I. -c $< -o $@

check-bounds: sfpool_bounds_test sfpool_multi
	$(TIME) ./sfpool_bounds_test
	$(TIME) ./sfpool_multi

check-denial: sfpool_no_fallback_test sfpool_no_fallback_release
	$(TIME) ./sfpool_no_fallback_test
	$(TIME) ./sfpool_no_fallback_release

check: check-bounds check-denial $(TESTS)
	$(TIME) ./sfpool_test 1024 128
	$(TIME) ./sfpool_test 2048 128
	$(TIME) ./sfpool_test 4096 128
	$(TIME) ./sfpool_test 1024 256
	$(TIME) ./sfpool_test 2048 256
	$(TIME) ./sfpool_test 4096 256
	ASAN_OPTIONS="$${ASAN_OPTIONS:+$$ASAN_OPTIONS:}allocator_may_return_null=1" $(TIME) ./sfpool_realloc_oom_test
	$(TIME) ./sfutil_zero_test
ifneq (,$(filter sfpool_random_test,$(TESTS)))
	$(TIME) ./sfpool_random_test
endif

LUA_MEM_TEST ?= MEM_SFPOOL
LUA_CFLAGS ?= -O2

check-lua: test_lua.c sfpool.h
	$(info Build a Lua interpreter using sfpool as memory manager.)
	@[ -r ${LUASRC}.tar.gz ] || \
	 curl -fL ${LUAURL}/ftp/${LUASRC}.tar.gz -o ${LUASRC}.tar.gz
	@[ -d ${LUASRC} ] || tar xf ${LUASRC}.tar.gz
	@[ -r ${LUASRC}/src/liblua.a ] || $(MAKE) -C ${LUASRC}
	$(CCACHE) $(CC) $(CPPFLAGS) $(LUA_CFLAGS) -I. -I${LUASRC}/src -D${LUA_MEM_TEST} -c test_lua.c -o test_lua.o
	$(CC) $(LUA_CFLAGS) $(LDFLAGS) -o test_lua test_lua.o ${LUASRC}/src/liblua.a -lm $(LDLIBS) $(POOL_LIBS)
	@[ -r ${LUASRC}-tests.tar.gz ] || \
	 curl -fL ${LUAURL}/tests/${LUASRC}-tests.tar.gz -o ${LUASRC}-tests.tar.gz
	@[ -d ${LUASRC}-tests ] || tar xf ${LUASRC}-tests.tar.gz
	cd ${LUASRC}-tests && $(TIME) ../test_lua --suite all.lua
ifeq ($(LUA_MEM_TEST),MEM_SFPOOL)
	$(TIME) ./test_lua --oom 128 4096
endif

wasm:
	$(info Build Web Assembly target with EMSCRIPTEN and run test.)
	"${EMSDK}/upstream/emscripten/emcc" \
		${emsdk_cflags} -UNDEBUG sfpool_test.c -I. -o sfpool.js ${emsdk_ldflags}
	$(TIME) $(NODE) -e "require('./sfpool.js')().catch(error => { console.error(error); process.exitCode ||= 1; })"
	"${EMSDK}/upstream/emscripten/emcc" \
		${emsdk_cflags} -DNDEBUG sfpool_no_fallback_test.c -I. -o sfpool-denial.js ${emsdk_ldflags}
	$(TIME) $(NODE) -e "require('./sfpool-denial.js')().catch(error => { console.error(error); process.exitCode ||= 1; })"

clean:
	@rm -f *.o $(TESTS) test_lua sfpool.js sfpool-denial.js
	$(info Build clean.)
