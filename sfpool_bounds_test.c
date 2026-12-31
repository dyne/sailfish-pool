/* SPDX-FileCopyrightText: 2025 Dyne.org foundation
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
#include <sys/mman.h>

enum { REAL_MAP, FAIL_MAP, WRAP_ADDRESS, UNALIGNED_MAP };
static int map_mode;
static size_t map_size, unmap_size;
static uintptr_t map_address, unmap_address;
static unsigned map_calls, unmap_calls;
static int unmap_result;

static void *test_mmap(void *address, size_t size, int prot, int flags,
                       int fd, off_t offset) {
  ++map_calls;
  map_size = size;
  void *result;
  switch (map_mode) {
    case FAIL_MAP: result = MAP_FAILED; break;
    case WRAP_ADDRESS: result = (void *)(UINTPTR_MAX - 1); break;
    case UNALIGNED_MAP: {
      assert(size < SIZE_MAX);
      uint8_t *backing = malloc(size + 1);
      assert(backing != NULL);
      result = backing + 1;
      break;
    }
    default: result = mmap(address, size, prot, flags, fd, offset);
  }
  map_address = (uintptr_t)result;
  return result;
}

static int test_munmap(void *address, size_t size) {
  ++unmap_calls;
  unmap_address = (uintptr_t)address;
  unmap_size = size;
  if (map_mode == UNALIGNED_MAP) {
    assert(unmap_address == map_address && unmap_size == map_size);
    free((uint8_t *)address - 1);
  }
  unmap_result = map_mode == REAL_MAP ? munmap(address, size) : 0;
  return unmap_result;
}

#define mmap test_mmap
#define munmap test_munmap
#endif

#include <sfpool.h>

static void test_geometry(void) {
  sfpool_t pool;
  size_t block_size = sizeof(void *);
  unsigned unused = 0;
  assert(sfpool_init(NULL, 4, block_size) == 0);
  assert(sfpool_init(&pool, 0, block_size) == 0);
  assert(sfpool_init(&pool, 1, block_size / 2) == 0);
  assert(sfpool_init(&pool, 1, block_size * 3) == 0);
  assert(sfpool_init(&pool, SIZE_MAX, block_size) == 0);
  assert(sfpool_init(&pool, UINT32_MAX / block_size + 1u, block_size) == 0);
#if SIZE_MAX == UINT32_MAX
  assert(sfpool_init(&pool, UINT32_MAX / block_size, block_size) == 0);
#endif
  assert(sfutil_secalloc(SIZE_MAX - ptr_align + 1u) == NULL);
  assert(sfutil_memalign((void *)UINTPTR_MAX) == NULL);
  assert(pool.buffer == NULL && pool.data == NULL && pool.arena_size == 0);
  assert(sfpool_malloc(&pool, 1) == NULL);
  assert(sfpool_realloc(&pool, NULL, 1) == NULL);
  assert(!sfpool_contains(&pool, &unused));
  sfpool_free(&pool, &unused);
  sfpool_teardown(&pool);
  sfpool_teardown(&pool);
  sfpool_teardown(NULL);
  puts("geometry and inactive pool passed");
}

static void test_ownership(void) {
  enum { BLOCKS = 10, SIZE = 32 };
  sfpool_t pool, other;
  unsigned foreign = 123;
  uint8_t *blocks[BLOCKS];
  assert(sfpool_init(&pool, BLOCKS, SIZE) == BLOCKS * SIZE);
  assert(sfpool_init(&other, 1, SIZE) == SIZE);
  void *other_block = sfpool_malloc(&other, SIZE);
  assert(other_block != NULL);

  assert(sfpool_malloc(&pool, 0) == NULL);
  assert(sfpool_realloc(&pool, NULL, 0) == NULL);
  sfpool_free(&pool, NULL);
  assert(pool.free_count == BLOCKS);
  assert(!sfpool_contains(&pool, pool.data));
  for (size_t i = 0; i < BLOCKS; ++i) {
    blocks[i] = sfpool_malloc(&pool, SIZE);
    assert(blocks[i] == pool.data + i * SIZE);
    assert((uintptr_t)blocks[i] % _Alignof(void *) == 0);
    assert(sfpool_contains(&pool, blocks[i]));
    memset(blocks[i], 0xa5, SIZE);
  }
  assert(pool.free_count == 0 && pool.free_list == NULL);
  assert(sfpool_malloc(&pool, 1) == NULL);

  void *rejected[] = {&foreign, other_block, blocks[8] + 1,
                      pool.data + pool.total_bytes};
  for (size_t i = 0; i < sizeof(rejected) / sizeof(*rejected); ++i) {
    assert(!sfpool_contains(&pool, rejected[i]));
    sfpool_free(&pool, rejected[i]);
    assert(sfpool_realloc(&pool, rejected[i], SIZE) == NULL);
    assert(sfpool_realloc(&pool, rejected[i], 0) == NULL);
  }
  assert(sfpool_realloc(&pool, blocks[8], SIZE + 1) == NULL);
  for (size_t i = 0; i < SIZE; ++i) assert(blocks[8][i] == 0xa5);
  assert(sfpool_realloc(&pool, blocks[8], 1) == blocks[8]);
  assert(foreign == 123 && sfpool_contains(&other, other_block));
  assert(blocks[8][0] == 0xa5);
  assert(pool.free_count == 0 && pool.free_list == NULL);

  assert(sfpool_realloc(&pool, blocks[8], 0) == NULL);
  assert(!sfpool_contains(&pool, blocks[8]));
  assert(sfpool_contains(&pool, blocks[9]));
  assert(sfpool_realloc(&pool, blocks[8], SIZE) == NULL);
  sfpool_free(&pool, blocks[8]);
  assert(pool.free_count == 1 && pool.free_list == blocks[8]);
  void *replacement = sfpool_realloc(&pool, NULL, SIZE);
  assert(replacement == blocks[8]);
  blocks[8] = replacement;
  assert(sfpool_malloc(&pool, 1) == NULL);
  for (size_t i = 0; i < BLOCKS; ++i) sfpool_free(&pool, blocks[i]);
  assert(pool.free_count == BLOCKS);

#ifdef PROFILING
  pool.miss_total = UINT32_MAX - 1;
  assert(sfpool_malloc(&pool, SIZE_MAX) == NULL);
  assert(sfpool_malloc(&pool, SIZE + 1) == NULL);
  assert(pool.miss_total == UINT32_MAX);
  assert(pool.miss_bytes == SIZE_MAX && pool.alloc_total == SIZE_MAX);
#endif

  sfpool_free(&other, other_block);
  sfpool_teardown(&other);
  sfpool_teardown(&pool);
  assert(pool.buffer == NULL && pool.data == NULL && pool.free_list == NULL);
  assert(pool.total_blocks == 0 && pool.free_count == 0);
  sfpool_teardown(&pool);
  puts("live block ownership and exhaustion passed");
}

#if defined(__linux__) && !defined(__EMSCRIPTEN__)
static void test_release_extent(void) {
  sfpool_t pool;
  const size_t block_size = sizeof(void *);
  const size_t payload_size = 9 * block_size;
  const size_t extent = payload_size + 9 * sizeof(uint32_t) + ptr_align;
  map_calls = unmap_calls = 0;
  map_mode = FAIL_MAP;
  assert(sfpool_init(&pool, 9, block_size) == 0);
  assert(map_calls == 1 && map_size == extent && unmap_calls == 0);
  sfpool_teardown(&pool);
  assert(unmap_calls == 0);

  map_mode = WRAP_ADDRESS;
  assert(sfpool_init(&pool, 9, block_size) == 0);
  assert(pool.buffer == NULL && pool.data == NULL);
  assert(map_calls == 2 && unmap_calls == 1);
  assert(unmap_address == map_address && unmap_size == extent);
  sfpool_teardown(&pool);
  assert(unmap_calls == 1);

  map_mode = UNALIGNED_MAP;
  assert(sfpool_init(&pool, 9, block_size) == payload_size);
  assert((uintptr_t)pool.buffer == map_address && pool.data != pool.buffer);
  for (size_t i = 0; i < 9; ++i) {
    void *block = sfpool_malloc(&pool, block_size);
    assert(block != NULL && (uintptr_t)block % _Alignof(void *) == 0);
  }
  assert(sfpool_malloc(&pool, block_size) == NULL);
  sfpool_teardown(&pool);
  sfpool_teardown(&pool);
  assert(map_calls == 3 && unmap_calls == 2);
  assert(unmap_address == map_address && unmap_size == extent);

  map_mode = REAL_MAP;
  assert(sfpool_init(&pool, 9, block_size) == payload_size);
  assert(map_size == extent);
  sfpool_teardown(&pool);
  assert(map_calls == 4 && unmap_calls == 3 && unmap_result == 0);
  assert(unmap_address == map_address && unmap_size == extent);
  puts("partial init and exact release extent passed");
}
#endif

int main(void) {
  printf("pointer bits: %zu, pool struct bytes: %zu\n",
         8 * sizeof(void *), sizeof(sfpool_t));
  test_geometry();
  test_ownership();
#if defined(__linux__) && !defined(__EMSCRIPTEN__)
  test_release_extent();
#endif
  return 0;
}
