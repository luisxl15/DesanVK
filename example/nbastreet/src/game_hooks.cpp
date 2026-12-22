// What the renderer needs to know about the game: whether a game is being played and how many steps the simulation has
// taken. NBA Street simulates in fixed steps of 1/59.94 s counted by the clock and draws an instant between two of
// them, so during a game the frame rate can go above 60 without speeding the game up.
#include <atomic>
#include <cstdint>
#include <cstring>

#include <rex/ppc/hook.h>

#include "desanvk/app.h"
#include "generated/default/nbastreet_funcs.h"

namespace {
std::atomic<bool> g_created{false}, g_running{false};
std::atomic<uint64_t> g_steps{0}, g_draws{0};
}  // namespace

REX_HOOK_RAW(sub_8218B858) {  // the game object's constructor
  __imp__sub_8218B858(ctx, base);
  g_created = true;
}
REX_HOOK_RAW(sub_8218BE70) {  // its destructor
  g_created = g_running = false;
  __imp__sub_8218BE70(ctx, base);
}
REX_HOOK_RAW(sub_821EE798) {  // one simulation step; with r4 = 0 it only updates, without adding to the game's count
  const bool advances = (ctx.r4.u32 & 0xFF) != 0;
  __imp__sub_821EE798(ctx, base);
  if (!g_created) return;
  g_running = true;
  if (advances) ++g_steps;
}

// Two defects in the game's own simulation end in a NaN camera (HUD visible, scene black) after some minutes.
// 1. Contact between players: the distances use x, y and z only, but the whole vector is scaled, so the meaningless
//    fourth component of a position grows with every contact until it overflows. This function (r4 = group,
//    r5 = player) runs for each player right after the step loads the positions: the component goes to 0 there.
REX_HOOK_RAW(sub_82248078) {
  std::memset(base + ctx.r4.u32 + (ctx.r5.u32 + 1) * 16 + 12, 0, 4);
  __imp__sub_82248078(ctx, base);
}
// 2. What a player looks at (r4 = list of 10 points of 48 bytes, r6 = the player's state): the state keeps the index
//    of the chosen point (+108) and copies its position (to +48) without checking that the point is still valid (+40).
//    An invalid one holds whatever was on the stack. It keeps its last good position here.
REX_HOOK_RAW(sub_82408E08) {
  const auto word = [base](uint32_t va) {
    uint32_t w;
    std::memcpy(&w, base + va, 4);
    return __builtin_bswap32(w);
  };
  const uint32_t list = ctx.r4.u32, state = ctx.r6.u32, i = word(state + 108);
  if (i < 10 && word(list + i * 48 + 40) == 0) std::memcpy(base + list + i * 48, base + state + 48, 16);
  for (uint32_t k = 0; k < 10; ++k) std::memset(base + list + k * 48 + 12, 0, 4);
  __imp__sub_82408E08(ctx, base);
}

void ConnectRenderer() {
  auto& p = desanvk::app::Get();
  p.frame_rate_is_free = [] { return g_running.load(std::memory_order_relaxed); };
  p.simulation_steps = [] { return g_steps.load(std::memory_order_relaxed); };
  p.count_draw = [] { g_draws.fetch_add(1, std::memory_order_relaxed); };
}
uint64_t DrawsSinceLastCall() { return g_draws.exchange(0); }
