// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>
#include <functional>

#include "util/deadline.hpp"

/// While it is positive, every use of the throwing `operator new` counts it down, and the one that reaches 0 throws
/// std::bad_alloc. So does every use of realloc() in our code and MiniSat's, except on macOS, and the one that reaches
/// 0 returns nothing.
extern int allocations_left;

/// The memory that is in use through `operator new`.
extern std::size_t allocated_bytes;

/// The sum of the sizes that realloc() was asked for by our code and MiniSat's. It stays 0 on macOS.
extern std::size_t reallocated_bytes;

/// The most memory that `computation` takes through `operator new`, freed or not, between two looks at the deadline. It
/// measures the work by which a time limit can be missed.
std::size_t longest_work(const std::function<void(cpor::Deadline&)>& computation);
