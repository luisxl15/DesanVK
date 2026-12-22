// Stand-in for o1heap (SDK 0.13 does not ship it): the same API Renut uses (guest_records.cpp). A free list ordered by
// address, first block that fits, merged with its neighbours when freed. Not thread-safe; the caller holds a mutex.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

struct O1HeapInstance {
  struct Block {
    size_t size;  // bytes of the block, header included
    Block* next;  // free blocks only
  };
  Block* free_list;
  uint8_t* begin;
  uint8_t* end;
};

namespace nba_o1heap {
constexpr size_t kAlign = 16;
constexpr size_t kHeader = kAlign;  // the header takes a whole alignment unit
inline size_t Round(size_t v) { return (v + kAlign - 1) & ~(kAlign - 1); }
}  // namespace nba_o1heap

inline O1HeapInstance* o1heapInit(void* base, size_t size) {
  using namespace nba_o1heap;
  if (!base || size < 4 * kAlign) return nullptr;
  auto* p = static_cast<uint8_t*>(base);
  uint8_t* aligned = reinterpret_cast<uint8_t*>(Round(reinterpret_cast<uintptr_t>(p)));
  auto* heap = reinterpret_cast<O1HeapInstance*>(aligned);
  uint8_t* first = aligned + Round(sizeof(O1HeapInstance));
  uint8_t* end = p + size;
  if (first + 2 * kAlign > end) return nullptr;
  heap->begin = first;
  heap->end = end;
  auto* b = reinterpret_cast<O1HeapInstance::Block*>(first);
  b->size = static_cast<size_t>(end - first) & ~(kAlign - 1);
  b->next = nullptr;
  heap->free_list = b;
  return heap;
}

inline void* o1heapAllocate(O1HeapInstance* heap, size_t amount) {
  using namespace nba_o1heap;
  if (!heap || !amount) return nullptr;
  size_t need = Round(amount) + kHeader;
  O1HeapInstance::Block** link = &heap->free_list;
  for (auto* b = heap->free_list; b; link = &b->next, b = b->next) {
    if (b->size < need) continue;
    if (b->size - need >= kHeader + kAlign) {  // divide: o resto continua livre
      auto* rest = reinterpret_cast<O1HeapInstance::Block*>(reinterpret_cast<uint8_t*>(b) + need);
      rest->size = b->size - need;
      rest->next = b->next;
      *link = rest;
      b->size = need;
    } else {
      *link = b->next;
    }
    return reinterpret_cast<uint8_t*>(b) + kHeader;
  }
  return nullptr;
}

inline void o1heapFree(O1HeapInstance* heap, void* pointer) {
  using namespace nba_o1heap;
  if (!heap || !pointer) return;
  auto* b = reinterpret_cast<O1HeapInstance::Block*>(static_cast<uint8_t*>(pointer) - kHeader);
  O1HeapInstance::Block* prev = nullptr;
  O1HeapInstance::Block* cur = heap->free_list;
  while (cur && cur < b) {
    prev = cur;
    cur = cur->next;
  }
  b->next = cur;
  if (prev) prev->next = b; else heap->free_list = b;
  // merge with the next one
  if (cur && reinterpret_cast<uint8_t*>(b) + b->size == reinterpret_cast<uint8_t*>(cur)) {
    b->size += cur->size;
    b->next = cur->next;
  }
  // merge with the previous one
  if (prev && reinterpret_cast<uint8_t*>(prev) + prev->size == reinterpret_cast<uint8_t*>(b)) {
    prev->size += b->size;
    prev->next = b->next;
  }
}
