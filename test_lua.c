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
#include <stdio.h>
#include <stdlib.h>

// sailfish pool
#include <sfpool.h>

static void *custom_lua_mem(void *ud, void *ptr, size_t osize, size_t nsize);

#if defined(MEM_SYSTEM)
#define lua_malloc(size)       malloc(size)
#define lua_realloc(ptr, size) realloc(ptr,size)
#define lua_free(ptr)          free(ptr)
#elif defined(MEM_SFPOOL)
#define lua_malloc(size)       sfpool_malloc(ud, size)
#define lua_realloc(ptr, size) sfpool_realloc(ud, ptr, size)
#define lua_free(ptr)          sfpool_free(ud, ptr)
#endif

int main(int argc, char* argv[]) {
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <lua_script_path> blocks blocksize\n", argv[0]);
        return 1;
    }
    const char* script_path = argv[1];
    void *allocator = NULL;
#if defined(MEM_SFPOOL)
    sfpool_t pool;
    if (sfpool_init(&pool, atoi(argv[2]), atoi(argv[3])) == 0) {
        fprintf(stderr, "Sailfish Pool initialization failed (%s blocks of %s bytes).\n",
                argv[2], argv[3]);
        return EXIT_FAILURE;
    }
    allocator = &pool;
#endif
    int status = LUA_ERRMEM;
    lua_State* L = lua_newstate(custom_lua_mem, allocator);
    if (!L) {
        fprintf(stderr, "Failed to initialize Lua state.\n");
    } else {
        // Select the upstream user-test mode when running all.lua.
        lua_pushboolean(L, 1);
        lua_setglobal(L, "_U");
        luaL_openlibs(L);
        status = luaL_loadfile(L, script_path);
        if (status == LUA_OK)
            status = lua_pcall(L, 0, LUA_MULTRET, 0);
        if (status != LUA_OK) {
            const char *message = lua_tostring(L, -1);
            fprintf(stderr, "Error: %s\n", message ? message : "Lua raised a non-string error.");
        }
        lua_close(L);
    }
#if defined(MEM_SFPOOL)
    sfpool_status(&pool);
    if (pool.free_count != pool.total_blocks) {
        fprintf(stderr, "Lua left Sailfish Pool blocks in use after close.\n");
        if (status == LUA_OK) status = LUA_ERRRUN;
    }
    sfpool_teardown(&pool);
    if (status == LUA_OK)
        puts("Lua Sailfish test passed after close and teardown.");
#else
    if (status == LUA_OK)
        puts("Lua system allocator test passed after close.");
#endif
    return status == LUA_OK ? EXIT_SUCCESS : EXIT_FAILURE;
}

static void *custom_lua_mem(void *ud, void *ptr, size_t osize, size_t nsize) {
    (void)ud;
    (void)osize;
    if (nsize == 0) {
        lua_free(ptr);
        return NULL;
    }
    if (ptr == NULL) {
        void *ret = lua_malloc(nsize);
        if (!ret)
            fprintf(stderr, "Malloc out of memory, requested %zu B\n", nsize);
        return ret;
    }
    return lua_realloc(ptr, nsize);
}
