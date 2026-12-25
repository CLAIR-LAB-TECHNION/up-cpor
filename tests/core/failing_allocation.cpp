// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/failing_allocation.hpp"

#include <cstdlib>
#include <new>

int allocations_left = 0;

void* operator new(std::size_t size) {
  if (allocations_left > 0) {
    --allocations_left;
    if (allocations_left == 0) throw std::bad_alloc();
  }
  if (void* memory = std::malloc(size)) return memory;
  throw std::bad_alloc();
}

void* operator new(std::size_t size, const std::nothrow_t&) noexcept { return std::malloc(size); }

void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
