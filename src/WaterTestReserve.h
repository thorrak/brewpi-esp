#pragma once

#include <ArduinoJson.h>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <new>

namespace WaterTestReserve {
// JSON allocator for documents a Chill Test builds hours after it started.
//
// By then hours of BLE scanning, web requests and Wi-Fi traffic have fragmented
// the heap, and a fresh 1 KiB ArduinoJson pool page may no longer exist even
// though plenty of memory is free. A block taken at test start, while the heap
// is still healthy, serves those documents instead. The heap remains a fallback
// so an undersized reserve degrades to the old behavior rather than failing.
//
// Allocation is a bump pointer. A block is reclaimed only when it is the most
// recent one, or when every block has been released, which resets the arena.
// Attach and detach only while no block is outstanding.
class Allocator final : public ArduinoJson::Allocator {
  struct alignas(std::max_align_t) Header {
    size_t size;
  };

  unsigned char *begin_ = nullptr;
  size_t capacity_ = 0, used_ = 0, live_ = 0, last_ = SIZE_MAX, peak_ = 0, fallbacks_ = 0;

  void *carve(size_t size) {
    if (!begin_)
      return nullptr;
    constexpr size_t alignment = alignof(Header);
    const uintptr_t address = reinterpret_cast<uintptr_t>(begin_) + used_;
    const size_t padding = (alignment - address % alignment) % alignment;
    if (used_ > capacity_ || padding > capacity_ - used_ || sizeof(Header) > capacity_ - used_ - padding ||
        size > capacity_ - used_ - padding - sizeof(Header))
      return nullptr;
    last_ = used_ + padding;
    auto *header = new (begin_ + last_) Header{size};
    used_ = last_ + sizeof(Header) + size;
    if (used_ > peak_)
      peak_ = used_;
    ++live_;
    return header + 1;
  }
  Header *header(void *block) const { return static_cast<Header *>(block) - 1; }
  bool isLast(void *block) const {
    return last_ != SIZE_MAX && reinterpret_cast<unsigned char *>(header(block)) == begin_ + last_;
  }

public:
  bool owns(const void *block) const {
    const auto *p = static_cast<const unsigned char *>(block);
    return begin_ && p >= begin_ && p < begin_ + capacity_;
  }
  bool attach(void *memory, size_t capacity) {
    if (begin_ || live_ || !memory)
      return false;
    begin_ = static_cast<unsigned char *>(memory);
    capacity_ = capacity;
    used_ = live_ = peak_ = fallbacks_ = 0;
    last_ = SIZE_MAX;
    return true;
  }
  // Returns the reserved block for the caller to free, or nullptr if a document
  // still refers to it (it then stays attached and keeps serving that document).
  void *detach() {
    if (live_)
      return nullptr;
    void *memory = begin_;
    begin_ = nullptr;
    capacity_ = used_ = 0;
    last_ = SIZE_MAX;
    return memory;
  }
  bool attached() const { return begin_ != nullptr; }
  size_t peak() const { return peak_; }
  size_t fallbacks() const { return fallbacks_; }

  void *allocate(size_t size) override {
    if (void *block = carve(size))
      return block;
    if (begin_)
      ++fallbacks_;
    return std::malloc(size);
  }
  void deallocate(void *block) override {
    if (!block)
      return;
    if (!owns(block)) {
      std::free(block);
      return;
    }
    if (isLast(block)) {
      used_ = last_;
      last_ = SIZE_MAX;
    }
    if (--live_ == 0) {
      used_ = 0;
      last_ = SIZE_MAX;
    }
  }
  void *reallocate(void *block, size_t size) override {
    if (!block)
      return allocate(size);
    if (!owns(block))
      return std::realloc(block, size);
    const size_t previous = header(block)->size;
    if (isLast(block)) {
      const size_t start = last_ + sizeof(Header);
      if (size <= capacity_ - start) {
        header(block)->size = size;
        used_ = start + size;
        if (used_ > peak_)
          peak_ = used_;
        return block;
      }
    } else if (size <= previous)
      return block;
    void *replacement = allocate(size);
    if (!replacement)
      return nullptr;
    std::memcpy(replacement, block, previous < size ? previous : size);
    deallocate(block);
    return replacement;
  }
};
} // namespace WaterTestReserve
