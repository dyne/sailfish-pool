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

#ifndef __SFPOOL_H__
#define __SFPOOL_H__

// This header carries both declarations and implementation.
// All functions use internal linkage, so it is safe to include it
// from multiple translation units in the same program.

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#elif defined(_WIN32)
#include <windows.h>
#else // lucky shot on POSIX
// defined(__unix__) || defined(__linux__) || defined(__APPLE__) ||  defined(__DragonFly__) || defined(__FreeBSD__) || defined(__NetBSD__) || defined(__OpenBSD__)
#include <unistd.h> // for geteuid to switch protected memory map
#include <sys/resource.h>
#include <sys/mman.h>
#endif

// Configuration
#define SECURE_ZERO // Enable secure zeroing
#define PROFILING // Profile most used sizes allocated

#if defined(__x86_64__) || defined(_M_X64) || defined(__ppc64__) || defined(__LP64__)
#define ptr_t uint64_t
#define ptr_align 8
#define struct_align 16
#else
#define ptr_t uint32_t
#define ptr_align 4
#define struct_align 8
#endif

// Memory pool structure
typedef struct __attribute__((aligned(struct_align))) sfpool_t {
  uint8_t *buffer; // raw
  uint8_t *data; // aligned
  uint8_t *free_list;
  uint32_t free_count;
  uint32_t total_blocks;
  uint32_t total_bytes;
  uint32_t block_size;
  size_t arena_size;
#ifdef PROFILING
  uint32_t *hits;
  uint32_t hits_total;
  size_t   hits_bytes;
  uint32_t miss_total;
  size_t   miss_bytes;
  size_t   alloc_total;
#endif
} sfpool_t;


#if !defined(__MUSL__)
static_assert(sizeof(ptr_t) == sizeof(void*), "Unknown memory pointer size detected");
#endif
static inline size_t sfpool_live_index(const sfpool_t *pool, const void *ptr) {
  if (pool == NULL || pool->data == NULL || ptr == NULL) return SIZE_MAX;
  uintptr_t addr = (uintptr_t)ptr;
  uintptr_t base = (uintptr_t)pool->data;
  if (addr < base) return SIZE_MAX;
  uintptr_t offset = addr - base;
  if (offset >= pool->total_bytes || offset % pool->block_size != 0)
    return SIZE_MAX;
  size_t index = offset / pool->block_size;
  const uint8_t *live = pool->data + pool->total_bytes;
  return (live[index / 8] & (1u << (index % 8))) ? index : SIZE_MAX;
}

#ifdef PROFILING
static inline void sfpool_record_request(sfpool_t *pool, size_t size, bool hit) {
  uint32_t *calls = hit ? &pool->hits_total : &pool->miss_total;
  size_t *bytes = hit ? &pool->hits_bytes : &pool->miss_bytes;
  if (*calls < UINT32_MAX) ++*calls;
  *bytes += size > SIZE_MAX - *bytes ? SIZE_MAX - *bytes : size;
  pool->alloc_total += size > SIZE_MAX - pool->alloc_total
                       ? SIZE_MAX - pool->alloc_total : size;
}
#endif

/**
 * @defgroup sfutil Internal Utilities
 * @{
 */

/**
 * @brief Zeroes out a block of memory.
 *
 * This function sets every byte in a block of memory to zero.
 *
 * @param ptr Pointer to the memory block to zero out.
 * @param size Size of the memory block in bytes.
 */
static inline void sfutil_zero(void *ptr, uint32_t size) {
  volatile uint8_t *p = (volatile uint8_t*)ptr;
  while (size--) *p++ = 0;
}

/**
 * @brief Rounds a pointer up to the next aligned address.
 *
 * @param ptr Pointer to align.
 * @return Aligned pointer, or NULL if the address would wrap.
 */
static inline void *sfutil_memalign(const void* ptr) {
    uintptr_t mask = ptr_align - 1;
    uintptr_t address = (uintptr_t)ptr;
    if (address > UINTPTR_MAX - mask) return NULL;
    return (void *)((address + mask) & ~mask);
}

/**
 * @brief Allocates memory securely.
 *
 * This function allocates memory securely, ensuring it is aligned and locked (if supported by the platform).
 *
 * @param size Size of the memory block to allocate.
 * @return Pointer to the allocated memory block, or NULL on failure.
 */
static inline void *sfutil_secalloc(size_t size) {
	if (size > SIZE_MAX - ptr_align) return NULL;
	size_t alloc_size = size + ptr_align;
	void *res = NULL;
#if defined(__EMSCRIPTEN__)
	res = (uint8_t *)malloc(alloc_size);
#elif defined(_WIN32)
	res = VirtualAlloc(NULL, alloc_size,
					   MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
#elif defined(__APPLE__)
	int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
	res = mmap(NULL, alloc_size, PROT_READ | PROT_WRITE, flags, -1, 0);
	if (res == MAP_FAILED) return NULL;
	mlock(res, alloc_size);
#else // assume POSIX
	int flags = MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE;
	struct rlimit rl;
	if (getrlimit(RLIMIT_MEMLOCK, &rl) == 0)
		if(alloc_size<=rl.rlim_cur) flags |= MAP_LOCKED;
	res = mmap(NULL, alloc_size, PROT_READ | PROT_WRITE, flags, -1, 0);
	if (res == MAP_FAILED) return NULL;
#endif
	return res;
}

/**
 * @brief Frees memory allocated securely.
 *
 * This function frees memory that was allocated using `sfutil_secalloc`.
 *
 * @param ptr Pointer to the memory block to free.
 * @param size Size of the memory block in bytes.
 */
static inline void sfutil_secfree(void *ptr, size_t size) {
	if (ptr == NULL || size > SIZE_MAX - ptr_align) return;
#if defined(__EMSCRIPTEN__)
	free(ptr);
#elif defined(_WIN32)
	VirtualFree(ptr, 0, MEM_RELEASE);
#else // Posix
	munmap(ptr, size + ptr_align);
#endif
}

/** @} */ // End of sfutil group


/**
 * @defgroup sfpool High-Level API
 * @{
 */

/**
 * @brief Initializes a memory pool.
 *
 * This function initializes a memory pool with a specified number of blocks and block size.
 * The block size must be a power of two.
 * Tear down a live pool before initializing it again.
 *
 * @param pool Pointer to the memory pool structure to initialize.
 * @param nmemb Number of blocks in the pool.
 * @param blocksize Size of each block in bytes.
 * @return Total size of the memory pool in bytes, or 0 on failure.
 */
static inline size_t sfpool_init(sfpool_t *pool, size_t nmemb, size_t blocksize) {
  if (pool == NULL) return 0;
  memset(pool, 0, sizeof(sfpool_t));
  if (nmemb == 0) return 0;
  if (blocksize < sizeof(void*)) return 0;
  if((blocksize & (blocksize - 1)) != 0) return 0;
  if (nmemb > SIZE_MAX / blocksize || nmemb > UINT32_MAX / blocksize)
    return 0;
  size_t totalsize = nmemb * blocksize;
  // Keep the live bits outside the blocks in the same backing allocation.
  size_t live_bytes = (nmemb - 1) / 8 + 1;
  if (live_bytes > SIZE_MAX - totalsize) return 0;
  size_t arena_size = totalsize + live_bytes;
  uint8_t *buffer = sfutil_secalloc(arena_size);
  if (buffer == NULL) return 0;
  uint8_t *data = sfutil_memalign(buffer);
  if (data == NULL) {
    sfutil_secfree(buffer, arena_size);
    return 0;
  }
  memset(data + totalsize, 0, live_bytes);
  pool->buffer = buffer;
  pool->data = data;
  pool->arena_size = arena_size;
  pool->total_bytes  = totalsize;
  pool->total_blocks = nmemb;
  pool->block_size   = blocksize;
  // Initialize the embedded free list
  pool->free_list = pool->data;
  for (size_t i = 0; i < nmemb - 1; ++i) {
    uint8_t *block = data + i * blocksize;
    *(uint8_t **)block = block + blocksize;
  }
  pool->free_count = pool->total_blocks;
  *(uint8_t **)
    (pool->data + (pool->total_blocks - 1) * blocksize) = NULL;
  return totalsize;
}


/**
 * @brief Tears down a memory pool.
 *
 * Passing NULL or a pool that was torn down or failed initialization is safe.
 *
 * @param pool Pointer to the memory pool structure to tear down.
 */
static inline void sfpool_teardown(sfpool_t *restrict pool) {
  if (pool == NULL) return;
  sfutil_secfree(pool->buffer, pool->arena_size);
  memset(pool, 0, sizeof(*pool));
}

/**
 * @brief Allocates memory from the pool.
 *
 * Returns NULL for a zero or oversized request, or when all blocks are in use.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param size Size of the memory block to allocate.
 * @return Pointer to the allocated memory block, or NULL on failure.
 */
static inline void *sfpool_malloc(void *restrict opaque, const size_t size) {
  sfpool_t *pool = (sfpool_t*)opaque;
  if (pool == NULL || pool->data == NULL || size == 0) return NULL;
  if (size > pool->block_size || pool->free_list == NULL) {
#ifdef PROFILING
    sfpool_record_request(pool, size, false);
#endif
    return NULL;
  }
  uint8_t *block = pool->free_list;
  pool->free_list = *(uint8_t **)block;
  --pool->free_count;
  size_t index = ((uintptr_t)block - (uintptr_t)pool->data) / pool->block_size;
  uint8_t *live = pool->data + pool->total_bytes;
  live[index / 8] |= 1u << (index % 8);
#ifdef PROFILING
  sfpool_record_request(pool, size, true);
#endif
  return block;
}


/**
 * @brief Frees memory allocated from the pool.
 *
 * Only the exact address of a live block in this pool is accepted.
 * Passing NULL has no effect.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param ptr Pointer to the memory block to free.
 */
static inline void sfpool_free(void *restrict opaque, void *ptr) {
  sfpool_t *pool = (sfpool_t*)opaque;
  size_t index = sfpool_live_index(pool, ptr);
  if (index == SIZE_MAX) return;
#ifdef SECURE_ZERO
  // Overwrite the block before returning it to the free list.
  sfutil_zero(ptr, pool->block_size);
#endif
  uint8_t *live = pool->data + pool->total_bytes;
  live[index / 8] &= ~(1u << (index % 8));
  *(uint8_t **)ptr = pool->free_list;
  pool->free_list = ptr;
  ++pool->free_count;
}


/**
 * @brief Reallocates memory from the pool.
 *
 * Passing NULL as the old pointer is equivalent to sfpool_malloc. A zero
 * size releases a live block and returns NULL. Resizing within the block's
 * capacity keeps the same address. If growth exceeds the block size, the
 * allocation and its bytes are retained and NULL is returned.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param ptr Pointer to the memory block to reallocate.
 * @param size New size of the memory block.
 * @return Pointer to the reallocated memory block, or NULL on failure.
 */
static inline void *sfpool_realloc(void *restrict opaque, void *ptr, const size_t size) {
  sfpool_t *pool = (sfpool_t*)opaque;
  if (ptr == NULL) {
    return sfpool_malloc(pool, size);
  }
  if (size == 0) {
    sfpool_free(pool, ptr);
    return NULL;
  }
  if (sfpool_live_index(pool, ptr) == SIZE_MAX) return NULL;
  bool fits = size <= pool->block_size;
#ifdef PROFILING
  sfpool_record_request(pool, size, fits);
#endif
  return fits ? ptr : NULL;
}

/**
 * @brief Checks if a pointer is the start of a live block in this pool.
 *
 * A raw pointer carries no allocation generation. If an address is reused,
 * the caller must discard all pointers from the former allocation.
 *
 * @param opaque Pointer to the memory pool structure.
 * @param ptr Pointer to check.
 * @return 1 if the pointer is the start of a live block, 0 otherwise.
 */
static inline int sfpool_contains(void *restrict opaque, const void *ptr) {
  return sfpool_live_index(opaque, ptr) != SIZE_MAX;
}


/**
 * @brief Prints the status of the memory pool.
 *
 * This function prints the current status of the memory pool, including the number of blocks,
 * block size, and profiling information (if enabled).
 *
 * @param p Pointer to the memory pool structure.
 */
static inline void sfpool_status(sfpool_t *restrict p) {
  fprintf(stderr,"\n🌊 sfpool: %u blocks %u B each\n",
          p->total_blocks, p->block_size);
#ifdef PROFILING
  fprintf(stderr,"🌊 Total:  %zu K\n",
          p->alloc_total/1024);
  fprintf(stderr,"🌊 Misses: %zu K (%u calls)\n",p->miss_bytes/1024,p->miss_total);
  fprintf(stderr,"🌊 Hits:   %zu K (%u calls)\n",p->hits_bytes/1024,p->hits_total);
#endif
}

/** @} */ // End of sfpool group

#endif
