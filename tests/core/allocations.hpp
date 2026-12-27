// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <cstddef>

/// While it is positive, every use of the throwing `operator new` counts it down, and the one that reaches 0 throws
/// std::bad_alloc. So does every use of realloc() in our code and MiniSat's, except on macOS, and the one that reaches
/// 0 returns nothing.
extern int allocations_left;

/// The memory that is in use through `operator new`.
extern std::size_t allocated_bytes;
