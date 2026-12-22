// What the program calls to run the renderer. Implemented in integration.cpp.
#pragma once

namespace rex::gpu { class IGraphicsSystem; }

namespace desanvk {

bool Active();                                    // sa2_renderer = renut (the default); fixed at the first call
void Start(rex::gpu::IGraphicsSystem* graphics);  // in OnTitleLaunch: creates the device once the window exists
void Stop();                                      // first thing in OnStop

}  // namespace desanvk
