/* SPDX-FileCopyrightText: 2026 Dyne.org foundation
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include <assert.h>
#include <errno.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/random.h>
#include <sys/wait.h>
#include <unistd.h>

enum random_mode { SYSTEM, INTERRUPTED, UNAVAILABLE, EMPTY, CAPTURE, RELEASE_FAILURE };
static enum random_mode mode;
static unsigned reads, complete_passes, maps, fail_on;
static bool shift_mapping;
static uint8_t *shifted_backing;

static ssize_t capture_random(void *dst, size_t count);
static void capture_unmap(const void *address, size_t length);

static ssize_t test_getrandom(void *dst, size_t count, unsigned flags) {
  assert(flags == GRND_NONBLOCK && count > 0);
  ++reads;
  switch (mode) {
    case SYSTEM:
      return getrandom(dst, count, flags);
    case INTERRUPTED:
      if (reads == 1) {
        errno = EINTR;
        return -1;
      }
      if (reads == 2) count = 3;
      memset(dst, 0x3c, count);
      return (ssize_t)count;
    case UNAVAILABLE:
      errno = ENOSYS;
      return -1;
    case EMPTY:
      return 0;
    case CAPTURE:
      return capture_random(dst, count);
    case RELEASE_FAILURE:
      if (complete_passes == fail_on - 1 && reads == fail_on + 1) {
        errno = EIO;
        return -1;
      }
      if (complete_passes == fail_on - 1) {
        assert(count > 3);
        memset(dst, 0xc3, 3);
        return 3;
      }
      ++complete_passes;
      memset(dst, 0x5a, count);
      return (ssize_t)count;
  }
  abort();
}

static void *test_mmap(void *address, size_t length, int prot, int flags,
                       int fd, off_t offset) {
  ++maps;
  if (shift_mapping) {
    assert(shifted_backing == NULL && length < SIZE_MAX);
    shifted_backing = malloc(length + 1);
    assert(shifted_backing != NULL);
    memset(shifted_backing, 0x28, length + 1);
    return shifted_backing + 1;
  }
  return mmap(address, length, prot, flags, fd, offset);
}

static int test_munmap(void *address, size_t length) {
  assert(mode != RELEASE_FAILURE);
  if (mode == CAPTURE) capture_unmap(address, length);
  if (shifted_backing != NULL) {
    assert(address == shifted_backing + 1);
    free(shifted_backing);
    shifted_backing = NULL;
    return 0;
  }
  return munmap(address, length);
}

static bool deny_protection;
static int test_mprotect(void *base, size_t length, int prot) {
  if (deny_protection) {
    errno = EACCES;
    return -1;
  }
  return mprotect(base, length, prot);
}

#define mprotect test_mprotect
#define getrandom test_getrandom
#define mmap test_mmap
#define munmap test_munmap
#include "sfpool.h"
#undef mprotect
#undef getrandom
#undef mmap
#undef munmap

// Snapshot the entire backing allocation so unexpected writes are visible
// even outside the retired extent.
static struct {
  const sfpool_t *pool;
  uint8_t *head;
  uint32_t free_count;
  uint8_t *raw;
  size_t extent, offset, length, progress;
  unsigned passes, subcall;
  bool platform_release, released;
  uint8_t expected[1024];
} capture;

static void capture_start(const sfpool_t *pool, uint8_t *raw, size_t extent,
                          uint8_t *start, size_t length, bool platform_release) {
  capture.pool = pool;
  capture.head = pool == NULL ? NULL : pool->free_list;
  capture.free_count = pool == NULL ? 0 : pool->free_count;
  capture.raw = raw;
  capture.extent = extent;
  capture.offset = (size_t)(start - raw);
  capture.length = length;
  capture.progress = 0;
  capture.passes = capture.subcall = 0;
  capture.platform_release = platform_release;
  capture.released = false;
  assert(extent <= sizeof(capture.expected));
  assert(capture.offset <= extent && length <= extent - capture.offset);
  memcpy(capture.expected, raw, extent);
  mode = CAPTURE;
  reads = 0;
}

static void capture_check(void) {
  if (capture.pool != NULL) {
    if (capture.passes < 2) {
      assert(capture.pool->free_list == capture.head);
      assert(capture.pool->free_count == capture.free_count);
    } else {
      assert(!capture.pool->data && !capture.pool->free_list && !capture.pool->free_count);
    }
    assert(capture.pool->buffer == capture.raw);
  }
  assert(memcmp(capture.raw, capture.expected, capture.extent) == 0);
}

static ssize_t capture_random(void *dst, size_t count) {
  assert(capture.passes < 2 && !capture.released);
  capture_check();
  size_t offset = capture.offset + capture.progress;
  assert(dst == capture.raw + offset);
  assert(count == capture.length - capture.progress);
  // Each pass makes progress, suffers an interruption, then resumes.
  switch (capture.subcall++) {
    case 0:
      assert(count > 3);
      count = 3;
      break;
    case 1:
      errno = EINTR;
      return -1;
  }
  const int byte = capture.passes == 0 ? 0x3f : 0xb9;
  memset(dst, byte, count);
  memset(capture.expected + offset, byte, count);
  capture.progress += count;
  if (capture.progress == capture.length) {
    ++capture.passes;
    capture.subcall = 0;
    capture.progress = 0;
  }
  return (ssize_t)count;
}

static void capture_unmap(const void *address, size_t length) {
  assert(capture.platform_release && !capture.released && capture.passes == 2);
  assert(address == capture.raw && length == capture.extent);
  capture_check();
  capture.released = true;
}

static void capture_finish(void) {
  assert(capture.passes == 2 && reads == 6);
  assert(capture.released == capture.platform_release);
  mode = SYSTEM;
}

static void check_bytes(const uint8_t *bytes, size_t length, uint8_t value) {
  for (size_t i = 0; i < length; ++i) assert(bytes[i] == value);
}

static void test_block_retirement(void) {
  sfpool_t pool;
  const size_t capacity = 128;
  assert(sfpool_init(&pool, 4, capacity) == 4 * capacity);
  uint8_t *left = sfpool_malloc(&pool, capacity);
  uint8_t *block = sfpool_malloc(&pool, 96);
  uint8_t *right = sfpool_malloc(&pool, capacity);
  assert(left != NULL && block != NULL && right != NULL);
  memset(left, 0x18, capacity);
  memset(block, 0x46, 96);
  memset(right, 0x72, capacity);
  const size_t extent = pool.arena_size + ptr_align;

  capture_start(&pool, pool.buffer, extent, block + 41, 96 - 41, false);
  assert(sfpool_realloc(&pool, block, 41) == block);
  capture_finish();
  check_bytes(block, 41, 0x46);
  capture_start(&pool, pool.buffer, extent, block + 24, 41 - 24, false);
  assert(sfpool_realloc(&pool, block, 24) == block);
  assert(sfpool_realloc(&pool, block, capacity + 1) == NULL);
  assert(sfpool_realloc(&pool, block, 24) == block);
  assert(sfpool_realloc(&pool, block, 96) == block);
  capture_finish();
  check_bytes(block, 24, 0x46);
  check_bytes(block + 24, 96 - 24, 0xb9);
  puts("Shrink retired only the old tail before in-place growth.");

  for (unsigned route = 0; route < 2; ++route) {
    uint8_t *previous_head = pool.free_list;
    capture_start(&pool, pool.buffer, extent, block, capacity, false);
    if (route == 0) sfpool_free(&pool, block);
    else assert(sfpool_realloc(&pool, block, 0) == NULL);
    capture_finish();
    assert(!sfpool_contains(&pool, block));
    assert(pool.free_list == block);
    uint8_t *reused = sfpool_malloc(&pool, capacity);
    assert(reused == block);
    uint8_t *link;
    memcpy(&link, reused, sizeof(link));
    assert(link == previous_head);
    check_bytes(reused + sizeof(link), capacity - sizeof(link), 0xb9);
    puts(route == 0 ? "Free overwrote the full block twice before relink."
                    : "Resize to zero overwrote the full block twice before relink.");
  }
  check_bytes(left, capacity, 0x18);
  check_bytes(right, capacity, 0x72);
  sfpool_teardown(&pool);
}

static void test_backing_retirement(void) {
  sfpool_t pool;
  shift_mapping = true;
  const size_t extent = 192 + 3 * sizeof(uint32_t) + ptr_align;
  assert(sfpool_init(&pool, 3, 64) == 192);
  assert(sfpool_malloc(&pool, 32));
  capture_start(&pool, pool.buffer, extent, pool.buffer, extent, false);
  sfpool_wipe(&pool);
  sfpool_wipe(&pool);
  assert(pool.buffer == shifted_backing + 1 && !pool.data && !pool.free_list);
  check_bytes(pool.buffer, extent, 0xb9);
  capture_finish();
  mode = UNAVAILABLE;
  sfpool_teardown(&pool);
  assert(pool.buffer == NULL && shifted_backing == NULL);
  mode = SYSTEM;
  puts("Wipe covered the whole arena twice and deferred release to teardown.");

  assert(sfpool_init(&pool, 3, 64) == 192);
  uint8_t *block = sfpool_malloc(&pool, 32);
  assert(block != NULL);
  memset(block, 0x32, 32);
  assert(pool.data > pool.buffer);
  assert((size_t)(pool.data - pool.buffer) < ptr_align);
  capture_start(&pool, pool.buffer, extent, pool.buffer, extent, true);
  sfpool_teardown(&pool);
  capture_finish();
  assert(pool.buffer == NULL && shifted_backing == NULL);
  puts("Teardown overwrote the whole arena, including sizes and both alignment gaps.");

  const size_t size = 45;
  uint8_t *raw = sfutil_secalloc(size);
  assert(raw != NULL);
  memset(raw, 0x54, size);
  capture_start(NULL, raw, size + ptr_align, raw, size + ptr_align, true);
  sfutil_secfree(raw, size);
  capture_finish();
  assert(shifted_backing == NULL);
  shift_mapping = false;
  puts("Backing utility overwrote the requested bytes and alignment allowance before release.");
}

static void test_incomplete_provider(void) {
  uint8_t bytes[9] = {0};
  mode = INTERRUPTED;
  reads = 0;
  assert(sfutil_random_fill(bytes, sizeof(bytes)));
  assert(reads == 3);
  for (size_t i = 0; i < sizeof(bytes); ++i) assert(bytes[i] == 0x3c);
  mode = EMPTY;
  reads = 0;
  assert(!sfutil_random_fill(bytes, sizeof(bytes)));
  assert(reads == 1);
  puts("Random source retried EINTR and a short read, and rejected zero progress.");
}

static void test_failed_setup(void) {
  sfpool_t pool;
  mode = UNAVAILABLE;
  maps = 0;
  assert(sfpool_init(&pool, 2, 128) == 0);
  assert(sfpool_malloc(&pool, 1) == NULL);
  assert(sfutil_secalloc(128) == NULL);
  assert(maps == 0);
  sfpool_teardown(&pool);
  mode = SYSTEM;
  puts("Unavailable random source rejected setup before mapping.");
}

enum release_route { BLOCK_FREE, RESIZE_ZERO, SHRINK, WIPE, TEARDOWN, RAW_UTILITY };

static void test_release_failure(unsigned pass, enum release_route route) {
  const char *names[] = {"free", "resize to zero", "shrink", "wipe", "teardown", "backing utility"};
  pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    sfpool_t pool;
    mode = SYSTEM;
    assert(sfpool_init(&pool, 2, 128) == 256);
    void *block = sfpool_malloc(&pool, 128);
    assert(block != NULL);
    fail_on = pass;
    reads = complete_passes = 0;
    mode = RELEASE_FAILURE;
    switch (route) {
      case BLOCK_FREE: sfpool_free(&pool, block); break;
      case RESIZE_ZERO: sfpool_realloc(&pool, block, 0); break;
      case SHRINK: sfpool_realloc(&pool, block, 16); break;
      case WIPE: sfpool_wipe(&pool); break;
      case TEARDOWN: sfpool_teardown(&pool); break;
      case RAW_UTILITY: sfutil_secfree(pool.buffer, pool.arena_size); break;
    }
    _Exit(EXIT_SUCCESS);
  }
  int status;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_FAILURE);
  printf("Incomplete %s pass %u terminated with failure.\n", names[route], pass);
}

static void expect_fault(volatile uint8_t *byte, bool write_byte) {
  pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    // Let the parent check the native fault even under AddressSanitizer.
    struct rlimit no_core = {0, 0};
    assert(setrlimit(RLIMIT_CORE, &no_core) == 0);
    assert(signal(SIGSEGV, SIG_DFL) != SIG_ERR);
    if (write_byte) *byte = 0x23;
    else (void)*byte;
    _Exit(EXIT_SUCCESS);
  }
  int status;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFSIGNALED(status) && WTERMSIG(status) == SIGSEGV);
}

static void test_page_access(void) {
  sfpool_t pool;
  assert(sfpool_init(&pool, 2, 65536) == 131072);
  uint8_t *block = sfpool_malloc(&pool, 65536);
  assert(block);
  block[0] = 0x42;
  uint8_t *last = pool.buffer + pool.arena_size + ptr_align - 1;
  assert(sfpool_lock(&pool));
  expect_fault(block, false);
  expect_fault(last, true);
  assert(sfpool_readonly(&pool) && block[0] == 0x42);
  expect_fault(block, true);
  expect_fault(last, true);

  deny_protection = true;
  assert(!sfpool_unlock(&pool));
  assert(!sfpool_malloc(&pool, 1) && !sfpool_contains(&pool, block));
  sfpool_free(&pool, block);
  assert(!sfpool_realloc(&pool, block, 1));
  deny_protection = false;
  assert(sfpool_unlock(&pool) && sfpool_contains(&pool, block));
  assert(block[0] == 0x42);

  assert(sfpool_lock(&pool));
  pid_t child = fork();
  assert(child >= 0);
  if (child == 0) {
    deny_protection = true;
    sfpool_teardown(&pool);
    _Exit(EXIT_SUCCESS);
  }
  int status;
  assert(waitpid(child, &status, 0) == child);
  assert(WIFEXITED(status) && WEXITSTATUS(status) == EXIT_FAILURE);
  sfpool_teardown(&pool);
  puts("Page protections, failed changes and locked teardown passed.");
}

int main(void) {
  test_page_access();
  test_incomplete_provider();
  test_failed_setup();
  test_block_retirement();
  test_backing_retirement();
  for (enum release_route route = BLOCK_FREE; route <= RAW_UTILITY; ++route) {
    test_release_failure(1, route);
    test_release_failure(2, route);
  }
  return 0;
}
