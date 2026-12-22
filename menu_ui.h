#pragma once
#include <d3d11.h>
#include <imgui.h>
#include "menu_bridge.h"

// A menu-only renderer. It never uses the ESP device or game resources.
namespace RRMenu {
bool Initialize(ID3D11Device* device);
void Shutdown();
void Render(BR_Config& config);
void CancelCapture();
bool CapturingKey();
bool CaptureVirtualKey(int virtualKey);
bool EffectsEnabled();
bool ReducedMotion();
bool BrowsingSkins();
}
