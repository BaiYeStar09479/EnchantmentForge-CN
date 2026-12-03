// ===========================================================================
// D3D11Hook.cpp
// Standalone DirectX 11 Present + Win32 WndProc hook for rendering the
// Enchantment Forge Dear ImGui window directly in Skyrim SE / AE.
// Includes DirectInput scan-code-to-Unicode character translation,
// DirectInput mouse wheel forwarding, and DirectInput MouseMoveEvent
// cursor tracking so the cursor never gets stuck after Alt-Tabbing.
// ===========================================================================

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>

#include <mutex>
#include <vector>
#include <atomic>
#include <algorithm>
#include <string>
#include <cctype>

#include <spdlog/spdlog.h>

#include "UI/D3D11Hook.h"
#include "UI/ForgeWindow.h"
#include "State/ForgeState.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace EF::UI
{
    namespace
    {
        using PresentFn = HRESULT(__stdcall*)(IDXGISwapChain*, UINT, UINT);

        ID3D11Device*           g_device      = nullptr;
        ID3D11DeviceContext*    g_context     = nullptr;
        IDXGISwapChain*         g_swapChain   = nullptr;
        ID3D11RenderTargetView* g_rtv         = nullptr;
        HWND                    g_hwnd        = nullptr;
        WNDPROC                 g_origWndProc = nullptr;
        PresentFn               g_origPresent = nullptr;
        bool                    g_initialized = false;
        ULONGLONG               g_lastToggle  = 0;
        std::atomic<ULONGLONG>  g_wndprocToggleAt{ 0 }; // fallback toggle waiting to be confirmed

        std::atomic<bool>       g_wantTextInput{ false };
        std::mutex              g_charMutex;
        std::vector<wchar_t>    g_pendingChars;
        float                   g_pendingWheel   = 0.0f;
        float                   g_pendingMouseDX = 0.0f;
        float                   g_pendingMouseDY = 0.0f;
        float                   g_cursorX        = -1.0f;
        float                   g_cursorY        = -1.0f;
        POINT                   g_lastOsPt       = { -1, -1 };
        float                   g_uiScale        = 1.0f;

        bool EqualsIgnoreCaseAscii(const std::string& a, const char* b)
        {
            std::size_t n = std::char_traits<char>::length(b);
            if (a.size() != n) return false;
            for (std::size_t i = 0; i < n; ++i)
                if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
                    return false;
            return true;
        }

        // Loads the configured font at the configured scale and scales ImGui's paddings/spacings.
        void SetupFontsAndScale()
        {
            const auto& cfg = EF::ForgeState::Get().config;

            float scale = cfg.uiScale;
            if (scale <= 0.0f)
            {
                // Auto: 1.0 at 1080p, 1.33 at 1440p, 2.0 at 4K
                RECT rc{};
                float height = 1080.0f;
                if (g_hwnd && GetClientRect(g_hwnd, &rc) && (rc.bottom - rc.top) > 0)
                    height = static_cast<float>(rc.bottom - rc.top);
                scale = std::clamp(height / 1080.0f, 1.0f, 3.0f);
            }

            ImGuiIO& io = ImGui::GetIO();
            io.Fonts->Clear();

            std::string fontPath = cfg.fontFile;
            if (EqualsIgnoreCaseAscii(fontPath, "auto"))
            {
                char winDir[MAX_PATH] = {};
                if (GetWindowsDirectoryA(winDir, MAX_PATH) > 0)
                    fontPath = std::string(winDir) + "\\Fonts\\segoeui.ttf";
                else
                    fontPath = "default";
            }

            ImFont* font = nullptr;
            float   basePx = 13.0f; // ProggyClean's native size
            if (!EqualsIgnoreCaseAscii(fontPath, "default") && GetFileAttributesA(fontPath.c_str()) != INVALID_FILE_ATTRIBUTES)
            {
                font = io.Fonts->AddFontFromFileTTF(fontPath.c_str(), cfg.fontSize * scale, nullptr, io.Fonts->GetGlyphRangesChineseFull());
                if (font)
                    basePx = cfg.fontSize;
            }
            if (!font)
            {
                ImFontConfig fc;
                fc.SizePixels = 13.0f * scale;
                io.Fonts->AddFontDefault(&fc);
                basePx = 13.0f;
            }

            ImGui::GetStyle().ScaleAllSizes(scale);

            // Hard-coded widths in ForgeWindow were tuned for 13px text, so grow them with the font too.
            g_uiScale = scale * (basePx / 13.0f);
            spdlog::info("[EF] UI scale {:.2f}, font '{}', layout factor {:.2f}", scale, font ? fontPath : std::string("ProggyClean"), g_uiScale);
        }

        // A render target for the CURRENT back buffer, made every frame: a cached one breaks as soon as the
        // swap chain is resized / recreated (alt-tab, display mode change, ENB, upscalers, frame generation).
        void EnsureRenderTarget(IDXGISwapChain* a_swapChain)
        {
            if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
            if (!g_device || !a_swapChain) return;

            ID3D11Texture2D* backBuffer = nullptr;
            if (SUCCEEDED(a_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer))) && backBuffer)
            {
                g_device->CreateRenderTargetView(backBuffer, nullptr, &g_rtv);
                backBuffer->Release();
            }
        }

        // The Present vtable is shared by every swap chain in the process: only draw on the game's own.
        // A swap chain on the game's device that doesn't show in the game window (another overlay's or frame
        // generation's own buffers) is skipped: drawing there is invisible and would keep the controls taken.
        bool AcceptSwapChain(IDXGISwapChain* a_swapChain)
        {
            if (!a_swapChain) return false;
            if (a_swapChain == g_swapChain) return true;

            ID3D11Device* dev = nullptr;
            if (FAILED(a_swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&dev))) || !dev) return false;
            const bool sameDevice = (dev == g_device);
            dev->Release();
            if (!sameDevice) return false;

            DXGI_SWAP_CHAIN_DESC desc{};
            if (FAILED(a_swapChain->GetDesc(&desc))) return false;
            if (desc.OutputWindow == g_hwnd)
            {
                spdlog::info("[EF] Game swap chain changed, following the new one.");
                g_swapChain = a_swapChain;
                return true;
            }
            static bool s_loggedForeign = false;
            if (!s_loggedForeign)
            {
                s_loggedForeign = true;
                spdlog::info("[EF] Ignoring a swap chain that doesn't present to the game window ({}x{}).",
                             desc.BufferDesc.Width, desc.BufferDesc.Height);
            }
            return false;
        }

        LRESULT CALLBACK WndProcHook(HWND a_hwnd, UINT a_msg, WPARAM a_wParam, LPARAM a_lParam)
        {
            // Always forward focus/activation events so ImGui never gets wedged on Alt-Tab
            if (g_initialized && (a_msg == WM_ACTIVATE || a_msg == WM_ACTIVATEAPP ||
                                  a_msg == WM_SETFOCUS || a_msg == WM_KILLFOCUS))
            {
                ImGui_ImplWin32_WndProcHandler(a_hwnd, a_msg, a_wParam, a_lParam);
                ClipCursor(nullptr);
            }

            // Fallback only: the toggle key normally arrives through the game's input events
            // (HotkeyManager), where Hotkey Central's live remaps apply and Shift / Ctrl / Alt
            // combinations are left to other mods. 1.2.0 also opened the forge here on the raw
            // key, which ignored both. Now this path is used only when the game hasn't sent
            // input events for 2 seconds, and never with a modifier held.
            const bool modifierHeld = ((GetAsyncKeyState(VK_SHIFT) | GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000) != 0;
            if (a_msg == WM_KEYDOWN && (a_lParam & 0x40000000) == 0 && !modifierHeld)
            {
                UINT scanCode = (a_lParam >> 16) & 0xFF;
                if ((a_lParam & 0x01000000) != 0)
                {
                    scanCode |= 0x80; // Extended DirectInput key (Insert, Home, Delete, PageUp, etc.)
                }
                const std::uint32_t toggleKey = EF::ForgeState::Get().toggleKeyDIK.load(std::memory_order_relaxed);
                if (scanCode == toggleKey || (toggleKey == 0x0D && a_wParam == VK_OEM_PLUS))
                {
                    if (!IsTypingInTextBox())
                    {
                        // checked 150 ms later in PresentHook: skipped if the game's input events arrived
                        g_wndprocToggleAt.store(GetTickCount64(), std::memory_order_relaxed);
                        return 0;
                    }
                }
            }

            if (g_initialized && EF::ForgeState::Get().menuOpen.load(std::memory_order_relaxed))
            {
                // Ignore WM_CHAR here because ForwardKeyToImGui translates DirectInput keys
                // directly (avoiding duplicate characters if a mod enables TranslateMessage)
                if (a_msg != WM_CHAR)
                {
                    ImGui_ImplWin32_WndProcHandler(a_hwnd, a_msg, a_wParam, a_lParam);
                }

                if (ImGui::GetCurrentContext())
                {
                    const auto& io = ImGui::GetIO();
                    if (io.WantCaptureMouse)
                    {
                        switch (a_msg)
                        {
                        case WM_LBUTTONDOWN:
                        case WM_LBUTTONUP:
                        case WM_LBUTTONDBLCLK:
                        case WM_RBUTTONDOWN:
                        case WM_RBUTTONUP:
                        case WM_MBUTTONDOWN:
                        case WM_MBUTTONUP:
                        case WM_MOUSEWHEEL:
                        case WM_MOUSEMOVE:
                            return 0;
                        default:
                            break;
                        }
                    }
                    if (io.WantCaptureKeyboard || io.WantTextInput)
                    {
                        switch (a_msg)
                        {
                        case WM_KEYDOWN:
                        case WM_KEYUP:
                        case WM_CHAR:
                        case WM_SYSKEYDOWN:
                        case WM_SYSKEYUP:
                            return 0;
                        default:
                            break;
                        }
                    }
                }
            }

            return CallWindowProcA(g_origWndProc, a_hwnd, a_msg, a_wParam, a_lParam);
        }

        HRESULT __stdcall PresentHook(IDXGISwapChain* a_swapChain, UINT a_syncInterval, UINT a_flags)
        {
            // WndProc fallback toggle: only if, 150 ms after the key press, the game delivered
            // no input events at all (the normal path, which also handled or ignored the key).
            if (const ULONGLONG at = g_wndprocToggleAt.load(std::memory_order_relaxed); at != 0)
            {
                const ULONGLONG now = GetTickCount64();
                if (now - at >= 150)
                {
                    g_wndprocToggleAt.store(0, std::memory_order_relaxed);
                    const bool sinkSawInput = EF::ForgeState::Get().lastSinkInputTick.load(std::memory_order_relaxed) >= at;
                    if (!sinkSawInput && g_lastToggle < at)
                    {
                        TriggerHotkeyToggle();
                    }
                }
            }

            if (g_initialized && EF::ForgeState::Get().menuOpen.load(std::memory_order_relaxed) && AcceptSwapChain(a_swapChain))
            {
                EnsureRenderTarget(a_swapChain);
                ClipCursor(nullptr);

                ImGui_ImplDX11_NewFrame();
                ImGui_ImplWin32_NewFrame();

                ImGuiIO& io = ImGui::GetIO();
                io.MouseDrawCursor = true;

                const float maxW = io.DisplaySize.x > 0.f ? io.DisplaySize.x : 1920.f;
                const float maxH = io.DisplaySize.y > 0.f ? io.DisplaySize.y : 1080.f;

                if (g_cursorX < 0.f || g_cursorY < 0.f)
                {
                    g_cursorX = maxW * 0.5f;
                    g_cursorY = maxH * 0.5f;
                }

                // Drain queued Unicode characters, Mouse Wheel, and DirectInput MouseMove deltas
                float dx = 0.0f;
                float dy = 0.0f;
                {
                    std::lock_guard lock(g_charMutex);
                    for (wchar_t ch : g_pendingChars)
                    {
                        io.AddInputCharacterUTF16(ch);
                    }
                    g_pendingChars.clear();

                    if (g_pendingWheel != 0.0f)
                    {
                        io.AddMouseWheelEvent(0.0f, g_pendingWheel);
                        g_pendingWheel = 0.0f;
                    }

                    dx = g_pendingMouseDX;
                    dy = g_pendingMouseDY;
                    g_pendingMouseDX = 0.0f;
                    g_pendingMouseDY = 0.0f;
                }

                // Update virtual cursor from DirectInput deltas (works even when OS cursor is locked after Alt-Tab!)
                if (dx != 0.0f || dy != 0.0f)
                {
                    g_cursorX = std::clamp(g_cursorX + dx, 0.0f, maxW - 1.0f);
                    g_cursorY = std::clamp(g_cursorY + dy, 0.0f, maxH - 1.0f);

                    // Keep the OS cursor synced so ImGui_ImplWin32_UpdateMouseData never snaps it back
                    if (g_hwnd && GetForegroundWindow() == g_hwnd)
                    {
                        POINT clientPt{ static_cast<LONG>(g_cursorX), static_cast<LONG>(g_cursorY) };
                        if (ClientToScreen(g_hwnd, &clientPt))
                        {
                            SetCursorPos(clientPt.x, clientPt.y);
                            g_lastOsPt = clientPt;
                        }
                    }
                }
                else if (g_hwnd)
                {
                    // If DirectInput didn't send deltas this frame, check if the Win32 OS cursor moved naturally
                    POINT osPt{};
                    if (GetCursorPos(&osPt) && (osPt.x != g_lastOsPt.x || osPt.y != g_lastOsPt.y))
                    {
                        g_lastOsPt = osPt;
                        POINT clientPt = osPt;
                        if (ScreenToClient(g_hwnd, &clientPt))
                        {
                            // Ignore (0,0) corner locks that Skyrim/DirectInput sometimes applies on Alt-Tab
                            if (clientPt.x > 2 || clientPt.y > 2)
                            {
                                g_cursorX = std::clamp(static_cast<float>(clientPt.x), 0.0f, maxW - 1.0f);
                                g_cursorY = std::clamp(static_cast<float>(clientPt.y), 0.0f, maxH - 1.0f);
                            }
                        }
                    }
                }

                // Explicitly feed our tracked cursor position to ImGui after ImGui_ImplWin32_NewFrame
                io.AddMousePosEvent(g_cursorX, g_cursorY);

                // Ensure mouse clicks and text editing keys work even when DirectInput captures input
                io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
                io.AddMouseButtonEvent(1, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);

                io.AddKeyEvent(ImGuiKey_Backspace,  (GetAsyncKeyState(VK_BACK)   & 0x8000) != 0);
                io.AddKeyEvent(ImGuiKey_Delete,     (GetAsyncKeyState(VK_DELETE) & 0x8000) != 0);
                io.AddKeyEvent(ImGuiKey_LeftArrow,  (GetAsyncKeyState(VK_LEFT)   & 0x8000) != 0);
                io.AddKeyEvent(ImGuiKey_RightArrow, (GetAsyncKeyState(VK_RIGHT)  & 0x8000) != 0);
                io.AddKeyEvent(ImGuiKey_Home,       (GetAsyncKeyState(VK_HOME)   & 0x8000) != 0);
                io.AddKeyEvent(ImGuiKey_End,        (GetAsyncKeyState(VK_END)    & 0x8000) != 0);
                io.AddKeyEvent(ImGuiKey_Enter,      (GetAsyncKeyState(VK_RETURN) & 0x8000) != 0);

                ImGui::NewFrame();

                EF::UI::Render();

                g_wantTextInput.store(io.WantTextInput, std::memory_order_relaxed);

                ImGui::Render();

                if (g_rtv)
                {
                    g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
                    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
                    EF::ForgeState::Get().lastOverlayFrameMs.store(GetTickCount64(), std::memory_order_relaxed);
                }
            }
            else if (g_initialized && ImGui::GetCurrentContext())
            {
                ImGui::GetIO().MouseDrawCursor = false;
                g_wantTextInput.store(false, std::memory_order_relaxed);
            }

            return g_origPresent(a_swapChain, a_syncInterval, a_flags);
        }
    } // namespace

    bool IsTypingInTextBox() noexcept
    {
        return EF::ForgeState::Get().menuOpen.load(std::memory_order_relaxed) &&
               g_wantTextInput.load(std::memory_order_relaxed);
    }

    void ForwardMouseWheelToImGui(float a_delta) noexcept
    {
        if (!g_initialized) return;
        std::lock_guard lock(g_charMutex);
        g_pendingWheel += a_delta;
    }

    void ForwardMouseDeltaToImGui(float a_dx, float a_dy) noexcept
    {
        if (!g_initialized) return;
        std::lock_guard lock(g_charMutex);
        g_pendingMouseDX += a_dx;
        g_pendingMouseDY += a_dy;
    }

    void ForwardKeyToImGui(std::uint32_t a_dikCode)
    {
        if (!g_initialized) return;

        // Ignore Escape, Backspace, Return, Arrow keys here (handled via AddKeyEvent)
        if (a_dikCode == 0x01 || a_dikCode == 0x0E || a_dikCode == 0x1C || a_dikCode == 0x9C ||
            a_dikCode >= 0xC7)
        {
            return;
        }

        HKL layout = GetKeyboardLayout(0);
        UINT vk = MapVirtualKeyExW(a_dikCode, MAPVK_VSC_TO_VK_EX, layout);
        if (vk == 0) return;

        BYTE kbState[256] = {};
        if ((GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0) kbState[VK_SHIFT]   = 0x80;
        if ((GetAsyncKeyState(VK_LSHIFT)  & 0x8000) != 0) kbState[VK_LSHIFT]  = 0x80;
        if ((GetAsyncKeyState(VK_RSHIFT)  & 0x8000) != 0) kbState[VK_RSHIFT]  = 0x80;
        if ((GetKeyState(VK_CAPITAL)      & 0x0001) != 0) kbState[VK_CAPITAL] = 0x01;

        wchar_t wbuf[4] = {};
        int res = ToUnicodeEx(vk, a_dikCode, kbState, wbuf, 4, 0, layout);
        if (res > 0 && wbuf[0] >= 0x20)
        {
            std::lock_guard lock(g_charMutex);
            for (int i = 0; i < res; ++i)
            {
                g_pendingChars.push_back(wbuf[i]);
            }
        }
    }

    void TriggerHotkeyToggle()
    {
        ULONGLONG now = GetTickCount64();
        if (now - g_lastToggle < 250)
        {
            return; // 250ms debounce
        }
        g_lastToggle = now;

        auto& state = EF::ForgeState::Get();
        bool next   = !state.menuOpen.load(std::memory_order_relaxed);
        if (next) state.menuOpenedAtMs.store(GetTickCount64(), std::memory_order_relaxed);
        state.menuOpen.store(next, std::memory_order_relaxed);
        if (!next)
        {
            g_wantTextInput.store(false, std::memory_order_relaxed);
            std::lock_guard lock(g_charMutex);
            g_pendingChars.clear();
            g_pendingWheel   = 0.0f;
            g_pendingMouseDX = 0.0f;
            g_pendingMouseDY = 0.0f;
        }
        else
        {
            state.pendingRefreshEquipped = true;
            state.pendingResourceRefresh = true;
        }
    }

    float GetUIScale() noexcept
    {
        return g_uiScale;
    }

    void InstallD3D11Hook(void* a_device, void* a_context, void* a_swapChain, void* a_hwnd)
    {
        if (g_initialized || !a_device || !a_context || !a_swapChain || !a_hwnd)
        {
            return;
        }

        g_device    = static_cast<ID3D11Device*>(a_device);
        g_context   = static_cast<ID3D11DeviceContext*>(a_context);
        g_swapChain = static_cast<IDXGISwapChain*>(a_swapChain);
        g_hwnd      = static_cast<HWND>(a_hwnd);

        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
        io.IniFilename = "Data/SKSE/Plugins/EnchantmentForge_ImGui.ini";

        SetupFontsAndScale();

        ImGui_ImplWin32_Init(g_hwnd);
        ImGui_ImplDX11_Init(g_device, g_context);

        EnsureRenderTarget(g_swapChain);

        g_origWndProc = reinterpret_cast<WNDPROC>(
            SetWindowLongPtrA(g_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcHook)));

        void** vtable = *reinterpret_cast<void***>(g_swapChain);
        g_origPresent = reinterpret_cast<PresentFn>(vtable[8]);

        DWORD oldProtect = 0;
        if (VirtualProtect(&vtable[8], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProtect))
        {
            vtable[8] = reinterpret_cast<void*>(&PresentHook);
            VirtualProtect(&vtable[8], sizeof(void*), oldProtect, &oldProtect);
        }

        g_initialized = true;
    }

} // namespace EF::UI
