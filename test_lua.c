/* SPDX-FileCopyrightText: 2025 Dyne.org foundation
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Copyright (C) 2025 Dyne.org foundation
 * designed, written and maintained by Denis Roio <jaromil@dyne.org>
 *
 * This program is free software: you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation, either version 3 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Affero General Public License for more details.
 *
 * You should have received a copy of the GNU General Public
 * License along with this program.  If not, see
 * <https://www.gnu.org/licenses/>.
 *
 */

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>

#include <sfpool.h>

#if defined(MEM_SFPOOL)
// The upstream suite needs both many small blocks and a few very large ones.
// Each size class is a separate, fixed Sailfish pool, created before Lua.
static const size_t suite_counts[] = {
    1024, 2048, 32768, 524288, 4096, 4096, 2048, 2048, 512, 512, 64,
    32, 32, 256, 8, 8, 4, 4, 4, 4, 6, 3,
};

typedef struct lua_pools {
    sfpool_t pools[sizeof(suite_counts) / sizeof(*suite_counts)];
    size_t count;
} lua_pools;

static void *custom_lua_mem(void *ud, void *ptr, size_t osize, size_t nsize) {
    lua_pools *allocator = ud;
    sfpool_t *owner = NULL;
    if (ptr != NULL) {
        for (size_t i = 0; i < allocator->count && owner == NULL; ++i) {
            sfpool_t *pool = &allocator->pools[i];
            if (osize <= pool->block_size && sfpool_contains(pool, ptr)) owner = pool;
        }
        if (owner == NULL) return NULL;
        if (nsize <= owner->block_size) return sfpool_realloc(owner, ptr, nsize);
    } else if (nsize == 0) {
        return NULL;
    }

    for (size_t i = 0; i < allocator->count; ++i) {
        sfpool_t *pool = &allocator->pools[i];
        if (nsize > pool->block_size) continue;
        void *block = sfpool_malloc(pool, nsize);
        if (block != NULL && owner != NULL) {
            memcpy(block, ptr, osize);
            sfpool_free(owner, ptr);
        }
        return block;
    }
    return NULL;
}

static int teardown_pools(lua_pools *allocator) {
    int status = LUA_OK;
    for (size_t i = 0; i < allocator->count; ++i) {
        sfpool_t *pool = &allocator->pools[i];
        if (pool->free_count != pool->total_blocks) {
            fprintf(stderr, "Lua left blocks in use in the %u-byte Sailfish pool.\n",
                    pool->block_size);
            status = LUA_ERRRUN;
        }
        sfpool_teardown(pool);
    }
    if (status == LUA_OK && allocator->count != 0)
        printf("Lua Sailfish released %zu pools after checking their block counts.\n",
               allocator->count);
    return status;
}

static int trigger_oom(lua_State *L) {
    lua_pools *allocator = lua_touserdata(L, 1);
    size_t block_size = allocator->pools[0].block_size;
    lua_newuserdatauv(L, block_size, 0);
    return 0;
}

static size_t read_size(const char *text) {
    if (*text < '0' || *text > '9') return 0;
    char *end;
    errno = 0;
    uintmax_t value = strtoumax(text, &end, 10);
    return errno != 0 || *end != '\0' || value > SIZE_MAX ? 0 : (size_t)value;
}
#elif defined(MEM_SYSTEM)
static void *custom_lua_mem(void *ud, void *ptr, size_t osize, size_t nsize) {
    (void)ud;
    (void)osize;
    if (nsize == 0) {
        free(ptr);
        return NULL;
    }
    return realloc(ptr, nsize);
}
#endif

static int prepare_lua(lua_State *L) {
    lua_pushboolean(L, 1);
    lua_setglobal(L, "_U");
    luaL_openlibs(L);
    return 0;
}

static int run_script(lua_State *L) {
    const char *path = lua_touserdata(L, 1);
    if (luaL_loadfile(L, path) != LUA_OK) return lua_error(L);
    lua_call(L, 0, 0);
    return 0;
}

int main(int argc, char *argv[]) {
    bool suite = argc == 3 && strcmp(argv[1], "--suite") == 0;
    bool oom = argc == 4 && strcmp(argv[1], "--oom") == 0;
    if (!suite && argc != 4) {
        fprintf(stderr, "Usage: %s --suite script | script blocks blocksize | --oom blocks blocksize\n",
                argv[0]);
        return EXIT_FAILURE;
    }
    char *script_path = argv[suite ? 2 : 1];
    void *context = NULL;
#if defined(MEM_SFPOOL)
    lua_pools allocator = {0};
    context = &allocator;
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
    if (suite) {
        struct rlimit limits;
        if (getrlimit(RLIMIT_MEMLOCK, &limits) != 0) {
            perror("Reading Lua test process memlock limit");
            return EXIT_FAILURE;
        }
        // This synthetic workload uses enough arenas to exhaust the lock budget.
        limits.rlim_cur = 0;
        if (setrlimit(RLIMIT_MEMLOCK, &limits) != 0) {
            perror("Setting Lua test process memlock limit");
            return EXIT_FAILURE;
        }
        puts("Lua Sailfish suite uses unlocked Linux mappings (test process only).");
    }
#endif
    size_t class_count = suite ? sizeof(suite_counts) / sizeof(*suite_counts) : 1;
    uint64_t payload_bytes = 0;
    for (size_t i = 0; i < class_count; ++i) {
        size_t blocks = suite ? suite_counts[i] : read_size(argv[2]);
        size_t block_size = suite ? (size_t)8 << i : read_size(argv[3]);
        size_t bytes = sfpool_init(&allocator.pools[i], blocks, block_size);
        if (bytes == 0) {
            fprintf(stderr, "Sailfish Pool initialization failed (%zu blocks of %zu bytes).\n",
                    blocks, block_size);
            teardown_pools(&allocator);
            return EXIT_FAILURE;
        }
        ++allocator.count;
        payload_bytes += bytes;
    }
    printf("Lua Sailfish arena: %zu pools, %" PRIu64 " payload bytes.\n",
           allocator.count, payload_bytes);
#else
    if (oom) {
        fputs("The controlled OOM fixture requires Sailfish.\n", stderr);
        return EXIT_FAILURE;
    }
#endif
    int status = LUA_ERRMEM;
    lua_State *L = lua_newstate(custom_lua_mem, context);
    if (!L) {
        fprintf(stderr, "Failed to initialize Lua state.\n");
    } else {
        status = LUA_OK;
        if (!oom) {
            lua_pushcfunction(L, prepare_lua);
            status = lua_pcall(L, 0, 0, 0);
        }
        if (status == LUA_OK) {
#if defined(MEM_SFPOOL)
            if (oom) {
                lua_pushcfunction(L, trigger_oom);
                lua_pushlightuserdata(L, context);
                status = lua_pcall(L, 1, 0, 0);
                if (status == LUA_ERRMEM) {
                    puts("Lua Sailfish caught the expected allocation failure.");
                    status = LUA_OK;
                } else if (status == LUA_OK) {
                    fputs("Lua accepted an oversized allocation.\n", stderr);
                    status = LUA_ERRRUN;
                }
            } else
#endif
            {
                lua_pushcfunction(L, run_script);
                lua_pushlightuserdata(L, script_path);
                status = lua_pcall(L, 1, 0, 0);
            }
        }
        if (status != LUA_OK) {
            const char *message = lua_type(L, -1) == LUA_TSTRING ? lua_tostring(L, -1) : NULL;
            fprintf(stderr, "Error: %s\n", message ? message : "Lua raised a non-string error.");
        }
        lua_close(L);
    }
#if defined(MEM_SFPOOL)
    int cleanup_status = teardown_pools(&allocator);
    if (status == LUA_OK) status = cleanup_status;
    if (status == LUA_OK)
        puts("Lua Sailfish test passed after close and teardown.");
#else
    if (status == LUA_OK)
        puts("Lua system allocator test passed after close.");
#endif
    return status == LUA_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}
