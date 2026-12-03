// SMFCompat.h - lets a mod's existing Dear ImGui window be compiled a second time as an SKSE Menu Framework page.
// by soliqt. Use it in ONE source file per mod (the page file), like this:
//
//   #include <RE/Skyrim.h> / <SKSE/SKSE.h> / std headers / the mod's own headers   (everything the window uses)
//   #define IMGUI_DISABLE            // the real imgui.h becomes empty in this file
//   #include "SMFCompat.h"
//   namespace MyPage {
//       SMF_COMPAT_PAGE_SCOPE        // ImGui:: -> the framework, ImVec2 / enums -> the framework's
//       namespace ModNs { using namespace ::ModNs; }
//   #include "UI/Window.cpp"         // the same window code, now drawing into the framework's page
//   }
//
// What it bridges (the framework's ImGui is a C-style binding of Dear ImGui):
//  - Begin / End and SetNextWindow* are no-ops: the page already is the window.
//  - Functions that return ImVec2 (GetContentRegionAvail, CalcTextSize...) return by value again.
//  - GetIO / GetStyle return references again.
//  - ImDrawList and ImGuiListClipper get their member functions back.
// Requires C++20 (aggregate init with parentheses: ImVec2(1, 2) on the framework's plain structs).
#pragma once
#define SMF_COMPAT_PAGE 1  // window sources can #ifndef out parts the page must not compile

#ifndef IMGUI_DISABLE
#error "Define IMGUI_DISABLE before including SMFCompat.h (and include the real imgui.h nowhere in this file)."
#endif

#include <windows.h>
#include <atomic>
#include <cassert>
#include <cfloat>
#include <codecvt>
#include <cstdarg>
#include <cstdio>
#include <filesystem>
#include <locale>
#include <string>

// The header calls GetModuleHandle(L"...") and assumes a UNICODE build.
#pragma push_macro("GetModuleHandle")
#undef GetModuleHandle
#define GetModuleHandle GetModuleHandleW
namespace SMF
{
#include "SKSEMenuFramework.h"
}
#pragma pop_macro("GetModuleHandle")

#ifndef IM_COL32
#define IM_COL32_R_SHIFT 0
#define IM_COL32_G_SHIFT 8
#define IM_COL32_B_SHIFT 16
#define IM_COL32_A_SHIFT 24
#define IM_COL32(R, G, B, A) (((ImU32)(A) << IM_COL32_A_SHIFT) | ((ImU32)(B) << IM_COL32_B_SHIFT) | ((ImU32)(G) << IM_COL32_G_SHIFT) | ((ImU32)(R) << IM_COL32_R_SHIFT))
#define IM_COL32_WHITE IM_COL32(255, 255, 255, 255)
#define IM_COL32_BLACK IM_COL32(0, 0, 0, 255)
#endif
#ifndef IM_ARRAYSIZE
#define IM_ARRAYSIZE(_ARR) ((int)(sizeof(_ARR) / sizeof(*(_ARR))))
#endif

namespace SMF
{
    // Names that changed between the framework's ImGui and the one the mods bundle (1.91).
    inline constexpr int ImGuiChildFlags_Borders = ImGuiChildFlags_Border;
    inline constexpr int ImGuiCol_TabSelected = ImGuiCol_TabActive;
    inline constexpr int ImGuiCol_TabSelectedOverline = ImGuiCol_TabActive;  // no such colour before 1.90.9
}

namespace SMFC
{
    using ::SMF::ImVec2;
    using ::SMF::ImVec4;
    using ::SMF::ImU32;

    // ImDrawList with member functions, wrapping the framework's draw list.
    struct DrawList
    {
        ::SMF::ImDrawList* p = nullptr;
        void AddLine(const ImVec2& a, const ImVec2& b, ImU32 col, float thickness = 1.0f) { ::SMF::ImGui::ImDrawListManager::AddLine(p, a, b, col, thickness); }
        void AddRect(const ImVec2& a, const ImVec2& b, ImU32 col, float rounding = 0.0f, int flags = 0, float thickness = 1.0f) { ::SMF::ImGui::ImDrawListManager::AddRect(p, a, b, col, rounding, flags, thickness); }
        void AddRectFilled(const ImVec2& a, const ImVec2& b, ImU32 col, float rounding = 0.0f, int flags = 0) { ::SMF::ImGui::ImDrawListManager::AddRectFilled(p, a, b, col, rounding, flags); }
        void AddText(const ImVec2& pos, ImU32 col, const char* text, const char* end = nullptr) { ::SMF::ImGui::ImDrawListManager::AddText_Vec2(p, pos, col, text, end); }
        void AddCircleFilled(const ImVec2& c, float r, ImU32 col, int segments = 0) { ::SMF::ImGui::ImDrawListManager::AddCircleFilled(p, c, r, col, segments); }
    };

    // ImGuiListClipper with member functions (created / destroyed through the framework).
    struct ListClipper
    {
        ::SMF::ImGuiListClipper* c = nullptr;
        int DisplayStart = 0;
        int DisplayEnd = 0;
        ListClipper() { c = ::SMF::ImGui::ImGuiListClipperManager::Create(); }
        ~ListClipper() { if (c) ::SMF::ImGui::ImGuiListClipperManager::Destroy(c); }
        ListClipper(const ListClipper&) = delete;
        ListClipper& operator=(const ListClipper&) = delete;
        void Begin(int items, float itemHeight = -1.0f) { ::SMF::ImGui::ImGuiListClipperManager::Begin(c, items, itemHeight); }
        void End() { ::SMF::ImGui::ImGuiListClipperManager::End(c); }
        bool Step()
        {
            bool more = ::SMF::ImGui::ImGuiListClipperManager::Step(c);
            DisplayStart = c->DisplayStart;
            DisplayEnd = c->DisplayEnd;
            return more;
        }
    };

    namespace ImGui
    {
        using namespace ::SMF::ImGui;

        // ---- the page is the window
        // p_open is left untouched: window code often writes it back to its own "menu open" flag,
        // and the page must never switch the mod's native window on (it would take the controls).
        inline bool Begin(const char*, bool* = nullptr, int = 0) { return true; }
        inline void End() {}
        inline void SetNextWindowSize(const ImVec2&, int = 0) {}
        inline void SetNextWindowPos(const ImVec2&, int = 0, const ImVec2& = ImVec2(0, 0)) {}
        inline void SetNextWindowSizeConstraints(const ImVec2&, const ImVec2&, void* = nullptr, void* = nullptr) {}
        inline void SetNextWindowFocus() {}
        inline void SetNextWindowBgAlpha(float) {}
        inline void SetWindowSize(const ImVec2&, int = 0) {}
        inline void SetWindowPos(const ImVec2&, int = 0) {}

        // ---- by value / by reference again
        inline ::SMF::ImGuiIO& GetIO() { return *::SMF::ImGui::GetIO(); }
        inline ::SMF::ImGuiStyle& GetStyle() { return *::SMF::ImGui::GetStyle(); }
        inline ImVec2 GetContentRegionAvail() { ImVec2 v{}; ::SMF::ImGui::GetContentRegionAvail(&v); return v; }
        inline ImVec2 CalcTextSize(const char* text, const char* end = nullptr, bool hideAfterHash = false, float wrap = -1.0f)
        {
            ImVec2 v{};
            ::SMF::ImGui::CalcTextSize(&v, text, end, hideAfterHash, wrap);
            return v;
        }
        inline ImVec2 GetCursorScreenPos() { ImVec2 v{}; ::SMF::ImGui::GetCursorScreenPos(&v); return v; }
        inline ImVec2 GetCursorPos() { ImVec2 v{}; ::SMF::ImGui::GetCursorPos(&v); return v; }
        inline ImVec2 GetWindowPos() { ImVec2 v{}; ::SMF::ImGui::GetWindowPos(&v); return v; }
        inline ImVec2 GetWindowSize() { ImVec2 v{}; ::SMF::ImGui::GetWindowSize(&v); return v; }
        inline ImVec2 GetItemRectSize() { ImVec2 v{}; ::SMF::ImGui::GetItemRectSize(&v); return v; }
        inline ImVec2 GetItemRectMin() { ImVec2 v{}; ::SMF::ImGui::GetItemRectMin(&v); return v; }
        inline ImVec2 GetItemRectMax() { ImVec2 v{}; ::SMF::ImGui::GetItemRectMax(&v); return v; }

        // Scale for window code written in pixels at its own font size: follows the framework's font, so
        // fixed sizes (button heights, label columns, child heights) grow with the text instead of clipping it.
        inline float PageScale(float designFontPx)
        {
            const float f = ::SMF::ImGui::GetFontSize();
            return (f > 1.0f && designFontPx > 1.0f) ? f / designFontPx : 1.0f;
        }

        inline DrawList* GetWindowDrawList()
        {
            static thread_local DrawList s;
            s.p = ::SMF::ImGui::GetWindowDrawList();
            return &s;
        }
    }
}

// Inside the page namespace: ImGui -> SMFC::ImGui, types and enums -> the framework's.
#define SMF_COMPAT_PAGE_SCOPE \
    using namespace ::SMF;    \
    using ::SMFC::ImVec2;     \
    using ::SMFC::ImVec4;     \
    namespace ImGui = ::SMFC::ImGui;

// The window code spells these types; point them at the wrappers.
#define ImDrawList ::SMFC::DrawList
#define ImGuiListClipper ::SMFC::ListClipper
