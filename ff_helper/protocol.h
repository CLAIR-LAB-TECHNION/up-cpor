// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <stdint.h>

/// The protocol between FfProcessPlanner and its helper program up-cpor-ff.
///
/// The standard input of the helper is a stream socket. The helper reads one task from it, writes one result to it and
/// exits with status 0. It exits early when the caller closes the socket or dies. Each of the two messages is a header
/// followed by int32 numbers, all in the byte order of the machine.
///
/// The numbers of a task, where a list is its length followed by its elements, all different:
///   the number of facts, the list of the initial facts, the list of the goal facts, the number of operators, and
///   for each operator the list of its preconditions, the number of its effects, and
///     for each effect the lists of its conditions, of the facts it adds and of the facts it deletes.
/// The numbers of a result are the operators of the plan.
typedef struct {
  int64_t numbers;
  int64_t effects;  // of all operators together
} FfTaskHeader;

typedef struct {
  int32_t outcome;
  int32_t numbers;
} FfResultHeader;

enum FfOutcome { FF_PLAN, FF_EXHAUSTED, FF_TOO_MANY_EFFECTS };

/// The exit status of the helper when it has not answered. Each belongs to one place in the helper, and none is a
/// status that a shell or a sanitizer uses.
enum FfHelperFailure {
  FF_HELPER_NO_MEMORY = 10,
  FF_HELPER_NO_TASK,         // the socket was closed before the task was complete
  FF_HELPER_MALFORMED_TASK,  // the numbers end inside a task
  FF_HELPER_NO_CALLER,       // the caller died, or closed the socket during the search
  FF_HELPER_NO_READER,       // the result could not be written
};
