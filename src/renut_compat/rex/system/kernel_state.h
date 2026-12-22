// Compatibility: the older REX_KERNEL_MEMORY() and rex::memory::Memory over 0.13's GuestAddressSpace. The address
// space comes from the guest thread (ThreadState) at the first call and is kept: the renderer's threads have no
// ThreadState, but they only translate addresses after the device was created on a guest thread.
#pragma once
#include <atomic>
#include <cstdint>

#include <rex/kernel/heap.h>
#include <rex/kernel/thread_state.h>
#include <rex/memory/mapped_ptr.h>
#include <rex/types.h>

namespace rex::memory {

using BaseHeap = ::rex::kernel::BaseHeap;
using ::rex::kernel::kMemoryAllocationCommit;
using ::rex::kernel::kMemoryAllocationReserve;
using ::rex::kernel::kMemoryProtectRead;
using ::rex::kernel::kMemoryProtectWrite;

class Memory {
 public:
  explicit Memory(::rex::kernel::GuestAddressSpace* s) : s_(s) {}
  u8* virtual_membase() const { return s_->GetVirtualMembase(); }
  u8* physical_membase() const { return s_->GetPhysicalMembase(); }
  template <typename T = u8*>
  T TranslateVirtual(u32 a) const { return s_->TranslateVirtual<T>(a); }
  template <typename T = u8*>
  T TranslatePhysical(u32 a) const { return s_->TranslatePhysical<T>(a); }
  u32 HostToGuestVirtual(const void* h) const { return s_->HostToGuestVirtual(h); }
  u32 GetPhysicalAddress(u32 a) const { return s_->GetPhysicalAddress(a); }
  BaseHeap* LookupHeapByType(bool physical, u32 page_size) { return s_->LookupHeapByType(physical, page_size); }
  BaseHeap* LookupHeap(u32 a) { return s_->LookupHeap(a); }
  ::rex::kernel::GuestAddressSpace* space() const { return s_; }

 private:
  ::rex::kernel::GuestAddressSpace* s_;
};

// The older rexglue marked CPU store "cards"; 0.13 has no such thing. No effect.
inline void MarkStoreCardsAt(u8*, u32, u32) {}

}  // namespace rex::memory

namespace nba_renut {
inline std::atomic<rex::memory::Memory*> g_memory{nullptr};
inline rex::memory::Memory* KernelMemory() {
  auto* m = g_memory.load(std::memory_order_acquire);
  if (m) [[likely]] return m;
  auto* ts = ::rex::kernel::ThreadState::Get();
  if (!ts || !ts->GetAddressSpace()) return nullptr;
  auto* fresh = new rex::memory::Memory(ts->GetAddressSpace());
  rex::memory::Memory* expected = nullptr;
  if (!g_memory.compare_exchange_strong(expected, fresh)) {
    delete fresh;
    return expected;
  }
  return fresh;
}
}  // namespace nba_renut

#define REX_KERNEL_MEMORY() (::nba_renut::KernelMemory())
