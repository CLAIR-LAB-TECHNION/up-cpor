// SPDX-License-Identifier: GPL-3.0-or-later

/// up-cpor-ff: solves one classical task with FF. protocol.h says how it is called.

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stddef.h>
#include <sys/time.h>
#include <unistd.h>

#include "ff.h"
#include "memory.h"
#include "protocol.h"

_Static_assert(sizeof(int) == sizeof(int32_t), "FF's numbers are the numbers of the protocol");

static const int caller_socket = STDIN_FILENO;
static pid_t caller;

/// Fills `to` with the next `size` bytes from the caller.
static void receive(void* to, size_t size) {
  char* next = to;
  while (size > 0) {
    const ssize_t count = read(caller_socket, next, size);
    if (count < 0 && errno == EINTR) continue;
    if (count <= 0) exit(FF_HELPER_NO_TASK);
    next += count;
    size -= (size_t)count;
  }
}

static void send_bytes(const void* from, size_t size) {
  const char* next = from;
  while (size > 0) {
    const ssize_t count = write(caller_socket, next, size);
    if (count < 0 && errno == EINTR) continue;
    if (count < 0) exit(FF_HELPER_NO_READER);
    next += count;
    size -= (size_t)count;
  }
}

static _Noreturn void answer(enum FfOutcome outcome, const int* numbers, int count) {
  const FfResultHeader header = {outcome, count};
  send_bytes(&header, sizeof header);
  send_bytes(numbers, (size_t)count * sizeof *numbers);
  exit(0);
}

void out_of_memory(void) { answer(FF_OUT_OF_MEMORY, NULL, 0); }

/// The part of the task that has not been read yet.
static int *numbers, *numbers_end;

/// Checks that `count` more numbers follow, and steps over them.
static int* take(ptrdiff_t count) {
  if (count < 0 || count > numbers_end - numbers) exit(FF_HELPER_MALFORMED_TASK);
  int* const taken = numbers;
  numbers += count;
  return taken;
}

static int* take_list(int* count) {
  *count = *take(1);
  return take(*count);
}

/// Hands the task over to FF, whose structures point into the numbers of the message.
static void read_task(void) {
  FfTaskHeader header;
  receive(&header, sizeof header);
  if (header.effects > INT_MAX) answer(FF_TOO_MANY_EFFECTS, NULL, 0);  // FF numbers them with an int
  numbers = checked_calloc((size_t)header.numbers, sizeof *numbers);
  numbers_end = numbers + header.numbers;
  receive(numbers, (size_t)header.numbers * sizeof *numbers);

  gnum_relevant_facts = *take(1);
  ginitial_state.F = take_list(&ginitial_state.num_F);
  ggoal_state.F = take_list(&ggoal_state.num_F);
  gnum_actions = *take(1);
  gactions = checked_calloc((size_t)gnum_actions, sizeof *gactions);
  for (Action* action = gactions; action < gactions + gnum_actions; ++action) {
    action->preconds = take_list(&action->num_preconds);
    action->num_effects = *take(1);
    action->effects = checked_calloc((size_t)action->num_effects, sizeof *action->effects);
    for (ActionEffect* effect = action->effects; effect < action->effects + action->num_effects; ++effect) {
      effect->conditions = take_list(&effect->num_conditions);
      effect->adds = take_list(&effect->num_adds);
      effect->dels = take_list(&effect->num_dels);
    }
  }
}

/// Whether the whole task has been read. Until then it is normal that input is waiting.
static volatile sig_atomic_t task_is_read;

static void exit_without_caller(int signal) {
  (void)signal;
  struct pollfd closed = {caller_socket, POLLIN, 0};
  if (getppid() != caller || (task_is_read && poll(&closed, 1, 0) > 0)) _exit(FF_HELPER_NO_CALLER);
}

/// Looks now and then whether somebody still waits for the result.
static void watch_caller(void) {
  const struct sigaction action = {.sa_handler = exit_without_caller, .sa_flags = SA_RESTART};
  sigaction(SIGALRM, &action, NULL);
  sigset_t alarm;
  sigemptyset(&alarm);
  sigaddset(&alarm, SIGALRM);
  sigprocmask(SIG_UNBLOCK, &alarm, NULL);  // the caller may have blocked it
  const struct itimerval period = {{0, 200000}, {0, 200000}};
  setitimer(ITIMER_REAL, &period, NULL);
}

int main(void) {
  caller = getppid();
  watch_caller();
  read_task();
  task_is_read = 1;
  if (find_plan()) answer(FF_PLAN, gplan_ops, gnum_plan_ops);
  answer(FF_EXHAUSTED, NULL, 0);
}
