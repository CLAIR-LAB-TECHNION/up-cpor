// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/allocations.hpp"

#include <algorithm>
#include <cstdlib>
#include <new>

#if __has_include(<sanitizer/asan_interface.h>)
#include <sanitizer/asan_interface.h>
#else
#define ASAN_POISON_MEMORY_REGION(memory, size)
#define ASAN_UNPOISON_MEMORY_REGION(memory, size)
#endif

int allocations_left = 0;
std::size_t allocated_bytes = 0;
std::size_t reallocated_bytes = 0;

namespace {

constexpr std::size_t kHeader = alignof(std::max_align_t);  // before the memory, for its size
std::size_t bytes_ever = 0;                                 // that `operator new` has given, also those freed since

/// Whether an allocation is to fail.
bool fails() {
  if (allocations_left == 0) return false;
  --allocations_left;
  return allocations_left == 0;
}

}  // namespace

#ifndef __APPLE__
// The linker calls these two __wrap_realloc() and __real_realloc() (-Wl,--wrap=realloc).
extern "C" void* __real_realloc(void* memory, std::size_t size);   // NOLINT(bugprone-reserved-identifier)
extern "C" void* __wrap_realloc(void* memory, std::size_t size) {  // NOLINT(bugprone-reserved-identifier)
  reallocated_bytes += size;
  return fails() ? nullptr : __real_realloc(memory, size);
}
#endif

void* operator new(std::size_t size, const std::nothrow_t&) noexcept {
  void* const block = std::malloc(kHeader + size);
  if (!block) return nullptr;
  *static_cast<std::size_t*>(block) = size;
  ASAN_POISON_MEMORY_REGION(block, kHeader);  // so the address sanitizer sees a use of what is before the memory
  allocated_bytes += size;
  bytes_ever += size;
  return static_cast<char*>(block) + kHeader;
}

void* operator new(std::size_t size) {
  if (fails()) throw std::bad_alloc();
  if (void* memory = operator new(size, std::nothrow)) return memory;
  throw std::bad_alloc();
}

void operator delete(void* memory) noexcept {
  if (!memory) return;
  void* const block = static_cast<char*>(memory) - kHeader;
  ASAN_UNPOISON_MEMORY_REGION(block, kHeader);
  allocated_bytes -= *static_cast<std::size_t*>(block);
  std::free(block);
}
void operator delete(void* memory, std::size_t) noexcept { operator delete(memory); }

std::size_t longest_work(const std::function<void(cpor::Deadline&)>& computation) {
  std::size_t before = bytes_ever, longest = 0;
  const auto look = [&] {
    longest = std::max(longest, bytes_ever - before);
    before = bytes_ever;
  };
  cpor::Deadline deadline(look, cpor::Deadline::Clock::duration::zero());
  computation(deadline);
  look();
  return longest;
}
