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
- **Private**: The arena can use locked memory, depending on the platform and configuration. Returning a block to the arena overwrites it twice with fresh random bytes before relinking it.
- **Bounded**: Each request stays within the arena. Oversized requests and exhaustion return NULL.
- **Steady**: The free list and live-block check take constant time. Overwriting a returned block takes time proportional to its capacity.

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

The [high-level API](https://dyne.org/sailfish-pool/group__sfpool.html)
includes `sfpool_init`, `sfpool_teardown`, `sfpool_malloc`, `sfpool_free`,
`sfpool_realloc`, `sfpool_contains` and `sfpool_status`.

Check that `sfpool_init` returns a nonzero payload size before using the pool.
Choose a power-of-two block size at least as large as a pointer and large
enough for the largest request. Choose the block count for the peak number
of simultaneous allocations. Each allocation occupies a whole block. The
payload must fit within `UINT32_MAX` bytes. The backing allocation also
includes a 4-byte live size per block and `ptr_align` bytes of alignment
allowance. This is 3.125% of payload at 128 bytes per block and 1.5625% at
256 bytes per block, before alignment allowance and platform page rounding.
The function signatures and `sfpool_t` layout are unchanged from the
bounded allocator. Keep the pool context alive until teardown and
serialize access to each pool.

`sfpool_malloc(pool, 0)` returns NULL. `sfpool_realloc(pool, NULL, size)` is
the same as `sfpool_malloc(pool, size)`. For a live block, a zero-size resize
returns the block to the pool and returns NULL. A nonzero resize within
capacity keeps its address. Shrinking from the current requested size
overwrites only the retired tail. Growth exposes bytes with unspecified
values. If growth exceeds the block size, the original allocation and its
bytes are retained. Check the returned pointer before replacing the
original.

`sfpool_free(pool, NULL)` has no effect. `sfpool_contains` accepts only the
start address of a live block in the specified pool. Discard pointers to
returned blocks because a reused address carries no allocation generation.
A second teardown after the first or after failed initialization has no effect.

### Randomness and failure

Pool setup probes the entropy source before allocating the backing store. If
the probe fails, `sfpool_init` returns zero and `sfutil_secalloc` returns NULL.
Linux uses non-blocking `getrandom` from the kernel's urandom source. An
uninitialized source or a denied call fails the probe. macOS requires 10.12
or later for `getentropy`. Other POSIX builds need a libc that provides
`getentropy` and may block at setup while the system seeds its generator.
Windows uses the system-preferred CNG generator. Link Windows consumers with
the BCrypt library (`-lbcrypt` with MinGW). In Emscripten, the supported hosts are Node and
browsers or workers that provide Web Crypto for the WASM heap. Node uses
`crypto.randomFillSync` when CommonJS is available. The host must provide
its cryptographic API throughout the lifetime of the pool.

Sailfish makes two full passes with fresh source bytes on each retired
extent. Free and resize to zero cover the entire block. Shrink covers the
tail that ceased to be live. Teardown overwrites the whole backing
allocation, including live and free blocks, the size table and alignment
allowance. `sfutil_secfree` overwrites its entire allocation, which includes
the requested size and alignment allowance. A returned block retains the
second pass's bytes except for the free-list link. The overwrite copies no
secret bytes out of the arena. All work is proportional to the retired
extent.

If either release pass cannot finish, Sailfish terminates the native process
with a failure exit status or aborts the Emscripten instance before publishing
the new size, relinking the block or releasing backing storage. An embedding
host must discard an aborted WASM instance.

On Linux, Sailfish requests `MAP_LOCKED` when the backing extent is within
the soft memlock limit. The limit check alone does not establish that the
pages are locked. macOS attempts `mlock` and continues if it fails. Windows
uses `VirtualAlloc` without `VirtualLock`. Emscripten uses unlocked linear
memory visible to the host. The overwrite covers bytes Sailfish owns in
the allocation. The policy makes no guarantee about swap, compiler
temporaries, copies held by callers or a host that can read WASM memory.

### Measured release cost

The header grew from 12,360 bytes at the original baseline to 15,251 bytes.
The profiled `sfpool_t` was 96 bytes on Linux x86-64 in both builds. The
bounded allocator at `874edbd` used one live bit per block. The current
allocator uses four bytes per block to remember how much is live.

A Linux x86-64 GCC `-O2 -DNDEBUG` benchmark used 4096 blocks of 256 bytes.
The table gives medians across 11 samples after two warmup samples. Each
sample timed 80,000 allocate/write/free cycles, 80,000 in-place
shrink-to-128/grow pairs and a teardown of the full arena.

| Build | Allocate/write/free | Shrink/grow | Teardown |
| --- | ---: | ---: | ---: |
| Original baseline `a1271e9` | 54 ns | 4.4 ns | 0.074 ms |
| Bounded allocator `874edbd` | 58 ns | 5.3 ns | 0.072 ms |
| Two random passes | 604 ns | 342 ns | 2.225 ms |

### Migrating from heap fallback

Oversized requests and exhausted pools formerly allocated from the system
heap. Sailfish now returns NULL on these paths in debug and release builds.
Applications that need system allocations must make that choice explicitly
and pass each allocation to its matching allocator for resizing and release.
Audit any code that treated `sfpool_contains` as an address-range check or
passed system pointers to Sailfish. Increasing block size raises the memory
reserved per allocation and the cost of returning it.

### Utilities API

Some internal functions are exposed as the [🌊 utilities API
documented here](https://dyne.org/sailfish-pool/group__sfutil.html)
and they may be useful also to host applications: fast and portable
memory zeroing, memory alignment and the internal portable
implementations for secure allocation and free.

### Allocation ownership at the secure-release baseline

These tables record behavior at the original baseline, `a1271e9`. Each pool
had one arena and used the first pointer-sized word of each free block for
its link. A live block had a fixed capacity and no requested-size record.
Popping a free block left the old link word in its bytes. Oversized requests
and exhaustion used unconditional heap fallback.

| Route | Baseline extent, owner and failure behavior | Follow-up at the baseline |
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

At this revision POSIX release recomputed the padded size from `total_bytes`,
so a narrowed count could leave part of the mapping behind. The standalone
utility relied on callers passing the same size back.

#### Consumers

- The original Sailfish stress fixture covered allocation, resize, return and
  teardown. Its free-list check took and returned a one-byte request.
  The former fallback fixture exhausted a one-block arena, then checked that
  the next request lived on the heap and remained there after growth.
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

`make check` runs six sanitizer-backed stress cases and focused tests for
arena bounds, denied requests, realloc OOM, zeroing and multiple translation
units. On Linux it also checks the exact two-pass writes and injected
random-source failures.
`make check-denial` traps system allocation, resize and free during
pool requests in builds with and without `NDEBUG`. To add timing, pass
`TIME=/usr/bin/time` when that executable is installed.

For the standalone stress test you can also build and run it directly:

    gcc -Wall -Wextra -g -fsanitize=address -fsanitize=undefined -I. sfpool_test.c -o sfpool_test
    ./sfpool_test

Each successful stress case makes 80,000 allocation attempts and 40,000
resize attempts, matching the original stress counts. It runs in batches
that fit the pool and selects only sizes that fit a block. The old workload
relied on fallback for simultaneous allocations and oversized requests, so
equal attempt counts do not make the timings directly comparable.

The most useful local commands are `make sfpool_test`, `make check`,
and `make check-lua`.

`make wasm` builds and runs the successful stress workload and the release
denial fixture under Node when `EMSDK` points to an Emscripten installation.

`make check-lua` runs Lua 5.4.7's upstream `_U` suite, then a controlled OOM
test. The measured suite reached 501,690 concurrent allocations and a largest
request of 16,003,280 bytes. A single fixed-block pool would require over
8 TB of payload. The test adapter preallocates 22 Sailfish size classes
from 8 bytes to 16 MiB, with about 188 MiB of payload in total. All Lua
allocations go through those pools. The adapter retains a block for in-place
shrinks. For growth across classes it
copies the live prefix only after acquiring the new block. On Linux the
suite process sets its own soft memlock limit to zero so the synthetic
workload can use many mapped arenas. The pools in that process are unlocked.
The single-pool fixture catches an oversized request in a protected Lua call.
Both fixtures close Lua, verify every pool block was returned, and tear down
the arenas before reporting success. An explicit `LUA_MEM_TEST=MEM_SYSTEM`
build runs the upstream suite as a host-allocator control.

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
