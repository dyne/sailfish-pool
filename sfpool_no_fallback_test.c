/* SPDX-FileCopyrightText: 2025 Dyne.org foundation
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

static bool deny_heap;

static void check_heap_call(const char *operation) {
  if (deny_heap) {
    fprintf(stderr, "Unexpected system %s during pool request.\n", operation);
    abort();
  }
}

#define malloc(size) (check_heap_call("malloc"), malloc(size))
#define realloc(ptr, size) (check_heap_call("realloc"), realloc(ptr, size))
#define free(ptr) (check_heap_call("free"), free(ptr))
#include <sfpool.h>
#undef malloc
#undef realloc
#undef free

#define CHECK(condition) do { \
  if (!(condition)) { \
    fprintf(stderr, "Sailfish denial check failed at line %d: %s\n", \
            __LINE__, #condition); \
    abort(); \
  } \
} while (0)

int main(void) {
  sfpool_t pool;
  const size_t capacity = 128;
  check_heap_call("setup");
  CHECK(sfpool_init(&pool, 1, capacity) == capacity);
  deny_heap = true;

  CHECK(sfpool_malloc(&pool, 0) == NULL);
  CHECK(sfpool_malloc(&pool, capacity + 1) == NULL);
  uint8_t *block = sfpool_malloc(&pool, capacity);
  CHECK(block != NULL && sfpool_contains(&pool, block));
  memset(block, 0x5a, capacity);
  CHECK(sfpool_malloc(&pool, 1) == NULL);
  CHECK(sfpool_realloc(&pool, NULL, 1) == NULL);
  CHECK(sfpool_realloc(&pool, block, capacity + 1) == NULL);
  CHECK(sfpool_contains(&pool, block) && pool.free_count == 0);
  for (size_t i = 0; i < capacity; ++i) CHECK(block[i] == 0x5a);
  CHECK(sfpool_realloc(&pool, block, 8) == block);
  for (size_t i = 0; i < 8; ++i) CHECK(block[i] == 0x5a);

  uint8_t foreign = 0x42;
  CHECK(sfpool_realloc(&pool, &foreign, 1) == NULL);
  sfpool_free(&pool, &foreign);
  CHECK(foreign == 0x42);
  CHECK(sfpool_realloc(&pool, block, 0) == NULL);
  CHECK(!sfpool_contains(&pool, block) && pool.free_count == 1);
  uint8_t *retry = sfpool_malloc(&pool, capacity);
  CHECK(retry == block && sfpool_contains(&pool, retry));
  sfpool_free(&pool, retry);
  CHECK(pool.free_count == pool.total_blocks);

  deny_heap = false;
  sfpool_teardown(&pool);
#ifdef NDEBUG
  puts("Sailfish release build denied system allocation and release after setup.");
#else
  puts("Sailfish debug build denied system allocation and release after setup.");
#endif
  return 0;
}
