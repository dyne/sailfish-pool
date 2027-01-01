# Working on Sailfish Pool

[README.md](README.md) describes the caller contract. Check [GNUmakefile](GNUmakefile)
for the relevant test, then read [sfpool.h](sfpool.h). Keep the implementation
header-only with internal linkage. Preserve the public API and Doxygen comments.

## Allocator invariants

- One pool owns one arena. Keep the pool at its original address and
  serialize access. Check size arithmetic for the payload, live sizes and
  alignment before narrowing or allocating.
- Access modes cover every block and thread. Keep control state outside
  the protected pages. Require write access for allocator changes and
  restore it before wiping. WebAssembly has no page protection.
- Each request takes one block. Zero, oversize and exhausted requests return
  `NULL` without heap fallback. Only a live block's start address belongs to
  the pool. Failed growth preserves the original pointer and contents.
- Shrink wipes the removed bytes. Free wipes the whole block. Wipe retires
  the pool without releasing its buffer. Teardown wipes and releases it.
  Finish both random passes before updating the live size, linking a free
  block or releasing storage. Keep failure injection in tests.
- Review allocation and release together on POSIX, Windows and Emscripten.
  Keep profiling accurate. A successful allocation does not prove page locking.

## Test the change

| Area | Command and scope |
| --- | --- |
| Bounds and linkage | `make check-bounds` checks block ownership and multiple translation units. |
| Heap fallback | `make check-denial` runs with and without `NDEBUG`. |
| Allocator | `make check` includes both targets, access modes, six stress cases, failed growth, zeroing and Linux fault tests. |
| Lua | `make check-lua` downloads Lua 5.4.7. Check the upstream suite, allocation failure and cleanup after `lua_close`. |
| WebAssembly | `make wasm` needs Emscripten and Node.js. |
| Documentation | `doxygen Doxyfile` builds `docs/index.html`. Compile the README example and check that both API pages list all public functions. |

Use a clean build when switching compilers or flags. Update tests and the
README together when behavior changes. Keep `EXTRACT_STATIC = YES` so Doxygen
can see the header functions. The [Pages workflow](.github/workflows/doxygen-gh-pages.yml)
publishes generated files. Keep them out of source commits.

See [BASELINE.md](BASELINE.md) for historical behavior and release costs.
