/* Exercise a saturated pool with blocking reads, so the queued work cannot
 * complete before we inspect it. */
#include "../../../libraries/std/src/async_runtime.c"
#include <assert.h>

int main(void) {
  enum { COUNT = 64 };
  int fds[2];
  assert(pipe(fds) == 0);
  af_task tasks[COUNT] = {0};
  af_io_operation operations[COUNT] = {0};
  char bytes[COUNT] = {0};
  for (int i = 0; i < COUNT; ++i) {
    assert(pthread_mutex_init(&tasks[i].mutex, NULL) == 0);
    operations[i].task = &tasks[i];
    operations[i].descriptor = fds[0];
    operations[i].buffer = &bytes[i];
    operations[i].length = 1;
    operations[i].offset = -1;
    operations[i].opcode = AF_IO_OP_READ;
    assert(af_io_launch(&operations[i]) == 0);
  }
  assert(af_global_io_pool.workers >= 1 && af_global_io_pool.workers <= 32);
  pthread_mutex_lock(&af_global_io_pool.mutex);
  int queued = 0;
  for (af_io_operation *op = af_global_io_pool.head; op; op = op->next)
    ++queued;
  pthread_mutex_unlock(&af_global_io_pool.mutex);
  assert(queued >= COUNT - af_global_io_pool.workers);
  char input[COUNT];
  memset(input, 'x', sizeof(input));
  assert(write(fds[1], input, sizeof(input)) == sizeof(input));
  for (int i = 0; i < COUNT; ++i) {
    while (!atomic_load_explicit(&operations[i].completed, memory_order_acquire))
      usleep(1000);
    assert(atomic_load(&operations[i].result) == 1);
    assert(bytes[i] == 'x');
  }
  close(fds[0]);
  close(fds[1]);
  return 0;
}
