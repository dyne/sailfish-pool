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

#include <sfpool.h>

#include <assert.h>

#ifndef NUM_ALLOCATIONS
#define NUM_ALLOCATIONS 80000
#endif

#ifndef MAX_ALLOCATION_SIZE
#define MAX_ALLOCATION_SIZE 256
#endif

static void test_free_list_relink(sfpool_t *pool) {
  if (pool->total_blocks < 3) return;

  void *first = sfpool_malloc(pool, 1);
  void *second = sfpool_malloc(pool, 1);
  void *reused = NULL;
  void *next = NULL;

  assert(first != NULL);
  assert(second != NULL);
  assert(sfpool_contains(pool, first) == 1);
  assert(sfpool_contains(pool, second) == 1);

  sfpool_free(pool, first);

  reused = sfpool_malloc(pool, 1);
  next = sfpool_malloc(pool, 1);

  assert(reused == first);
  assert(next != NULL);
  assert(sfpool_contains(pool, next) == 1);

  sfpool_free(pool, reused);
  sfpool_free(pool, second);
  sfpool_free(pool, next);
}

static void test_init_validation(void) {
  sfpool_t invalid_pool;
  sfpool_t valid_pool;
  size_t valid_blocksize = sizeof(void*);
  size_t invalid_blocksize = valid_blocksize >> 1;

  assert(sfpool_init(NULL, 4, valid_blocksize) == 0);

  assert(sfpool_init(&invalid_pool, 0, valid_blocksize) == 0);
  assert(invalid_pool.buffer == NULL);
  assert(invalid_pool.data == NULL);
  assert(invalid_pool.total_blocks == 0);
  assert(invalid_pool.block_size == 0);

  assert(sfpool_init(&invalid_pool, 4, 1) == 0);
  assert(sfpool_init(&invalid_pool, 4, 2) == 0);
  if (invalid_blocksize >= 4) {
    assert(sfpool_init(&invalid_pool, 4, invalid_blocksize) == 0);
  }
  assert(invalid_pool.buffer == NULL);

  assert(sfpool_init(&invalid_pool, SIZE_MAX, valid_blocksize) == 0);
  assert(invalid_pool.buffer == NULL);

  assert(sfpool_init(&valid_pool, 4, valid_blocksize) == 4 * valid_blocksize);
  assert(valid_pool.buffer != NULL);
  assert(valid_pool.total_blocks == 4);
  assert(valid_pool.block_size == valid_blocksize);
  sfpool_teardown(&valid_pool);
}

static void check_access_rejected(sfpool_t *pool) {
  assert(!sfpool_lock(pool));
  assert(!sfpool_readonly(pool));
  assert(!sfpool_unlock(pool));
}

#ifndef __EMSCRIPTEN__
static void check_protected(sfpool_t *pool, uint8_t *block, bool readable) {
  assert(sfpool_contains(pool, block) == readable);
  assert(!sfpool_malloc(pool, 1));
  assert(!sfpool_realloc(pool, NULL, 1));
  assert(!sfpool_realloc(pool, block, 8));
  assert(!sfpool_realloc(pool, block, 0));
  sfpool_free(pool, block);
  assert(pool->free_count == 1);
#ifdef _WIN32
  MEMORY_BASIC_INFORMATION info;
  assert(VirtualQuery(block, &info, sizeof(info)) == sizeof(info));
  assert(info.Protect == (readable ? PAGE_READONLY : PAGE_NOACCESS));
#endif
}
#endif

static void test_access(void) {
  sfpool_t pool = {0};
  check_access_rejected(NULL);
  check_access_rejected(&pool);
  assert(sfpool_init(&pool, 2, 32) == 64);
  sfpool_t copy = pool;
  check_access_rejected(&copy);
  uint8_t *block = sfpool_malloc(&pool, 32);
  assert(block);
  memset(block, 0x37, 32);
#ifdef __EMSCRIPTEN__
  check_access_rejected(&pool);
  assert(sfpool_contains(&pool, block));
#else
  assert(sfpool_lock(&pool) && sfpool_lock(&pool));
  check_protected(&pool, block, false);
  assert(sfpool_readonly(&pool) && sfpool_readonly(&pool));
  check_protected(&pool, block, true);
  for (size_t i = 0; i < 32; ++i) assert(block[i] == 0x37);
  assert(sfpool_unlock(&pool) && sfpool_unlock(&pool));
  block[31] = 0x98;
  assert(sfpool_realloc(&pool, block, 32) == block);
  assert(sfpool_readonly(&pool) && sfpool_lock(&pool));
  assert(sfpool_unlock(&pool) && block[31] == 0x98);
  assert(sfpool_lock(&pool));
#endif
  sfpool_wipe(&pool);
  check_access_rejected(&pool);
  sfpool_teardown(&pool);
  check_access_rejected(&pool);
#ifndef __EMSCRIPTEN__
  assert(sfpool_init(&pool, 2, 32) == 64);
  assert(sfpool_readonly(&pool));
  sfpool_teardown(&pool);
  check_access_rejected(&pool);
#endif
}

static void test_wipe(void) {
  sfpool_t pool = {0};
  sfpool_wipe(NULL);
  sfpool_wipe(&pool);
  assert(sfpool_init(&pool, 0, 32) == 0);
  sfpool_wipe(&pool);

  assert(sfpool_init(&pool, 2, 32) == 64);
  uint8_t *block = sfpool_malloc(&pool, 32);
  assert(block != NULL);
  memset(block, 0x37, 32);
  sfpool_t copy = pool;
  sfpool_wipe(&copy);
  sfpool_teardown(&copy);
  assert(!sfpool_contains(&copy, block) && !sfpool_malloc(&copy, 1));
  assert(sfpool_contains(&pool, block));
  for (size_t i = 0; i < 32; ++i) assert(block[i] == 0x37);

  uint8_t *buffer = pool.buffer;
  sfpool_wipe(&pool);
  assert(pool.buffer == buffer && !pool.data && !pool.free_list);
  assert(!sfpool_contains(&pool, block) && !sfpool_malloc(&pool, 1));
  assert(!sfpool_realloc(&pool, block, 8));
  sfpool_free(&pool, block);
  sfpool_wipe(&pool);
  sfpool_teardown(&pool);
  assert(!pool.buffer);
  sfpool_wipe(&pool);
  sfpool_teardown(&pool);
  sfpool_wipe(&copy);
  sfpool_teardown(&copy);
  assert(sfpool_init(&pool, 1, 32) == 32);
  sfpool_teardown(&pool);
  sfpool_wipe(&pool);
}

// Replay the same requests on every platform, independent of libc's rand().
// Two blocks per pool and a third request slot let us test exhaustion.
static void test_pool_trace(void) {
  enum { BLOCKS = 2, BYTES = 32, SLOTS = BLOCKS + 1 };
  static const struct {
    size_t pool, slot, size;  // Empty slot allocates, zero size releases.
  } trace[] = {
    {0, 0, 32}, {1, 0, 17}, {0, 1, 1}, {0, 2, 8},  // Pool 0 full
    {1, 1, 32}, {0, 0, 7}, {1, 0, 33}, {0, 0, 32},  // Shrink, deny, grow
    {0, 1, 0}, {0, 2, 32}, {1, 2, 1}, {1, 1, 0},  // Reuse, pool 1 full
    {1, 2, 9}, {0, 0, 0}, {1, 2, 0}, {0, 2, 0}, {1, 0, 0}
  };
  sfpool_t pools[2];
  uint8_t *live[2][SLOTS] = {0};
  uint8_t expected[2][SLOTS][BYTES];
  size_t lengths[2][SLOTS] = {0};
  size_t available[2] = {BLOCKS, BLOCKS};

  for (size_t p = 0; p < 2; ++p) {
    size_t bytes = sfpool_init(&pools[p], BLOCKS, BYTES);
    assert(bytes == BLOCKS * BYTES);
  }
  for (size_t step = 0; step < sizeof(trace) / sizeof(trace[0]); ++step) {
    size_t p = trace[step].pool, s = trace[step].slot, size = trace[step].size;
    uint8_t *old = live[p][s];
    assert(old || size);
    uint8_t *block = sfpool_realloc(&pools[p], old, size);
    if (size == 0) {
      assert(!block);
      ++available[p];
      live[p][s] = NULL;
      lengths[p][s] = 0;
    } else if (size > BYTES || (!old && !available[p])) {
      assert(!block);
    } else {
      assert(block && (!old || block == old));
      assert((uintptr_t)block % sizeof(void *) == 0);
      if (!old) --available[p];
      // Only write new bytes so we can detect damage to the retained prefix.
      for (size_t i = lengths[p][s]; i < size; ++i) {
        expected[p][s][i] = (uint8_t)(step + i + 1);
        block[i] = expected[p][s][i];
      }
      live[p][s] = block;
      lengths[p][s] = size;
    }

    for (size_t owner = 0; owner < 2; ++owner) {
      assert(pools[owner].free_count == available[owner]);
      for (size_t slot = 0; slot < SLOTS; ++slot) {
        uint8_t *ptr = live[owner][slot];
        if (!ptr) continue;
        assert(sfpool_contains(&pools[owner], ptr));
        assert(!sfpool_contains(&pools[1 - owner], ptr));
        assert(memcmp(ptr, expected[owner][slot], lengths[owner][slot]) == 0);
      }
    }
  }
  for (size_t p = 0; p < 2; ++p) {
    assert(available[p] == BLOCKS);
    sfpool_teardown(&pools[p]);
  }
}

int main(int argc, char **argv) {
  sfpool_t pool;
  srand(1);
  fprintf(stderr,"Size of sfpool_t: %zu\n",sizeof(sfpool_t));
  int blocknum = (argc > 1) ? atoi(argv[1]) : 0;
  if(!blocknum) blocknum = 1024;
  int blocksize = (argc > 2) ? atoi(argv[2]) : 0;
  if(!blocksize) blocksize = 256;

  test_init_validation();
  test_access();
  test_wipe();
  test_pool_trace();
  if (sfpool_init(&pool, blocknum, blocksize) == 0) {
    fprintf(stderr, "Sailfish Pool initialization failed (%d blocks of %d bytes).\n",
            blocknum, blocksize);
    return EXIT_FAILURE;
  }
  test_free_list_relink(&pool);

  void *pointers[NUM_ALLOCATIONS];

#if defined(__x86_64__) || defined(_M_X64) || defined(__ppc64__) || defined(__LP64__)
  fprintf(stdout,"Running in a 64-bit environment\n");
#else
  fprintf(stdout,"Running in a 32-bit environment\n");
#endif
  size_t max_size = pool.block_size < MAX_ALLOCATION_SIZE
                    ? pool.block_size : MAX_ALLOCATION_SIZE;
  size_t resize_attempts = 0;
  for (size_t completed = 0; completed < NUM_ALLOCATIONS;) {
    size_t batch = NUM_ALLOCATIONS - completed;
    if (batch > pool.total_blocks) batch = pool.total_blocks;
    for (size_t i = 0; i < batch; ++i) {
      size_t size = rand() % max_size + 1;
      uint8_t *block = sfpool_malloc(&pool, size);
      assert(block != NULL && sfpool_contains(&pool, block));
      block[0] = (uint8_t)(completed + i);
      pointers[i] = block;
    }
    for (size_t i = completed % 2; i < batch; i += 2) {
      sfpool_free(&pool, pointers[i]);
    }
    for (size_t i = 1 - completed % 2; i < batch; i += 2) {
      size_t new_size = rand() % max_size + 1;
      uint8_t *block = sfpool_realloc(&pool, pointers[i], new_size);
      ++resize_attempts;
      assert(block == pointers[i] && block[0] == (uint8_t)(completed + i));
      sfpool_free(&pool, block);
    }
    assert(pool.free_count == pool.total_blocks);
    completed += batch;
  }
  sfpool_status(&pool);
  sfpool_teardown(&pool);
  printf("Stress workload: %u allocation attempts, %zu resize attempts.\n",
         (unsigned)NUM_ALLOCATIONS, resize_attempts);
  fprintf(stdout,"Sailfish Pool test passed successfully.\n");
  return 0;
}
