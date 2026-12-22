// Compatibility: only the Switch thread helpers Renut calls (no effect on PC and Android).
#pragma once
#include <rex/platform.h>
inline bool RexSwitchSetCurrentThreadPriorityOk(int) { return true; }
inline int RexSwitchCurrentCore() { return -1; }
inline bool RexSwitchSetCurrentThreadCore(int) { return true; }
