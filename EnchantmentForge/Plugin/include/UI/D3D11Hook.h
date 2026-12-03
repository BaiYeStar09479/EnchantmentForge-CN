#pragma once
#include <cstdint>

namespace EF::UI
{
    void InstallD3D11Hook(void* a_device, void* a_context, void* a_swapChain, void* a_hwnd);
    void TriggerHotkeyToggle();
    bool IsTypingInTextBox() noexcept;
    void ForwardKeyToImGui(std::uint32_t a_dikCode);
    void ForwardMouseWheelToImGui(float a_delta) noexcept;
    void ForwardMouseDeltaToImGui(float a_dx, float a_dy) noexcept;

    // Multiplier for every hard-coded pixel size in the UI (UI scale x font size ratio).
    float GetUIScale() noexcept;
}
