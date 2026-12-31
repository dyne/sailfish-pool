<!--
SPDX-FileCopyrightText: 2025 Dyne.org foundation
SPDX-License-Identifier: GPL-3.0-or-later
-->

![](https://raw.githubusercontent.com/dyne/sailfish-pool/refs/heads/main/sailfish-pool.jpg)

This is a lightweight pool manager for small memory allocations in C,
optimized for data privacy and speed.

It does not work as a drop-in replacement of memory functions using
the "LD_PRELOAD trick") because it also requires initialization and
teardown.

Also a single sfpool cannot share concurrent memory access:
multi-threaded applications should create and initialize a different
sfpool for each running thread.

## Features

- **Portable**: Tested to run on 32 and 64 bit targets: Apple/OSX and MS/Windows, ARM and x86 as well WASM
- **Fast**: Efficiently manages small, fixed-size memory blocks using a preallocated memory pool.
- **Private**: The arena can use locked memory, depending on the platform and configuration. Returning a block to the arena overwrites it before relinking it.
- **Transparent**: Supports `realloc()` for transparent transition to system alloc on big sizes.
- **Steady**: The free list and arena address check take constant time. Overwriting a returned block takes time proportional to its capacity.
- **Fallback**: Resorts to system `malloc()` when pool is exhausted to continue functioning.

## Intended use case

The primary use case for 🌊 sailfish-pool is within
[Zenroom](https://zenroo.org), our small virtual machine (VM) designed
for cryptographic operations where Lua is embedded.

Zenroom's main target is WebAssembly (WASM), which [we extensively use
at work](https://forkbomb.solutions) to simplify end-to-end
encryption. This explains the 32-bit support of this allocator.

In Zenroom, a significant amount of small memory allocations occur,
typically involving octets for hashes, elliptic curve points,
cryptographic keys, zero-knowledge proofs, and other cryptographic
operations. These allocations frequently have sizes below 256
bytes. As cryptographic algorithms evolve, particularly with the
advent of post-quantum cryptography, the pool size can be fine-tuned
to accommodate these growing requirements.

## Usage

To use the custom memory manager in your project, include `sfpool.h`
and use the provided functions.

The header includes its own implementation and uses internal linkage,
so it is safe to include from multiple translation units in the same
program.

### High Level API

The main entry point is the [🌊 High Level API documented
here](https://dyne.org/sailfish-pool/group__sfpool.html) and
constituted by init/teardown functions initalizing an sfpool context
and malloc/free/realloc functions for common memory operations. Also a
function to verify if a pointer is contained in the pool and one to
report status.

### Utilities API

Some internal functions are exposed as the [🌊 utilities API
documented here](https://dyne.org/sailfish-pool/group__sfutil.html)
and they may be useful also to host applications: fast and portable
memory zeroing, memory alignment and the internal portable
implementations for secure allocation and free.

### Allocation ownership at the secure-release baseline

The caller supplies the `sfpool_t` and keeps it alive until all allocations
have been released. Each pool has one arena. Its free list uses the first
pointer-sized word of each free block. A live block has a fixed capacity, and
the pool does not record its requested size. Popping a free block leaves the
old link word in its bytes until the caller overwrites it. The current heap
fallback is unconditional when a request exceeds the block size or the free
list is empty.

| Route | Current extent, owner and failure behavior | Work needed for secure release |
| --- | --- | --- |
| `sfpool_init` | Clears caller-owned state, checks the block count, minimum size, power of two and `size_t` product, then acquires `nmemb * blocksize + ptr_align` bytes via `sfutil_secalloc`. Invalid arguments and backend failure return zero. The pool retains the raw base and rounds the usable base up by at most `ptr_align - 1` bytes. | Check the addition and the range of every stored count, capacity and offset. A valid `size_t` product can still narrow into the current `uint32_t` fields or offsets. Unwind any failure after acquiring the raw buffer. |
| In-pool allocation and return | `sfpool_malloc` pops a block when the request fits and one is free. The caller owns the live bytes. `sfpool_free` zeros the full block and restores the link, returning ownership to the free list. `sfpool_contains` reports range membership. Callers must supply the original live block base to release or resize. | Validate block identity and live state before release. Track the requested extent separately from capacity and use one release path for the two random overwrites. |
| Heap fallback | Oversized requests or an empty list call `malloc(size)`. Failure returns null. A successful result lies outside the arena, where system `realloc` and `free` own resizing and release. A failed system resize leaves the old pointer with the caller. The pool neither tracks nor wipes heap allocations. | Remove per-request fallback. Check oversize and exhaustion separately from arena creation failure. |
| Resize and zero size | `sfpool_realloc(pool, NULL, size)` uses `sfpool_malloc`, where zero can consume a pool block. With a live pointer and zero size, resize calls `sfpool_free` and returns null. A resize within pool capacity returns the same pointer without clearing a truncated tail. Growth beyond capacity allocates `size` heap bytes, copies a full pool block, then zeros and relinks the old block. If allocation fails, the caller still owns the original pool block. | Use the live size to bound copies, account for the truncated tail, and keep the original allocation on a failed growth. |
| `lua_close` | `test_lua.c` supplies Sailfish to `lua_newstate` under `MEM_SFPOOL`. Lua releases its objects through the callback during close. The success path then tears down the arena and frees the heap-owned `sfpool_t`. An early state-creation error or script failure skips pool cleanup. | Check the pool init result before handing the callback to Lua. Close Lua first whenever it exists, then release the arena and the pool context on every exit. |
| `sfpool_teardown` and `sfutil_secfree` | Teardown releases the raw arena. It does not walk live blocks, wipe the arena, reclaim fallback allocations or reset arena pointers. The utility expects the raw allocation base and original requested size, with platform details below. | Wipe while memory is still owned, use the exact backend extent and make the failed-init and repeated-teardown states safe. |

| Arena backend | Acquisition and locking | Release |
| --- | --- | --- |
| Emscripten | `malloc(size + ptr_align)` in linear memory, without a lock | `free` of the raw base |
| Windows | `VirtualAlloc` reserves and commits the padded size. It does not request `VirtualLock`. | `VirtualFree(raw, 0, MEM_RELEASE)`, with the return value unchecked |
| Apple | Anonymous `mmap` of the padded size. `MAP_FAILED` becomes null and the `mlock` result is ignored. | `munmap` of the raw base and padded size, with the return value unchecked |
| Other POSIX | Anonymous `mmap` of the padded size. `MAP_LOCKED` is requested only if `getrlimit` succeeds and the padded size fits the soft limit. The limit check alone does not establish that the pages are locked. | Same `munmap` route |

POSIX release recomputes the padded size from `total_bytes`, so a narrowed
count can leave part of the original mapping behind. The standalone utility
also relies on callers passing the same size back. The next allocator changes
need to keep acquisition and release extents paired, check locking and release
results as appropriate for each platform, and document what each backend
guarantees.

#### Consumers

- In Sailfish, `sfpool_test.c` covers the normal allocation, resize, return and
  teardown paths. Its free-list check takes and returns a one-byte request
  in the arena. `sfpool_fallback_test.c` exhausts a one-block arena with a
  64-byte request, then checks that the next 64-byte request lives on the
  heap and remains there after growth. The realloc OOM, zeroing and
  multi-translation-unit fixtures cover the other focused paths.
- At Zenroom revision `2565e0d`, `src/zenroom.c` creates Lua with the system
  allocator, creates the process-wide `ZMM` pool and then switches the Lua
  callback. `src/zen_memory.c` routes new userdata through Sailfish and
  other new Lua allocations through the heap. It uses Sailfish's range check
  for later frees and resizes, including objects created before the switch.
  `zen_teardown` closes Lua before destroying the pool.
- Zenroom's `src/zen_octet.h` also chooses an allocator through the current
  `ZMM` for `zmalloc`, `zrealloc` and `zfree`. Callers include octets,
  crypto and numeric modules, I/O, diagnostics and X.509. The integration
  must preserve matched allocators and replace the global ownership
  assumption when it moves secret keyring storage to a VM-local pool.
- Zenroom's vendored `src/sfpool.h` already guards padded-size overflow,
  guards null or inactive pools in several paths, and clears arena state
  at teardown. Reconcile these safeguards before importing a new header.

#### Baseline verification

On Linux x86-64 at Sailfish revision `a1271e9`, GCC and Clang completed all
six sanitizer stress cases with the default profiling and all six again with
profiling disabled in a test-only header copy. The header was 12,360 bytes.
Both compilers reported a 96-byte `sfpool_t` with profiling and 48 bytes
without it. The fallback fixture passed in both GCC variants.

The Lua 5.4.7 suite completed with Sailfish under GCC ASan and UBSan in both
profiling variants and in the optimized build with profiling. The fixture
sets Lua's `_U` mode, which excludes some long and non-portable upstream
cases. The final script marker was followed by the close hook, the pool
status printed after `lua_close`, and a zero exit status after teardown.
The extra floating-point divide-by-zero sanitizer flagged a deliberate Lua
floating-point operation before close when applied to the Lua library.

The intermittent stress crashes and Lua teardown crash reported in April
2026 did not recur in those direct runs. The shell harness failure did recur:
with the default shell and no external `time`, the legacy stress and Lua
make targets returned zero after launching none of their tests.

## Quality Assurance

`make check` runs the six sanitizer-backed stress cases and the fallback,
realloc OOM, zeroing and multi-translation-unit tests. It uses the shell's
normal exit status for each test. To add timing, pass `TIME=/usr/bin/time`
when that executable is installed.

For the standalone stress test you can also build and run it directly:

    gcc -Wall -Wextra -g -fsanitize=address -fsanitize=undefined -I. sfpool_test.c -o sfpool_test
    ./sfpool_test

The test suite will allocate and deallocate memory in various patterns
to simulate different usage scenarios and assert the correctness of
the memory management.

The most useful local commands are `make sfpool_test`, `make check`,
and `make check-lua`.

Additional tests are available: `make wasm` builds and runs the
test as a WASM binary when `EMSDK` is available and pointing to an
Emscripten installation.

`make check-lua` builds the fixture against Lua 5.4.7 and runs that release's
upstream user-test suite with Sailfish as the allocator. The fixture prints
its final success line after closing Lua, verifying that Lua returned all pool
blocks, and tearing down the arena.

All tests are constantly verified in [continuous integration by Github
actions](https://github.com/dyne/sailfish-pool/actions).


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

[![software by Dyne.org](https://files.dyne.org/software_by_dyne.png)](http://www.dyne.org)
