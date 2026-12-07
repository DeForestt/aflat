#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

/*
 * AFlat's public allocator ABI is backed by libc allocations.
 *
 * By default the allocator runs a lock-free hot path: every block carries
 * its magic and size in an inline header, so af_free/af_realloc/blockSize
 * validate and size a block by reading that header directly. No global
 * lock is taken and no registry is maintained, which keeps concurrent
 * allocation from serializing every thread in the process on one mutex.
 * The counters are C11 atomics. As with the registry allocator, null,
 * duplicate, and interior-pointer frees are tolerated: a pointer whose
 * header does not carry the magic is ignored.
 *
 * Setting the environment variable AF_ALLOCATOR_REGISTRY to a nonzero
 * value selects the original registry mode: every live block is tracked
 * in a hash table plus an active list under a global mutex, and
 * inspectHeap can enumerate each block. That mode exists for leak
 * debugging; it costs a lock acquisition and list surgery per operation.
 */

#define AF_ALLOCATOR_INITIAL_BUCKETS 1024u
#define AF_ALLOCATOR_MAGIC UINT64_C(0x41464c41544d454d)

typedef union af_allocation_header af_allocation_header;

union af_allocation_header {
  max_align_t alignment;
  struct {
    uint64_t magic;
    size_t size;
    af_allocation_header *hash_next;
    af_allocation_header *active_previous;
    af_allocation_header *active_next;
  } fields;
};

/* Shared by both modes; always maintained with atomic operations. */
static _Atomic int af_live_block_count;
static _Atomic long af_live_byte_count;
static _Atomic long af_allocation_count;

/* Registry-mode state (unused on the default hot path). */
static pthread_mutex_t af_registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static af_allocation_header **af_registry_buckets;
static size_t af_registry_bucket_count;
static af_allocation_header *af_active_head;

/* Mode selection: read the environment exactly once per process. */
static int af_registry_mode = -1;
static pthread_once_t af_mode_once = PTHREAD_ONCE_INIT;

static void af_read_mode(void) {
  const char *value = getenv("AF_ALLOCATOR_REGISTRY");
  af_registry_mode =
      (value != NULL && value[0] != '\0' &&
       !(value[0] == '0' && value[1] == '\0'))
          ? 1
          : 0;
}

static int af_use_registry(void) {
  pthread_once(&af_mode_once, af_read_mode);
  return af_registry_mode;
}

static void *af_header_payload(af_allocation_header *header) {
  return (void *)(header + 1);
}

static af_allocation_header *af_payload_header(const void *pointer) {
  return ((af_allocation_header *)pointer) - 1;
}

static size_t af_pointer_hash(const void *pointer, size_t bucket_count) {
  uintptr_t value = (uintptr_t)pointer;
  value >>= 4;
  value ^= value >> 33;
  value *= UINT64_C(0xff51afd7ed558ccd);
  value ^= value >> 33;
  return (size_t)value & (bucket_count - 1);
}

static int af_registry_initialize(void) {
  if (af_registry_buckets != NULL)
    return 1;

  af_registry_buckets =
      calloc(AF_ALLOCATOR_INITIAL_BUCKETS, sizeof(*af_registry_buckets));
  if (af_registry_buckets == NULL)
    return 0;
  af_registry_bucket_count = AF_ALLOCATOR_INITIAL_BUCKETS;
  return 1;
}

static af_allocation_header *
af_registry_find(const void *pointer, size_t *bucket_index) {
  if (af_registry_buckets == NULL || pointer == NULL)
    return NULL;

  const size_t index =
      af_pointer_hash(pointer, af_registry_bucket_count);
  if (bucket_index != NULL)
    *bucket_index = index;

  af_allocation_header *current = af_registry_buckets[index];
  while (current != NULL) {
    if (af_header_payload(current) == pointer)
      return current;
    current = current->fields.hash_next;
  }
  return NULL;
}

static void af_registry_rehash(size_t new_bucket_count) {
  af_allocation_header **replacement =
      calloc(new_bucket_count, sizeof(*replacement));
  if (replacement == NULL)
    return;

  af_allocation_header *current = af_active_head;
  while (current != NULL) {
    const size_t index =
        af_pointer_hash(af_header_payload(current), new_bucket_count);
    current->fields.hash_next = replacement[index];
    replacement[index] = current;
    current = current->fields.active_next;
  }

  free(af_registry_buckets);
  af_registry_buckets = replacement;
  af_registry_bucket_count = new_bucket_count;
}

static int af_registry_insert(af_allocation_header *header) {
  if (!af_registry_initialize())
    return 0;

  if ((size_t)(atomic_load(&af_live_block_count) + 1) >
      (af_registry_bucket_count * 3) / 4)
    af_registry_rehash(af_registry_bucket_count * 2);

  const size_t index =
      af_pointer_hash(af_header_payload(header), af_registry_bucket_count);
  header->fields.hash_next = af_registry_buckets[index];
  af_registry_buckets[index] = header;

  header->fields.active_previous = NULL;
  header->fields.active_next = af_active_head;
  if (af_active_head != NULL)
    af_active_head->fields.active_previous = header;
  af_active_head = header;
  return 1;
}

static void af_registry_remove(af_allocation_header *header,
                               size_t bucket_index) {
  af_allocation_header **link = &af_registry_buckets[bucket_index];
  while (*link != NULL && *link != header)
    link = &(*link)->fields.hash_next;
  if (*link == header)
    *link = header->fields.hash_next;

  if (header->fields.active_previous != NULL)
    header->fields.active_previous->fields.active_next =
        header->fields.active_next;
  else
    af_active_head = header->fields.active_next;

  if (header->fields.active_next != NULL)
    header->fields.active_next->fields.active_previous =
        header->fields.active_previous;
}

void *af_malloc(size_t size) {
  const size_t requested = size;
  if (requested > SIZE_MAX - sizeof(af_allocation_header))
    return NULL;

  const size_t payload_size = requested == 0 ? 1 : requested;
  af_allocation_header *header =
      malloc(sizeof(*header) + payload_size);
  if (header == NULL)
    return NULL;

  header->fields.magic = AF_ALLOCATOR_MAGIC;
  header->fields.size = requested;

  if (af_use_registry()) {
    pthread_mutex_lock(&af_registry_mutex);
    if (!af_registry_insert(header)) {
      pthread_mutex_unlock(&af_registry_mutex);
      free(header);
      return NULL;
    }
    pthread_mutex_unlock(&af_registry_mutex);
  }

  atomic_fetch_add(&af_live_block_count, 1);
  atomic_fetch_add(&af_live_byte_count, (long)requested);
  atomic_fetch_add(&af_allocation_count, 1);

  return af_header_payload(header);
}

int af_free(void *pointer) {
  if (pointer == NULL)
    return 0;

  if (af_use_registry()) {
    pthread_mutex_lock(&af_registry_mutex);
    size_t bucket_index = 0;
    af_allocation_header *header =
        af_registry_find(pointer, &bucket_index);
    if (header == NULL || header->fields.magic != AF_ALLOCATOR_MAGIC) {
      pthread_mutex_unlock(&af_registry_mutex);
      return 0;
    }

    af_registry_remove(header, bucket_index);
    const long size = (long)header->fields.size;
    header->fields.magic = 0;
    pthread_mutex_unlock(&af_registry_mutex);

    atomic_fetch_sub(&af_live_block_count, 1);
    atomic_fetch_sub(&af_live_byte_count, size);
    free(header);
    return 0;
  }

  af_allocation_header *header = af_payload_header(pointer);
  if (header->fields.magic != AF_ALLOCATOR_MAGIC)
    return 0;

  const long size = (long)header->fields.size;
  header->fields.magic = 0;
  atomic_fetch_sub(&af_live_block_count, 1);
  atomic_fetch_sub(&af_live_byte_count, size);
  free(header);
  return 0;
}

void *af_realloc(void *pointer, size_t size) {
  if (pointer == NULL)
    return af_malloc(size);

  size_t previous_size;
  if (af_use_registry()) {
    pthread_mutex_lock(&af_registry_mutex);
    af_allocation_header *header = af_registry_find(pointer, NULL);
    if (header == NULL || header->fields.magic != AF_ALLOCATOR_MAGIC) {
      pthread_mutex_unlock(&af_registry_mutex);
      return NULL;
    }
    previous_size = header->fields.size;
    pthread_mutex_unlock(&af_registry_mutex);
  } else {
    af_allocation_header *header = af_payload_header(pointer);
    if (header->fields.magic != AF_ALLOCATOR_MAGIC)
      return NULL;
    previous_size = header->fields.size;
  }

  if (previous_size >= size)
    return pointer;

  void *replacement = af_malloc(size);
  if (replacement == NULL)
    return NULL;
  memcpy(replacement, pointer, previous_size);
  af_free(pointer);
  return replacement;
}

int blockSize(void *pointer) {
  if (pointer == NULL)
    return 0;

  if (af_use_registry()) {
    pthread_mutex_lock(&af_registry_mutex);
    af_allocation_header *header = af_registry_find(pointer, NULL);
    const int size =
        header != NULL && header->fields.magic == AF_ALLOCATOR_MAGIC
            ? (int)header->fields.size
            : 0;
    pthread_mutex_unlock(&af_registry_mutex);
    return size;
  }

  af_allocation_header *header = af_payload_header(pointer);
  if (header->fields.magic != AF_ALLOCATOR_MAGIC)
    return 0;
  return (int)header->fields.size;
}

int af_live_blocks(void) { return atomic_load(&af_live_block_count); }

long af_live_bytes(void) { return atomic_load(&af_live_byte_count); }

long af_total_allocations(void) {
  return atomic_load(&af_allocation_count);
}

int inspectHeap(void) {
  const int blocks = atomic_load(&af_live_block_count);
  const long bytes = atomic_load(&af_live_byte_count);
  const long allocations = atomic_load(&af_allocation_count);

  if (!af_use_registry()) {
    printf("Heap: live blocks=%d live bytes=%ld total allocations=%ld\n",
           blocks, bytes, allocations);
    return 0;
  }

  pthread_mutex_lock(&af_registry_mutex);
  printf("Heap: live blocks=%d live bytes=%ld total allocations=%ld\n",
         blocks, bytes, allocations);
  printf("HEAD --> ");
  af_allocation_header *current = af_active_head;
  while (current != NULL) {
    printf("%p: status: 0 size: %zu overhead: %zu\n         ",
           af_header_payload(current), current->fields.size,
           sizeof(*current));
    current = current->fields.active_next;
  }
  printf("NULL\n");
  pthread_mutex_unlock(&af_registry_mutex);
  return 0;
}
