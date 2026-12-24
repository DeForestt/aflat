#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <pthread.h>
#include <stddef.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

typedef struct af_lock {
  pthread_mutex_t mutex;
} af_lock;

void *af_lock_create(void) {
  af_lock *lock = mmap(NULL, sizeof(*lock), PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (lock == MAP_FAILED)
    return NULL;

  pthread_mutexattr_t attributes;
  int status = pthread_mutexattr_init(&attributes);
  if (status != 0) {
    munmap(lock, sizeof(*lock));
    return NULL;
  }

  status = pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
  if (status == 0)
    status = pthread_mutex_init(&lock->mutex, &attributes);
  pthread_mutexattr_destroy(&attributes);
  if (status != 0) {
    munmap(lock, sizeof(*lock));
    return NULL;
  }
  return lock;
}

int af_lock_acquire(void *opaque) {
  if (opaque == NULL)
    return EINVAL;
  return pthread_mutex_lock(&((af_lock *)opaque)->mutex);
}

int af_lock_try_acquire(void *opaque) {
  if (opaque == NULL)
    return 0;
  return pthread_mutex_trylock(&((af_lock *)opaque)->mutex) == 0;
}

int af_lock_release(void *opaque) {
  if (opaque == NULL)
    return EINVAL;
  return pthread_mutex_unlock(&((af_lock *)opaque)->mutex);
}

int af_lock_destroy(void *opaque) {
  if (opaque == NULL)
    return 0;

  af_lock *lock = opaque;
  const int status = pthread_mutex_destroy(&lock->mutex);
  if (status == 0)
    munmap(lock, sizeof(*lock));
  return status;
}

typedef struct af_worker_thread {
  pthread_mutex_t mutex;
  pthread_t thread;
  void *(*function)(void *, void *, void *, void *);
  void *arguments[4];
  void *result;
  int finished;
  int joined;
  int references;
  int released;
} af_worker_thread;

typedef struct af_worker_timeout {
  af_worker_thread *worker;
  struct timespec duration;
} af_worker_timeout;

static void af_worker_thread_finished(void *opaque) {
  af_worker_thread *worker = opaque;
  pthread_mutex_lock(&worker->mutex);
  worker->finished = 1;
  pthread_mutex_unlock(&worker->mutex);
}

/* AFlat functions currently use the System V callee-saved registers as
 * scratch registers. Preserve them around a callback into generated code so
 * the surrounding C pthread trampoline remains ABI-correct. */
__attribute__((naked, noinline)) static void *
af_worker_thread_invoke(void *(*function)(void *, void *, void *, void *),
                        void *arg1, void *arg2, void *arg3, void *arg4) {
  __asm__("pushq %rbp\n\t"
          "movq %rsp, %rbp\n\t"
          "pushq %rbx\n\t"
          "pushq %r12\n\t"
          "pushq %r13\n\t"
          "pushq %r14\n\t"
          "pushq %r15\n\t"
          "subq $8, %rsp\n\t"
          "movq %rdi, %rax\n\t"
          "movq %rsi, %rdi\n\t"
          "movq %rdx, %rsi\n\t"
          "movq %rcx, %rdx\n\t"
          "movq %r8, %rcx\n\t"
          "call *%rax\n\t"
          "addq $8, %rsp\n\t"
          "popq %r15\n\t"
          "popq %r14\n\t"
          "popq %r13\n\t"
          "popq %r12\n\t"
          "popq %rbx\n\t"
          "leave\n\t"
          "ret");
}

static void *af_worker_thread_run(void *opaque) {
  af_worker_thread *worker = opaque;
  void *result = NULL;
  pthread_cleanup_push(af_worker_thread_finished, worker);
  result = af_worker_thread_invoke(worker->function, worker->arguments[0],
                                   worker->arguments[1], worker->arguments[2],
                                   worker->arguments[3]);
  pthread_cleanup_pop(0);

  pthread_mutex_lock(&worker->mutex);
  worker->result = result;
  worker->finished = 1;
  pthread_mutex_unlock(&worker->mutex);
  return result;
}

static void af_worker_thread_free(af_worker_thread *worker) {
  pthread_mutex_destroy(&worker->mutex);
  munmap(worker, sizeof(*worker));
}

void *af_worker_thread_create(void *function, void *arg1, void *arg2,
                              void *arg3, void *arg4) {
  af_worker_thread *worker = mmap(NULL, sizeof(*worker), PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (worker == MAP_FAILED)
    return NULL;

  pthread_mutex_init(&worker->mutex, NULL);
  worker->function = (void *(*)(void *, void *, void *, void *))function;
  worker->arguments[0] = arg1;
  worker->arguments[1] = arg2;
  worker->arguments[2] = arg3;
  worker->arguments[3] = arg4;
  worker->references = 1;
  if (pthread_create(&worker->thread, NULL, af_worker_thread_run, worker) !=
      0) {
    af_worker_thread_free(worker);
    return NULL;
  }
  return worker;
}

void *af_worker_thread_await(void *opaque) {
  af_worker_thread *worker = opaque;
  if (worker == NULL)
    return NULL;

  pthread_mutex_lock(&worker->mutex);
  const int should_join = !worker->joined;
  worker->joined = 1;
  pthread_mutex_unlock(&worker->mutex);
  if (should_join)
    pthread_join(worker->thread, NULL);

  pthread_mutex_lock(&worker->mutex);
  void *result = worker->result;
  pthread_mutex_unlock(&worker->mutex);
  return result;
}

int af_worker_thread_is_running(void *opaque) {
  af_worker_thread *worker = opaque;
  if (worker == NULL)
    return 0;
  pthread_mutex_lock(&worker->mutex);
  const int running = !worker->finished;
  pthread_mutex_unlock(&worker->mutex);
  return running;
}

int af_worker_thread_cancel(void *opaque) {
  af_worker_thread *worker = opaque;
  if (worker == NULL)
    return -1;
  pthread_mutex_lock(&worker->mutex);
  const int finished = worker->finished;
  pthread_mutex_unlock(&worker->mutex);
  return finished ? 0 : pthread_cancel(worker->thread);
}

static void *af_worker_thread_timeout_run(void *opaque) {
  af_worker_timeout *timeout = opaque;
  nanosleep(&timeout->duration, NULL);
  af_worker_thread_cancel(timeout->worker);

  pthread_mutex_lock(&timeout->worker->mutex);
  timeout->worker->references--;
  const int should_free =
      timeout->worker->released && timeout->worker->references == 0;
  pthread_mutex_unlock(&timeout->worker->mutex);
  if (should_free)
    af_worker_thread_free(timeout->worker);
  munmap(timeout, sizeof(*timeout));
  return NULL;
}

int af_worker_thread_timeout(void *opaque, int seconds, int nanoseconds) {
  af_worker_thread *worker = opaque;
  if (worker == NULL)
    return -1;

  af_worker_timeout *timeout =
      mmap(NULL, sizeof(*timeout), PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (timeout == MAP_FAILED)
    return -1;
  timeout->worker = worker;
  timeout->duration.tv_sec = seconds;
  timeout->duration.tv_nsec = nanoseconds;

  pthread_mutex_lock(&worker->mutex);
  worker->references++;
  pthread_mutex_unlock(&worker->mutex);

  pthread_t timer;
  const int status =
      pthread_create(&timer, NULL, af_worker_thread_timeout_run, timeout);
  if (status != 0) {
    pthread_mutex_lock(&worker->mutex);
    worker->references--;
    pthread_mutex_unlock(&worker->mutex);
    munmap(timeout, sizeof(*timeout));
    return status;
  }
  pthread_detach(timer);
  return 0;
}

void af_worker_thread_release(void *opaque) {
  af_worker_thread *worker = opaque;
  if (worker == NULL)
    return;
  af_worker_thread_cancel(worker);
  af_worker_thread_await(worker);

  pthread_mutex_lock(&worker->mutex);
  worker->released = 1;
  worker->references--;
  const int should_free = worker->references == 0;
  pthread_mutex_unlock(&worker->mutex);
  if (should_free)
    af_worker_thread_free(worker);
}

#if defined(__has_include)
#if __has_include(<valgrind/memcheck.h>)
#include <valgrind/memcheck.h>
#define AF_MARK_MEMORY_DEFINED(address, length)                                \
  VALGRIND_MAKE_MEM_DEFINED((address), (length))
#endif
#endif
#ifndef AF_MARK_MEMORY_DEFINED
#define AF_MARK_MEMORY_DEFINED(address, length) ((void)0)
#endif

/*
 * std.af owns the process break, so the async runtime must not use libc's
 * malloc family for its private bookkeeping.  A libc free may trim the break
 * below live AFlat allocations.  Keep runtime allocations in mmap-backed
 * regions instead.
 */
typedef union af_runtime_allocation_header {
  struct {
    size_t mapping_size;
    size_t payload_size;
  } values;
  max_align_t alignment;
} af_runtime_allocation_header;

static void *af_runtime_allocate(size_t size) {
  if (size > SIZE_MAX - sizeof(af_runtime_allocation_header))
    return NULL;
  size_t mapping_size = sizeof(af_runtime_allocation_header) + size;
  af_runtime_allocation_header *header =
      mmap(NULL, mapping_size, PROT_READ | PROT_WRITE,
           MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
  if (header == MAP_FAILED)
    return NULL;
  header->values.mapping_size = mapping_size;
  header->values.payload_size = size;
  return header + 1;
}

static void *af_runtime_allocate_zeroed(size_t count, size_t size) {
  if (count != 0 && size > SIZE_MAX / count)
    return NULL;
  return af_runtime_allocate(count * size);
}

static void af_runtime_deallocate(void *pointer) {
  if (pointer == NULL)
    return;
  af_runtime_allocation_header *header =
      (af_runtime_allocation_header *)pointer - 1;
  munmap(header, header->values.mapping_size);
}

static void *af_runtime_reallocate(void *pointer, size_t size) {
  if (pointer == NULL)
    return af_runtime_allocate(size);
  if (size == 0) {
    af_runtime_deallocate(pointer);
    return NULL;
  }
  af_runtime_allocation_header *header =
      (af_runtime_allocation_header *)pointer - 1;
  if (header->values.payload_size >= size)
    return pointer;
  void *replacement = af_runtime_allocate(size);
  if (replacement == NULL)
    return NULL;
  memcpy(replacement, pointer, header->values.payload_size);
  af_runtime_deallocate(pointer);
  return replacement;
}

/*
 * The default AFlat allocator is implemented in std.af as a process-wide
 * linked-list arena.  Async tasks run on a worker thread, so allocator list
 * traversal and mutation must be serialized with allocations on the caller
 * thread.  The mutex is recursive because af_realloc delegates to af_malloc
 * and af_free while holding the allocator lock.
 */
static pthread_once_t af_allocator_once = PTHREAD_ONCE_INIT;
static pthread_mutex_t af_allocator_mutex;

static void af_allocator_init(void) {
  pthread_mutexattr_t attributes;
  pthread_mutexattr_init(&attributes);
  pthread_mutexattr_settype(&attributes, PTHREAD_MUTEX_RECURSIVE);
  pthread_mutex_init(&af_allocator_mutex, &attributes);
  pthread_mutexattr_destroy(&attributes);
}

enum af_task_status {
  AF_TASK_CREATED,
  AF_TASK_SCHEDULED,
  AF_TASK_RUNNING,
  AF_TASK_WAITING,
  AF_TASK_SUSPENDED,
  AF_TASK_COMPLETED,
  AF_TASK_FAILED,
  AF_TASK_CANCELLED
};

typedef struct af_task af_task;
typedef struct af_waiter af_waiter;
typedef struct af_timer af_timer;
typedef struct af_io_operation af_io_operation;
typedef struct af_cpu_operation af_cpu_operation;

struct af_waiter {
  af_task *task;
  af_waiter *next;
};

struct af_task {
  pthread_mutex_t mutex;
  pthread_cond_t changed;
  void *resume;
  uint64_t args[6];
  uint64_t result;
  unsigned char *frame;
  size_t frame_size;
  unsigned char *frame_top;
  size_t frame_locals;
  af_task *awaited;
  af_waiter *waiters;
  af_task *queue_next;
  enum af_task_status status;
  int state;
  unsigned char argc;
  unsigned char cancel_requested;
  unsigned char detached;
  unsigned char observed;
  unsigned char wake_pending;
  unsigned char reclaim_claimed;
  unsigned char detach_in_progress;
  unsigned char completion_released;
  af_io_operation *pending_io;
  af_cpu_operation *pending_cpu;
  af_timer *pending_timer;
  int64_t io_begin_error;
};

struct af_timer {
  struct timespec deadline;
  af_task *task;
  af_timer *next;
};

#define AF_IO_OP_READ 0
#define AF_IO_OP_WRITE 1
#define AF_IO_OP_POLL 2

struct af_io_operation {
  af_task *task;
  void *buffer;
  int descriptor;
  int64_t length;
  int64_t offset;
  unsigned char opcode;
  _Atomic int completed;
  _Atomic int abandoned;
  _Atomic int64_t result;
  af_io_operation *next;
};

struct af_cpu_operation {
  af_task *task;
  void *(*function)(void *, void *, void *, void *);
  void *(*disposer)(void *, void *, void *, void *);
  void *arguments[4];
  _Atomic int completed;
  _Atomic uint64_t result;
  af_cpu_operation *next; /* cpu pool queue link */
};

static void af_cpu_operation_dispose_result(af_cpu_operation *operation) {
  if (operation == NULL || operation->disposer == NULL)
    return;
  void *result = (void *)(uintptr_t)atomic_load_explicit(
      &operation->result, memory_order_relaxed);
  if (result != NULL)
    af_worker_thread_invoke(operation->disposer, result, NULL, NULL, NULL);
}

typedef struct af_runtime {
  pthread_mutex_t mutex;
  pthread_cond_t ready;
  pthread_t worker;
  af_task *queue_head;
  af_task *queue_tail;
  af_timer *timers;
  int wake_fd;
} af_runtime;

static af_runtime af_global_runtime;
static pthread_once_t af_runtime_once = PTHREAD_ONCE_INIT;
static _Thread_local af_runtime *af_current_runtime;
static _Thread_local af_task *af_current_task;

static void af_task_wake_internal(af_task *task);
static void af_task_reclaim_detached(af_task *task);
void af_task_detach(void *opaque);

#if defined(__x86_64__)
#define AF_ENTRY __attribute__((force_align_arg_pointer))
#else
#define AF_ENTRY
#endif

AF_ENTRY void af_allocator_lock(void) {
  pthread_once(&af_allocator_once, af_allocator_init);
  pthread_mutex_lock(&af_allocator_mutex);
}

AF_ENTRY void af_allocator_unlock(void) {
  pthread_mutex_unlock(&af_allocator_mutex);
}

static int af_terminal(enum af_task_status status) {
  return status == AF_TASK_COMPLETED || status == AF_TASK_FAILED ||
         status == AF_TASK_CANCELLED;
}

static void af_task_destroy(af_task *task) {
  if (task == NULL)
    return;
  if (task->frame != NULL)
    munmap(task->frame, task->frame_size);
  pthread_cond_destroy(&task->changed);
  pthread_mutex_destroy(&task->mutex);
  af_runtime_deallocate(task);
}

static int af_task_claim_reclaim_locked(af_task *task, int detached_only) {
  int reclaimable =
      af_terminal(task->status) && task->pending_io == NULL &&
      task->pending_cpu == NULL && task->pending_timer == NULL &&
      task->awaited == NULL && task->waiters == NULL &&
      !task->detach_in_progress && task->completion_released;
  if (reclaimable &&
      (!detached_only || (task->detached && !task->observed)) &&
      !task->reclaim_claimed) {
    task->reclaim_claimed = 1;
    return 1;
  }
  return 0;
}

static int af_task_claim_reclaim(af_task *task, int detached_only) {
  pthread_mutex_lock(&task->mutex);
  int claimed = af_task_claim_reclaim_locked(task, detached_only);
  pthread_mutex_unlock(&task->mutex);
  return claimed;
}

static void af_task_reclaim_detached(af_task *task) {
  if (task != NULL && af_task_claim_reclaim(task, 1))
    af_task_destroy(task);
}

/* Mark the worker's final access and atomically reserve detached reclamation.
 * Synchronous observers wait for this transition before destroying a task. */
static void af_task_release_completion(af_task *task) {
  pthread_mutex_lock(&task->mutex);
  task->completion_released = 1;
  int reclaim = af_task_claim_reclaim_locked(task, 1);
  pthread_cond_broadcast(&task->changed);
  pthread_mutex_unlock(&task->mutex);
  if (reclaim)
    af_task_destroy(task);
}

static int af_timespec_compare(const struct timespec *a,
                               const struct timespec *b) {
  if (a->tv_sec != b->tv_sec)
    return a->tv_sec < b->tv_sec ? -1 : 1;
  if (a->tv_nsec == b->tv_nsec)
    return 0;
  return a->tv_nsec < b->tv_nsec ? -1 : 1;
}

static int af_timeout_milliseconds(const struct timespec *deadline) {
  if (deadline == NULL)
    return -1;
  struct timespec now;
  clock_gettime(CLOCK_MONOTONIC, &now);
  int64_t nanoseconds =
      (int64_t)(deadline->tv_sec - now.tv_sec) * 1000000000LL +
      (int64_t)deadline->tv_nsec - now.tv_nsec;
  if (nanoseconds <= 0)
    return 0;
  int64_t milliseconds = (nanoseconds + 999999LL) / 1000000LL;
  return milliseconds > INT32_MAX ? INT32_MAX : (int)milliseconds;
}

static void af_notify_scheduler(af_runtime *runtime) {
  if (runtime->wake_fd < 0)
    return;
  uint64_t signal = 1;
  ssize_t written = write(runtime->wake_fd, &signal, sizeof(signal));
  (void)written;
}

static void af_drain_scheduler_notifications(af_runtime *runtime) {
  if (runtime->wake_fd < 0)
    return;
  uint64_t value;
  while (read(runtime->wake_fd, &value, sizeof(value)) == sizeof(value)) {
  }
}

static void af_io_complete(af_io_operation *operation, int result);

static void *af_io_operation_run(void *opaque) {
  af_io_operation *operation = opaque;
  if (operation->opcode == AF_IO_OP_POLL) {
    /* length carries the poll event mask, offset the timeout in
       milliseconds (negative waits forever). Completes with the
       revents mask, -ETIMEDOUT on timeout, or -errno. */
    struct pollfd entry;
    entry.fd = operation->descriptor;
    entry.events = (short)operation->length;
    entry.revents = 0;
    int timeout = operation->offset > INT_MAX ? INT_MAX
                  : operation->offset < 0   ? -1
                                            : (int)operation->offset;
    int ready;
    do {
      ready = poll(&entry, 1, timeout);
    } while (ready < 0 && errno == EINTR);
    af_io_complete(operation, ready < 0    ? -errno
                              : ready == 0 ? -ETIMEDOUT
                                           : (int)entry.revents);
    return NULL;
  }
  size_t length = operation->length > UINT32_MAX
                      ? UINT32_MAX
                      : (size_t)operation->length;
  ssize_t done;
  do {
    if (operation->opcode == AF_IO_OP_READ)
      done = operation->offset < 0
                 ? read(operation->descriptor, operation->buffer, length)
                 : pread(operation->descriptor, operation->buffer, length,
                         (off_t)operation->offset);
    else
      done = operation->offset < 0
                 ? write(operation->descriptor, operation->buffer, length)
                 : pwrite(operation->descriptor, operation->buffer, length,
                          (off_t)operation->offset);
  } while (done < 0 && errno == EINTR);
  af_io_complete(operation, done < 0 ? -errno : (int)done);
  return NULL;
}

typedef struct af_io_pool {
  pthread_mutex_t mutex;
  pthread_cond_t ready;
  af_io_operation *head;
  af_io_operation *tail;
  int workers;
} af_io_pool;

static af_io_pool af_global_io_pool;
static pthread_once_t af_io_pool_once = PTHREAD_ONCE_INIT;

static void *af_io_pool_worker(void *unused) {
  (void)unused;
  for (;;) {
    pthread_mutex_lock(&af_global_io_pool.mutex);
    while (af_global_io_pool.head == NULL)
      pthread_cond_wait(&af_global_io_pool.ready, &af_global_io_pool.mutex);
    af_io_operation *operation = af_global_io_pool.head;
    af_global_io_pool.head = operation->next;
    if (af_global_io_pool.head == NULL)
      af_global_io_pool.tail = NULL;
    pthread_mutex_unlock(&af_global_io_pool.mutex);
    af_io_operation_run(operation);
  }
  return NULL;
}

static void af_io_pool_init(void) {
  pthread_mutex_init(&af_global_io_pool.mutex, NULL);
  pthread_cond_init(&af_global_io_pool.ready, NULL);
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  int workers = online < 2 ? 2 : online > 32 ? 32 : (int)online;
  for (int i = 0; i < workers; ++i) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, af_io_pool_worker, NULL) != 0)
      break;
    pthread_detach(thread);
    ++af_global_io_pool.workers;
  }
}

static int af_io_launch(af_io_operation *operation) {
  /* Polls may wait forever, so they must not consume the file I/O pool. */
  if (operation->opcode != AF_IO_OP_POLL) {
    pthread_once(&af_io_pool_once, af_io_pool_init);
    if (af_global_io_pool.workers == 0)
      return -EAGAIN;
    pthread_mutex_lock(&af_global_io_pool.mutex);
    operation->next = NULL;
    if (af_global_io_pool.tail == NULL)
      af_global_io_pool.head = operation;
    else
      af_global_io_pool.tail->next = operation;
    af_global_io_pool.tail = operation;
    pthread_cond_signal(&af_global_io_pool.ready);
    pthread_mutex_unlock(&af_global_io_pool.mutex);
    return 0;
  }
  pthread_t worker;
  int status = pthread_create(&worker, NULL, af_io_operation_run, operation);
  if (status != 0)
    return -status;
  pthread_detach(worker);
  return 0;
}

static void af_io_complete(af_io_operation *operation, int result) {
  af_task *task = operation->task;
  pthread_mutex_lock(&task->mutex);
  if (operation->opcode == AF_IO_OP_READ && result > 0)
    AF_MARK_MEMORY_DEFINED(operation->buffer, (size_t)result);
  atomic_store_explicit(&operation->result, result, memory_order_relaxed);
  atomic_store_explicit(&operation->completed, 1, memory_order_release);
  int abandoned =
      atomic_load_explicit(&operation->abandoned, memory_order_acquire);
  if (abandoned && task->pending_io == operation)
    task->pending_io = NULL;
  pthread_mutex_unlock(&task->mutex);
  if (abandoned) {
    af_runtime_deallocate(operation);
    af_task_reclaim_detached(task);
    return;
  }
  af_task_wake_internal(task);
}

static void af_enqueue_locked(af_runtime *runtime, af_task *task) {
  task->queue_next = NULL;
  if (runtime->queue_tail == NULL)
    runtime->queue_head = runtime->queue_tail = task;
  else {
    runtime->queue_tail->queue_next = task;
    runtime->queue_tail = task;
  }
  pthread_cond_signal(&runtime->ready);
  af_notify_scheduler(runtime);
}

static void af_schedule_from(af_task *task,
                             enum af_task_status expected_status) {
  if (task == NULL)
    return;
  /* Spawning may only start a created task.  A waiting task may only be
   * resumed by the child whose waiter list it joined. */
  pthread_mutex_lock(&task->mutex);
  if (task->status != expected_status) {
    pthread_mutex_unlock(&task->mutex);
    return;
  }
  task->status = AF_TASK_SCHEDULED;
  pthread_mutex_unlock(&task->mutex);
  pthread_mutex_lock(&af_global_runtime.mutex);
  af_enqueue_locked(&af_global_runtime, task);
  pthread_mutex_unlock(&af_global_runtime.mutex);
}

static void af_wake_waiters(af_task *task) {
  pthread_mutex_lock(&task->mutex);
  af_waiter *waiters = task->waiters;
  task->waiters = NULL;
  pthread_cond_broadcast(&task->changed);
  pthread_mutex_unlock(&task->mutex);
  while (waiters != NULL) {
    af_waiter *next = waiters->next;
    af_task *waiting = waiters->task;
    pthread_mutex_lock(&waiting->mutex);
    if (waiting->status == AF_TASK_CANCELLED)
      waiting->awaited = NULL;
    pthread_mutex_unlock(&waiting->mutex);
    af_schedule_from(waiting, AF_TASK_WAITING);
    pthread_mutex_lock(&waiting->mutex);
    if (waiting->status == AF_TASK_CANCELLED)
      waiting->awaited = NULL;
    pthread_mutex_unlock(&waiting->mutex);
    af_task_reclaim_detached(waiting);
    af_runtime_deallocate(waiters);
    waiters = next;
  }
}

static void af_finish(af_task *task, enum af_task_status status,
                      uint64_t result) {
  pthread_mutex_lock(&task->mutex);
  if (!af_terminal(task->status)) {
    task->result = result;
    task->status = status;
  }
  pthread_mutex_unlock(&task->mutex);
  af_wake_waiters(task);
}

/* Invoke a task body with its six captured arguments.
 *
 * A body runs on its task's typed frame, not on this thread's stack.
 * Every body exit goes through `leave`, which restores %rbp from the
 * frame top -- where af_task_frame_enter transplanted this trampoline's
 * %rbp -- but %rsp comes back pointing into the frame, and the
 * callee-saved registers come back restored only on some exits (a
 * suspend exit restores none of them). The trampoline therefore anchors
 * everything on %rbp: it saves the callee-saved registers in its own
 * frame before the call and reloads them through %rbp afterwards,
 * never trusting %rsp or any register the body touched. */
extern uint64_t af_invoke_body(void *resume, const uint64_t *args);

__asm__(
    ".text\n"
    ".globl af_invoke_body\n"
    ".type af_invoke_body, @function\n"
    "af_invoke_body:\n"
    "  push %rbp\n"
    "  mov %rsp, %rbp\n"
    "  push %rbx\n"
    "  push %r12\n"
    "  push %r13\n"
    "  push %r14\n"
    "  push %r15\n"
    "  sub $8, %rsp\n"
    "  mov %rdi, %r10\n"
    "  mov %rsi, %r11\n"
    "  mov (%r11), %rdi\n"
    "  mov 8(%r11), %rsi\n"
    "  mov 16(%r11), %rdx\n"
    "  mov 24(%r11), %rcx\n"
    "  mov 32(%r11), %r8\n"
    "  mov 40(%r11), %r9\n"
    "  call *%r10\n"
    "  mov -40(%rbp), %r15\n"
    "  mov -32(%rbp), %r14\n"
    "  mov -24(%rbp), %r13\n"
    "  mov -16(%rbp), %r12\n"
    "  mov -8(%rbp), %rbx\n"
    "  mov %rbp, %rsp\n"
    "  pop %rbp\n"
    "  ret\n"
    ".size af_invoke_body, .-af_invoke_body\n");

static uint64_t af_invoke(af_task *task) {
#if defined(__x86_64__)
  /* AFlat-generated functions currently use these registers internally. */
  __asm__ volatile("" ::: "rbx", "r12", "r13", "r14", "r15");
#endif
  return af_invoke_body(task->resume, task->args);
}

static void af_task_wake_internal(af_task *task) {
  if (task == NULL)
    return;
  pthread_mutex_lock(&task->mutex);
  if (af_terminal(task->status)) {
    pthread_mutex_unlock(&task->mutex);
    return;
  }
  if (task->status == AF_TASK_SUSPENDED) {
    task->status = AF_TASK_SCHEDULED;
    pthread_mutex_unlock(&task->mutex);
    pthread_mutex_lock(&af_global_runtime.mutex);
    af_enqueue_locked(&af_global_runtime, task);
    pthread_mutex_unlock(&af_global_runtime.mutex);
    return;
  }
  task->wake_pending = 1;
  pthread_mutex_unlock(&task->mutex);
}

static void *af_runtime_worker(void *unused) {
  (void)unused;
  af_current_runtime = &af_global_runtime;
  for (;;) {
    pthread_mutex_lock(&af_global_runtime.mutex);
    af_task *task = NULL;
    while (task == NULL) {
      pthread_mutex_unlock(&af_global_runtime.mutex);
      pthread_mutex_lock(&af_global_runtime.mutex);
      struct timespec now;
      clock_gettime(CLOCK_MONOTONIC, &now);
      if (af_global_runtime.timers != NULL &&
          af_timespec_compare(&af_global_runtime.timers->deadline, &now) <= 0) {
        af_timer *timer = af_global_runtime.timers;
        af_global_runtime.timers = timer->next;
        pthread_mutex_unlock(&af_global_runtime.mutex);
        af_task *timer_task = timer->task;
        af_task_wake_internal(timer_task);
        pthread_mutex_lock(&timer_task->mutex);
        if (timer_task->pending_timer == timer)
          timer_task->pending_timer = NULL;
        pthread_mutex_unlock(&timer_task->mutex);
        af_runtime_deallocate(timer);
        af_task_reclaim_detached(timer_task);
        pthread_mutex_lock(&af_global_runtime.mutex);
        continue;
      }
      if (af_global_runtime.queue_head != NULL) {
        task = af_global_runtime.queue_head;
        af_global_runtime.queue_head = task->queue_next;
        if (af_global_runtime.queue_head == NULL)
          af_global_runtime.queue_tail = NULL;
        task->queue_next = NULL;
        break;
      }
      if (af_global_runtime.wake_fd >= 0) {
        int timeout =
            af_timeout_milliseconds(af_global_runtime.timers == NULL
                                        ? NULL
                                        : &af_global_runtime.timers->deadline);
        struct pollfd descriptors[1] = {
            {.fd = af_global_runtime.wake_fd, .events = POLLIN},
        };
        pthread_mutex_unlock(&af_global_runtime.mutex);
        int ready;
        do {
          ready = poll(descriptors, 1, timeout);
        } while (ready < 0 && errno == EINTR);
        if (descriptors[0].revents & POLLIN)
          af_drain_scheduler_notifications(&af_global_runtime);
        pthread_mutex_lock(&af_global_runtime.mutex);
      } else if (af_global_runtime.timers != NULL)
        pthread_cond_timedwait(&af_global_runtime.ready,
                               &af_global_runtime.mutex,
                               &af_global_runtime.timers->deadline);
      else
        pthread_cond_wait(&af_global_runtime.ready, &af_global_runtime.mutex);
    }
    pthread_mutex_unlock(&af_global_runtime.mutex);

    pthread_mutex_lock(&task->mutex);
    if (task->cancel_requested) {
      task->status = AF_TASK_CANCELLED;
      task->awaited = NULL;
      af_cpu_operation *completed_cpu = task->pending_cpu;
      if (completed_cpu != NULL &&
          atomic_load_explicit(&completed_cpu->completed,
                               memory_order_acquire))
        task->pending_cpu = NULL;
      else
        completed_cpu = NULL;
      pthread_mutex_unlock(&task->mutex);
      af_cpu_operation_dispose_result(completed_cpu);
      af_runtime_deallocate(completed_cpu);
      af_wake_waiters(task);
      af_task_release_completion(task);
      continue;
    }
    if (task->status != AF_TASK_SCHEDULED) {
      pthread_mutex_unlock(&task->mutex);
      continue;
    }
    task->status = AF_TASK_RUNNING;
    pthread_mutex_unlock(&task->mutex);

    af_current_task = task;
    uint64_t result = af_invoke(task);
    af_current_task = NULL;

    pthread_mutex_lock(&task->mutex);
    enum af_task_status status = task->status;
    int cancelled = task->cancel_requested;
    af_cpu_operation *cancelled_cpu = NULL;
    if ((cancelled || af_terminal(status)) && task->pending_cpu != NULL &&
        atomic_load_explicit(&task->pending_cpu->completed,
                             memory_order_acquire)) {
      cancelled_cpu = task->pending_cpu;
      task->pending_cpu = NULL;
    }
    pthread_mutex_unlock(&task->mutex);
    af_cpu_operation_dispose_result(cancelled_cpu);
    af_runtime_deallocate(cancelled_cpu);
    if (status == AF_TASK_RUNNING)
      af_finish(task, cancelled ? AF_TASK_CANCELLED : AF_TASK_COMPLETED,
                result);
    if (status == AF_TASK_RUNNING || af_terminal(status))
      af_task_release_completion(task);
  }
  return NULL;
}

static void af_runtime_init(void) {
  pthread_mutex_init(&af_global_runtime.mutex, NULL);
  pthread_condattr_t attr;
  pthread_condattr_init(&attr);
  pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
  pthread_cond_init(&af_global_runtime.ready, &attr);
  pthread_condattr_destroy(&attr);
  af_global_runtime.wake_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
  if (af_global_runtime.wake_fd < 0) {
    fprintf(stderr,
            "AFlat async runtime: failed to create scheduler eventfd\n");
    abort();
  }
  if (pthread_create(&af_global_runtime.worker, NULL, af_runtime_worker,
                     NULL) != 0) {
    fprintf(stderr, "AFlat async runtime: failed to start scheduler\n");
    abort();
  }
  pthread_detach(af_global_runtime.worker);
}

static af_runtime *af_runtime_get(void) {
  pthread_once(&af_runtime_once, af_runtime_init);
  return &af_global_runtime;
}

static af_task *af_task_create(void *resume, int argc, const uint64_t *args) {
  af_task *task = af_runtime_allocate_zeroed(1, sizeof(*task));
  if (task == NULL)
    return NULL;
  pthread_mutex_init(&task->mutex, NULL);
  pthread_cond_init(&task->changed, NULL);
  task->resume = resume;
  task->argc = (unsigned char)argc;
  task->status = AF_TASK_CREATED;
  for (int i = 0; i < argc; ++i)
    task->args[i] = args[i];
  return task;
}

AF_ENTRY void *af_task_create0(void *resume) {
  return af_task_create(resume, 0, NULL);
}
AF_ENTRY void *af_task_create1(void *resume, uint64_t a0) {
  uint64_t args[] = {a0};
  return af_task_create(resume, 1, args);
}
AF_ENTRY void *af_task_create2(void *resume, uint64_t a0, uint64_t a1) {
  uint64_t args[] = {a0, a1};
  return af_task_create(resume, 2, args);
}
AF_ENTRY void *af_task_create3(void *resume, uint64_t a0, uint64_t a1,
                               uint64_t a2) {
  uint64_t args[] = {a0, a1, a2};
  return af_task_create(resume, 3, args);
}
AF_ENTRY void *af_task_create4(void *resume, uint64_t a0, uint64_t a1,
                               uint64_t a2, uint64_t a3) {
  uint64_t args[] = {a0, a1, a2, a3};
  return af_task_create(resume, 4, args);
}
AF_ENTRY void *af_task_create5(void *resume, uint64_t a0, uint64_t a1,
                               uint64_t a2, uint64_t a3, uint64_t a4) {
  uint64_t args[] = {a0, a1, a2, a3, a4};
  return af_task_create(resume, 5, args);
}
AF_ENTRY void *af_task_create6(void *resume, uint64_t a0, uint64_t a1,
                               uint64_t a2, uint64_t a3, uint64_t a4,
                               uint64_t a5) {
  uint64_t args[] = {a0, a1, a2, a3, a4, a5};
  return af_task_create(resume, 6, args);
}

AF_ENTRY void *af_task_spawn(void *opaque) {
  af_runtime_get();
  af_task *task = opaque;
  af_schedule_from(task, AF_TASK_CREATED);
  return task;
}

AF_ENTRY uint64_t af_task_run(void *opaque) {
  af_task *task = af_task_spawn(opaque);
  if (task == NULL)
    return 0;
  pthread_mutex_lock(&task->mutex);
  task->observed = 1;
  while (!af_terminal(task->status) || !task->completion_released)
    pthread_cond_wait(&task->changed, &task->mutex);
  uint64_t result = task->result;
  enum af_task_status status = task->status;
  pthread_mutex_unlock(&task->mutex);
  if (af_task_claim_reclaim(task, 0))
    af_task_destroy(task);
  if (status != AF_TASK_COMPLETED) {
    fprintf(stderr, "AFlat async runtime: root task did not complete\n");
    abort();
  }
  return result;
}

/* Typed async frames.
 *
 * An async body runs with %rbp aimed into a per-task heap frame whose
 * layout is identical to the native stack frame the compiler generated
 * for it: locals live at fixed offsets below the frame top, the two
 * words at the frame top hold the caller's saved %rbp and the return
 * address (so the body's ordinary `leave; ret` exits work unchanged),
 * and the space below the locals serves as scratch stack for nested
 * calls. The frame is mapped once, on the body's first entry, and is
 * never moved or copied again: addresses taken into it -- a vector's
 * inline state, a string's inline buffer, an out-parameter slot -- stay
 * valid across suspensions and across scheduler threads. Suspending a
 * task records only its state index; the frame pointer already lives on
 * the task.
 *
 * The mapping reserves a guard page at its low end: a task whose
 * nested calls outgrow the scratch space faults on the guard instead
 * of corrupting a neighbor. */
#define AF_TASK_FRAME_STACK (8u * 1024u * 1024u)
#define AF_TASK_FRAME_GUARD 4096u
#define AF_TASK_FRAME_MIN_SCRATCH (1024u * 1024u)

/* Called from the generated dispatch at the head of every async body,
 * after the body's prologue has saved its arguments into the native
 * frame. stack_base is the body's %rbp and stack_floor its %rsp at
 * that point; the frame extent is the distance between them, measured
 * at run time because the optimizer passes can grow a body's prologue
 * allocation (inlining) after the dispatch is emitted. On the first
 * entry the task's typed frame is mapped and the prologue region
 * [stack_floor, stack_base) is copied into it -- the only frame copy
 * in the runtime, taken before any body local exists. Every entry
 * transplants the native stack-top pair (saved %rbp, return address)
 * into the frame top so the body's exits return to this entry's
 * caller. Returns the frame top in %rax and the frame floor -- the
 * %rsp the body runs with -- in %rdx, a private convention of this
 * call that the dispatch relies on; with no current task it returns
 * stack_base/stack_floor unchanged and the body runs on its native
 * frame. */
AF_ENTRY void *af_task_frame_enter(void *stack_base, void *stack_floor) {
  af_task *task = af_current_task;
  if (task == NULL) {
    __asm__ volatile("mov %0, %%rdx" ::"r"(stack_floor) : "rdx");
    return stack_base;
  }
  size_t extent =
      (size_t)((unsigned char *)stack_base - (unsigned char *)stack_floor);
  if (task->frame == NULL) {
    size_t usable = AF_TASK_FRAME_STACK;
    size_t needed = extent + 16 + AF_TASK_FRAME_MIN_SCRATCH;
    if (usable < needed)
      usable = (needed + 65535u) & ~(size_t)65535u;
    size_t total = usable + AF_TASK_FRAME_GUARD;
    unsigned char *base = mmap(NULL, total, PROT_READ | PROT_WRITE,
                               MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (base == MAP_FAILED) {
      fprintf(stderr, "AFlat async runtime: unable to allocate task frame\n");
      abort();
    }
    if (mprotect(base, AF_TASK_FRAME_GUARD, PROT_NONE) != 0) {
      fprintf(stderr, "AFlat async runtime: unable to guard task frame\n");
      abort();
    }
    task->frame = base;
    task->frame_size = total;
    task->frame_top = base + total - 16;
    task->frame_locals = extent;
    if (extent != 0)
      memcpy(task->frame_top - extent, stack_floor, extent);
  } else if (task->frame_locals != extent) {
    fprintf(stderr, "AFlat async runtime: task frame size changed\n");
    abort();
  }
  ((void **)task->frame_top)[0] = ((void **)stack_base)[0];
  ((void **)task->frame_top)[1] = ((void **)stack_base)[1];
  void *floor = task->frame_top - task->frame_locals;
  __asm__ volatile("mov %0, %%rdx" ::"r"(floor) : "rdx");
  return task->frame_top;
}

AF_ENTRY int af_task_frame_state(void) {
  af_task *task = af_current_task;
  if (task == NULL)
    return 0;
  pthread_mutex_lock(&task->mutex);
  int state = task->state;
  pthread_mutex_unlock(&task->mutex);
  return state;
}

AF_ENTRY void af_task_invalid_state(uint64_t state) {
  fprintf(stderr, "AFlat async runtime: invalid coroutine state %llu\n",
          (unsigned long long)state);
  if (af_current_task != NULL)
    af_finish(af_current_task, AF_TASK_FAILED, 0);
}

AF_ENTRY void af_task_await_suspend(void *opaque, int state) {
  af_task *awaited = opaque;
  af_task *current = af_current_task;
  if (current == NULL || awaited == NULL || current == awaited) {
    fprintf(stderr, "AFlat async runtime: invalid self/null await\n");
    abort();
  }
  pthread_mutex_lock(&current->mutex);
  current->state = state;
  current->awaited = awaited;
  current->status =
      current->cancel_requested ? AF_TASK_CANCELLED : AF_TASK_WAITING;
  int cancelled = current->status == AF_TASK_CANCELLED;
  pthread_mutex_unlock(&current->mutex);
  if (cancelled) {
    af_wake_waiters(current);
    return;
  }

  af_waiter *waiter = af_runtime_allocate(sizeof(*waiter));
  if (waiter == NULL) {
    af_finish(current, AF_TASK_FAILED, 0);
    return;
  }
  waiter->task = current;
  pthread_mutex_lock(&awaited->mutex);
  if (af_terminal(awaited->status)) {
    pthread_mutex_unlock(&awaited->mutex);
    af_runtime_deallocate(waiter);
    af_schedule_from(current, AF_TASK_WAITING);
  } else {
    waiter->next = awaited->waiters;
    awaited->waiters = waiter;
    pthread_mutex_unlock(&awaited->mutex);
  }
  af_task_spawn(awaited);
}

AF_ENTRY uint64_t af_task_await_result(void) {
  af_task *current = af_current_task;
  if (current == NULL || current->awaited == NULL)
    return 0;
  af_task *awaited = current->awaited;
  pthread_mutex_lock(&awaited->mutex);
  enum af_task_status status = awaited->status;
  uint64_t result = awaited->result;
  awaited->observed = 1;
  pthread_mutex_unlock(&awaited->mutex);
  current->awaited = NULL;
  if (af_task_claim_reclaim(awaited, 0))
    af_task_destroy(awaited);
  if (status != AF_TASK_COMPLETED) {
    fprintf(stderr, "AFlat async runtime: awaited task did not complete\n");
    abort();
  }
  return result;
}

AF_ENTRY void af_task_yield_suspend(int state) {
  af_task *task = af_current_task;
  if (task == NULL)
    abort();
  pthread_mutex_lock(&task->mutex);
  task->state = state;
  if (task->cancel_requested) {
    task->status = AF_TASK_CANCELLED;
    pthread_mutex_unlock(&task->mutex);
    af_wake_waiters(task);
    return;
  }
  task->status = AF_TASK_SCHEDULED;
  pthread_mutex_unlock(&task->mutex);
  pthread_mutex_lock(&af_global_runtime.mutex);
  af_enqueue_locked(&af_global_runtime, task);
  pthread_mutex_unlock(&af_global_runtime.mutex);
}

AF_ENTRY void af_task_pause_suspend(int state) {
  af_task *task = af_current_task;
  if (task == NULL)
    abort();
  pthread_mutex_lock(&task->mutex);
  task->state = state;
  if (task->cancel_requested) {
    task->status = AF_TASK_CANCELLED;
    pthread_mutex_unlock(&task->mutex);
    af_wake_waiters(task);
    return;
  }
  if (task->wake_pending) {
    task->wake_pending = 0;
    task->status = AF_TASK_SCHEDULED;
    pthread_mutex_unlock(&task->mutex);
    pthread_mutex_lock(&af_global_runtime.mutex);
    af_enqueue_locked(&af_global_runtime, task);
    pthread_mutex_unlock(&af_global_runtime.mutex);
    return;
  }
  task->status = AF_TASK_SUSPENDED;
  pthread_mutex_unlock(&task->mutex);
}

AF_ENTRY void *af_task_current_waker(void) { return af_current_task; }

/* The head of the current await chain: the task that nobody in the chain
 * awaits, i.e. the independently scheduled unit of work (a detached task,
 * a request task, the program's root task). Tasks fanned out from one
 * driver are their own roots until awaited, and a task can only be
 * awaited by one chain at a time, so concurrent units of work always
 * resolve to distinct roots while everything one unit awaits shares its
 * root. Used by AsyncLock to key ownership to a unit of work rather than
 * to a thread or to an individual call frame. */
AF_ENTRY void *af_task_root_waker(void) {
  af_task *task = af_current_task;
  if (task == NULL)
    return NULL;
  for (;;) {
    pthread_mutex_lock(&task->mutex);
    af_waiter *waiter = task->waiters;
    af_task *parent = waiter != NULL ? waiter->task : NULL;
    pthread_mutex_unlock(&task->mutex);
    if (parent == NULL || parent == task)
      return task;
    task = parent;
  }
}
AF_ENTRY void af_task_wake(void *opaque) { af_task_wake_internal(opaque); }

AF_ENTRY int af_task_status(void *opaque) {
  af_task *task = opaque;
  if (task == NULL)
    return AF_TASK_FAILED;
  pthread_mutex_lock(&task->mutex);
  int status = task->status;
  pthread_mutex_unlock(&task->mutex);
  return status;
}

AF_ENTRY void af_task_cancel(void *opaque) {
  af_task *task = opaque;
  if (task == NULL)
    return;
  pthread_mutex_lock(&task->mutex);
  task->cancel_requested = 1;
  task->detached = 1;
  af_io_operation *operation = task->pending_io;
  if (operation != NULL)
    atomic_store_explicit(&operation->abandoned, 1, memory_order_release);
  int release_operation =
      operation != NULL &&
      atomic_load_explicit(&operation->completed, memory_order_acquire);
  if (release_operation)
    task->pending_io = NULL;
  af_cpu_operation *cpu_operation = task->pending_cpu;
  af_task *awaited = task->awaited;
  int idle = task->status == AF_TASK_CREATED ||
             task->status == AF_TASK_WAITING ||
             (task->status == AF_TASK_SUSPENDED && cpu_operation == NULL);
  if (idle)
    task->status = AF_TASK_CANCELLED;
  pthread_mutex_unlock(&task->mutex);
  if (release_operation)
    af_runtime_deallocate(operation);
  /* Cancellation means this task will never observe its awaited child's
   * result. Detach the child so it can reclaim itself after waking/removing
   * this task's waiter. */
  if (awaited != NULL)
    af_task_detach(awaited);
  if (idle) {
    af_wake_waiters(task);
    af_task_release_completion(task);
  } else {
    af_task_reclaim_detached(task);
  }
}

AF_ENTRY void af_task_detach(void *opaque) {
  af_task *task = opaque;
  if (task == NULL)
    return;
  pthread_mutex_lock(&task->mutex);
  task->detached = 1;
  task->detach_in_progress = 1;
  pthread_mutex_unlock(&task->mutex);
  af_task_spawn(task);
  pthread_mutex_lock(&task->mutex);
  task->detach_in_progress = 0;
  pthread_mutex_unlock(&task->mutex);
  af_task_reclaim_detached(task);
}

static void *af_cpu_operation_run(void *opaque) {
  af_cpu_operation *operation = opaque;
  void *raw_result =
      af_worker_thread_invoke(operation->function, operation->arguments[0],
                              operation->arguments[1], operation->arguments[2],
                              operation->arguments[3]);
  af_task *task = operation->task;
  pthread_mutex_lock(&task->mutex);
  atomic_store_explicit(&operation->result, (uint64_t)(uintptr_t)raw_result,
                        memory_order_relaxed);
  atomic_store_explicit(&operation->completed, 1, memory_order_release);
  pthread_mutex_unlock(&task->mutex);
  af_task_wake_internal(task);
  return NULL;
}

/*
 * CPU operations run on a lazily-initialized pool of worker threads
 * instead of a fresh pthread per call.  The pool is fixed-size (online
 * processors clamped to [2, 32]) and drains a shared FIFO queue;
 * workers block on a condition variable while idle and live for the
 * rest of the process, matching the fire-and-forget lifetime of the
 * detached per-call threads this replaces.
 *
 * Every submitted operation is executed exactly once, even if its
 * task is cancelled while the operation is still queued.  That is
 * safe because a task cannot be reclaimed while it has a pending
 * operation (af_task_claim_reclaim_locked requires pending_cpu ==
 * NULL), so the task, its frame, and the operation's arguments stay
 * alive until execution completes; the scheduler's existing
 * cancellation paths then discard the result and free the operation
 * exactly as they did when the operation ran on a dedicated thread.
 * Cancellation never drops, duplicates, or frees a queued operation.
 */
typedef struct af_cpu_pool {
  pthread_mutex_t mutex;
  pthread_cond_t work_available;
  af_cpu_operation *head;
  af_cpu_operation *tail;
  int workers;
} af_cpu_pool;

static af_cpu_pool af_global_cpu_pool;
static pthread_once_t af_cpu_pool_once = PTHREAD_ONCE_INIT;

static void *af_cpu_pool_worker(void *unused) {
  (void)unused;
  for (;;) {
    pthread_mutex_lock(&af_global_cpu_pool.mutex);
    while (af_global_cpu_pool.head == NULL)
      pthread_cond_wait(&af_global_cpu_pool.work_available,
                        &af_global_cpu_pool.mutex);
    af_cpu_operation *operation = af_global_cpu_pool.head;
    af_global_cpu_pool.head = operation->next;
    if (af_global_cpu_pool.head == NULL)
      af_global_cpu_pool.tail = NULL;
    operation->next = NULL;
    pthread_mutex_unlock(&af_global_cpu_pool.mutex);
    af_cpu_operation_run(operation);
  }
  return NULL;
}

static void af_cpu_pool_init(void) {
  pthread_mutex_init(&af_global_cpu_pool.mutex, NULL);
  pthread_cond_init(&af_global_cpu_pool.work_available, NULL);
  long online = sysconf(_SC_NPROCESSORS_ONLN);
  int workers = online < 2 ? 2 : online > 32 ? 32 : (int)online;
  int started = 0;
  for (int i = 0; i < workers; ++i) {
    pthread_t thread;
    if (pthread_create(&thread, NULL, af_cpu_pool_worker, NULL) != 0)
      break;
    pthread_detach(thread);
    started++;
  }
  af_global_cpu_pool.workers = started;
}

/* Enqueue an operation for the pool.  Returns 0 once the operation is
 * queued (execution and completion then follow the usual path), or a
 * negative error if no worker could be started at all, in which case
 * the caller keeps ownership of the operation. */
static int af_cpu_pool_submit(af_cpu_operation *operation) {
  pthread_once(&af_cpu_pool_once, af_cpu_pool_init);
  if (af_global_cpu_pool.workers <= 0)
    return -EAGAIN;
  pthread_mutex_lock(&af_global_cpu_pool.mutex);
  operation->next = NULL;
  if (af_global_cpu_pool.tail == NULL)
    af_global_cpu_pool.head = operation;
  else
    af_global_cpu_pool.tail->next = operation;
  af_global_cpu_pool.tail = operation;
  pthread_cond_signal(&af_global_cpu_pool.work_available);
  pthread_mutex_unlock(&af_global_cpu_pool.mutex);
  return 0;
}

AF_ENTRY int af_cpu_operation_begin(void *function, void *disposer, void *arg1,
                                    void *arg2, void *arg3, void **output) {
  af_task *task = af_current_task;
  if (output != NULL)
    *output = NULL;
  if (task == NULL || function == NULL || output == NULL)
    return -EINVAL;

  af_cpu_operation *operation =
      af_runtime_allocate_zeroed(1, sizeof(*operation));
  if (operation == NULL) {
    af_task_wake_internal(task);
    return -ENOMEM;
  }
  operation->task = task;
  operation->function =
      (void *(*)(void *, void *, void *, void *))function;
  operation->disposer =
      (void *(*)(void *, void *, void *, void *))disposer;
  operation->arguments[0] = arg1;
  operation->arguments[1] = arg2;
  operation->arguments[2] = arg3;
  operation->arguments[3] = NULL;

  pthread_mutex_lock(&task->mutex);
  if (task->pending_cpu != NULL) {
    pthread_mutex_unlock(&task->mutex);
    af_runtime_deallocate(operation);
    af_task_wake_internal(task);
    return -EBUSY;
  }
  task->pending_cpu = operation;
  pthread_mutex_unlock(&task->mutex);
  *output = operation;

  int status = af_cpu_pool_submit(operation);
  if (status != 0) {
    /* No worker could be started: fail exactly like a thread-creation
     * failure did, leaving no pending operation behind. */
    pthread_mutex_lock(&task->mutex);
    if (task->pending_cpu == operation)
      task->pending_cpu = NULL;
    pthread_mutex_unlock(&task->mutex);
    *output = NULL;
    af_runtime_deallocate(operation);
    af_task_wake_internal(task);
    return status;
  }
  return 0;
}

AF_ENTRY void af_cpu_operation_take_result(void *opaque, uint64_t *output) {
  af_cpu_operation *operation = opaque;
  if (operation == NULL)
    return;
  uint64_t result = 0;
  if (atomic_load_explicit(&operation->completed, memory_order_acquire))
    result = atomic_load_explicit(&operation->result, memory_order_relaxed);
  af_task *task = operation->task;
  pthread_mutex_lock(&task->mutex);
  if (task->pending_cpu == operation)
    task->pending_cpu = NULL;
  pthread_mutex_unlock(&task->mutex);
  if (output != NULL)
    *output = result;
  af_runtime_deallocate(operation);
}

AF_ENTRY int beginTimer(int milliseconds) {
  af_task *task = af_current_task;
  af_runtime *runtime = af_current_runtime;
  if (task == NULL || runtime == NULL)
    return -1;
  af_timer *timer = af_runtime_allocate(sizeof(*timer));
  if (timer == NULL)
    return -1;
  clock_gettime(CLOCK_MONOTONIC, &timer->deadline);
  timer->deadline.tv_sec += milliseconds / 1000;
  timer->deadline.tv_nsec += (milliseconds % 1000) * 1000000L;
  if (timer->deadline.tv_nsec >= 1000000000L) {
    timer->deadline.tv_sec += 1;
    timer->deadline.tv_nsec -= 1000000000L;
  }
  timer->task = task;
  pthread_mutex_lock(&task->mutex);
  if (task->pending_timer != NULL) {
    pthread_mutex_unlock(&task->mutex);
    af_runtime_deallocate(timer);
    return -EBUSY;
  }
  task->pending_timer = timer;
  pthread_mutex_unlock(&task->mutex);
  pthread_mutex_lock(&runtime->mutex);
  af_timer **position = &runtime->timers;
  while (*position != NULL &&
         af_timespec_compare(&(*position)->deadline, &timer->deadline) <= 0)
    position = &(*position)->next;
  timer->next = *position;
  *position = timer;
  pthread_cond_signal(&runtime->ready);
  pthread_mutex_unlock(&runtime->mutex);
  return 0;
}

static int af_io_begin(int64_t descriptor, void *buffer, int64_t length,
                       int64_t offset, void **output, unsigned char opcode) {
  af_task *task = af_current_task;
  af_runtime *runtime = af_current_runtime;
  if (output != NULL)
    *output = NULL;
  if (task == NULL || runtime == NULL || output == NULL)
    return -EINVAL;

  af_io_operation *operation =
      af_runtime_allocate_zeroed(1, sizeof(*operation));
  if (operation == NULL) {
    pthread_mutex_lock(&task->mutex);
    task->io_begin_error = -ENOMEM;
    pthread_mutex_unlock(&task->mutex);
    af_task_wake_internal(task);
    return -ENOMEM;
  }
  operation->task = task;
  operation->buffer = buffer;
  operation->descriptor = (int)descriptor;
  operation->length = length;
  operation->offset = offset;
  operation->opcode = opcode;
  *output = operation;

  pthread_mutex_lock(&task->mutex);
  if (task->pending_io != NULL) {
    task->io_begin_error = -EBUSY;
    pthread_mutex_unlock(&task->mutex);
    af_runtime_deallocate(operation);
    *output = NULL;
    af_task_wake_internal(task);
    return -EBUSY;
  }
  task->io_begin_error = 0;
  task->pending_io = operation;
  pthread_mutex_unlock(&task->mutex);

  int error = length < 0 || (opcode != AF_IO_OP_POLL && buffer == NULL)
                  ? -EINVAL
                  : af_io_launch(operation);
  if (error != 0)
    af_io_complete(operation, error);
  return error;
}

AF_ENTRY int af_io_read_begin(int64_t descriptor, void *buffer, int64_t length,
                              int64_t offset, void **output) {
  return af_io_begin(descriptor, buffer, length, offset, output,
                     AF_IO_OP_READ);
}

AF_ENTRY int af_io_write_begin(int64_t descriptor, const void *buffer,
                               int64_t length, int64_t offset, void **output) {
  return af_io_begin(descriptor, (void *)buffer, length, offset, output,
                     AF_IO_OP_WRITE);
}

/* Suspend the current task until the descriptor signals one of the
   requested poll events (POLLIN/POLLOUT mask values), the timeout in
   milliseconds elapses (negative waits forever), or an error occurs.
   The operation result is the revents mask, -ETIMEDOUT, or -errno. */
AF_ENTRY int af_io_poll_begin(int64_t descriptor, int64_t events,
                              int64_t timeout_ms, void **output) {
  return af_io_begin(descriptor, NULL, events, timeout_ms, output,
                     AF_IO_OP_POLL);
}

AF_ENTRY int64_t af_io_operation_result(void *opaque) {
  af_io_operation *operation = opaque;
  if (operation == NULL) {
    if (af_current_task != NULL) {
      pthread_mutex_lock(&af_current_task->mutex);
      int64_t error = af_current_task->io_begin_error;
      pthread_mutex_unlock(&af_current_task->mutex);
      if (error != 0)
        return error;
    }
    return -EINVAL;
  }
  if (!atomic_load_explicit(&operation->completed, memory_order_acquire))
    return -EINPROGRESS;
  return atomic_load_explicit(&operation->result, memory_order_relaxed);
}

AF_ENTRY void af_io_operation_release(void *opaque) {
  af_io_operation *operation = opaque;
  if (operation == NULL)
    return;
  af_task *task = operation->task;
  pthread_mutex_lock(&task->mutex);
  if (task->pending_io == operation)
    task->pending_io = NULL;
  pthread_mutex_unlock(&task->mutex);
  af_runtime_deallocate(operation);
}
