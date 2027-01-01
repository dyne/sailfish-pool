<!--
SPDX-FileCopyrightText: 2025 Dyne.org foundation
SPDX-License-Identifier: GPL-3.0-or-later
-->

Use Sailfish to keep small secrets such as session keys in a fixed-size
memory pool. When you free a block, Sailfish overwrites the entire block
twice with fresh random bytes before it can be reused.

**Upgrading?** Sailfish no longer falls back to the heap. Check for `NULL`
when a request exceeds the block size or the pool is full. Always resize
and free a block through the pool that allocated it.
Rebuild all code that uses `sfpool_t` and keep initialized pools at a
fixed address.

## Allocate a session key

Copy `sfpool.h` into your project. The header includes the implementation.
This Linux example generates a session key directly in one of
eight 32-byte slots.

```c
#include <unistd.h>
#include "sfpool.h"

int main(void) {
    sfpool_t pool = {0};
    if (!sfpool_init(&pool, 8, 32)) return EXIT_FAILURE;

    uint8_t *key = sfpool_malloc(&pool, 32);
    if (!key) {
        sfpool_teardown(&pool);
        return EXIT_FAILURE;
    }

    int status = getentropy(key, 32);
    if (status == 0) {
        /* Use the key here. */
    }
    sfpool_free(&pool, key);
    sfpool_teardown(&pool);
    return status == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
```

Save this as `example.c` and compile it with `cc -std=gnu11 example.c -o example`.
On macOS and iOS, use `CCRandomGenerateBytes` in place of `getentropy`.
On Windows, use CNG and link with `-lbcrypt` on MinGW.

## Size the pool

Choose a power-of-two block size that fits your largest request and is at
least `sizeof(void *)`. Each allocation takes one block. Set the block count
to the most allocations you expect to hold at once.

`sfpool_init` returns the payload size in bytes, or zero on failure. The
payload must fit in `UINT32_MAX`. Budget another four bytes per block plus
`ptr_align` bytes per pool, before platform page rounding. Larger blocks
also take longer to wipe.

## Handle secrets

- Write directly into the block. Initialize every byte you read, including
  any bytes added by a resize. New storage can contain a free-list pointer.
- Use one pool per thread or serialize access. Keep the initialized
  `sfpool_t` at its original address. Pass a pointer to it. Sailfish
  rejects copies of the pool structure.
- Free each block as soon as you finish with it. Discard all pointers to it.
  `sfpool_contains` checks whether an address starts a live block. It cannot
  tell whether that address has been reused.

| Request | Result |
| --- | --- |
| Allocate zero bytes | Returns `NULL` |
| Resize a `NULL` pointer | Acts like `sfpool_malloc` |
| Shrink a live block | Keeps the address and overwrites the removed bytes twice |
| Grow within capacity | Keeps the address and the original bytes |
| Grow beyond capacity | Returns `NULL` and leaves the original block intact |
| Resize a live block to zero | Frees the block and returns `NULL` |

For a nonzero resize, check the result before replacing your pointer.

## Wipe or release the pool

**Normally, call `sfpool_teardown(&pool)` alone.** It automatically wipes
every block, the size table and padding twice with fresh random bytes,
then releases the buffer. You don't need to call `sfpool_wipe` first.

Use `sfpool_wipe(&pool)` just before process exit if your sandbox allows
overwrites but forbids releasing memory. It performs the same wipe and
leaves the buffer allocated. The pool can no longer serve requests.
If execution continues, call `sfpool_teardown` to release the buffer
before reinitializing the pool.

Stop all users first. Discard every block pointer after either call.
Both calls tolerate `NULL`, a zero-initialized pool, failed initialization
and repeated cleanup. Keep the pool structure alive until cleanup finishes.
Never free or unmap its buffer yourself.

## Check the runtime

Keep the system random source available until teardown. If the initial
probe fails, pool setup fails. If either overwrite fails, Sailfish exits
the native process immediately or aborts the WebAssembly instance. Discard
an aborted instance.

| Target | Random source | Page locking |
| --- | --- | --- |
| Linux | Nonblocking `getrandom` | Requests `MAP_LOCKED` within the soft memlock limit |
| macOS 10.10+ and iOS 8+ | CommonCrypto `CCRandomGenerateBytes` | Attempts `mlock` and continues if it fails |
| Other supported POSIX systems | `getentropy`, which may block | Requests `MAP_LOCKED` within the soft memlock limit |
| Windows | CNG via BCrypt | Unlocked |
| Emscripten | Node.js `crypto.randomFillSync` with CommonJS, otherwise Web Crypto | Unlocked |

Page locking aims to keep memory out of swap. Successful setup does not
guarantee locked pages. Other code in your process can read the pool
while it is mapped. Sailfish can only wipe the bytes it owns. Copies in
swap, logs, temporary buffers or other parts of your application may
survive. A WebAssembly host can read linear memory.

## Reference and tests

See the [pool API](https://dyne.org/sailfish-pool/group__sfpool.html) and
[memory utilities](https://dyne.org/sailfish-pool/group__sfutil.html).

Run `make check` for native tests, `make check-lua` for the Lua allocator
and `make wasm` for Emscripten and Node.js. The native and WebAssembly
tests replay the same requests across two pools. After each request they
check ownership, free counts and every live byte, even when a resize fails.

Build the reference with `doxygen Doxyfile` and open `docs/index.html`.

## License

Copyright (C) 2025 Dyne.org foundation

Designed and written by [Jaromil](https://jaromil.dyne.org).

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or (at
your option) any later version.

This program is distributed in the hope that it will be useful, but
WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <https://www.gnu.org/licenses/>.

[![software by Dyne.org](https://files.dyne.org/software_by_dyne.png)](https://www.dyne.org)
