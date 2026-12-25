// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

/// While it is positive, every use of the throwing `operator new` counts it down, and the one that reaches 0 throws
/// std::bad_alloc.
extern int allocations_left;
