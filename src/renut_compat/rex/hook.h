// Compatibility: the older rexglue's hooks over 0.13. The conversion names are swapped between the two: the older
// HostToGuestFunction<F>(ctx, base) is 0.13's GuestToHostThunk<F> (the guest calls a C++ function), and the older
// GuestToHostFunction<R>(func, args...) is HostToGuestCall<R> (C++ calls a guest function).
#pragma once
#include <rex/ppc/hook.h>
#include <rex/ppc/call.h>
#include <rex/kernel/title_runtime.h>

namespace rex::ppc {
template <auto F>
inline void HostToGuestFunction(PPCContext& ctx, u8* base) {
  GuestToHostThunk<F>(ctx, base);
}
template <typename R, typename... A>
inline R GuestToHostFunction(PPCFunc* func, A&&... args) {
  return HostToGuestCall<R>(func, std::forward<A>(args)...);
}
}  // namespace rex::ppc

namespace rex::runtime {
inline PPCFunc* ResolveIndirectFunction(u32 address) {
  auto* rt = ::rex::kernel::GetProcessRuntime();
  if (!rt) return nullptr;
  auto r = rt->FindFunction(address);
  return r ? *r : nullptr;
}
}  // namespace rex::runtime
