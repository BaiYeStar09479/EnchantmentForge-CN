// SKSE Menu Framework page (optional): the Enchantment Forge window inside SKSE Menu Framework's menu.
// Only registered when SKSE Menu Framework is installed; the native window keeps working as before.
//
// ForgeWindow.cpp is compiled a second time here, inside the EFPage namespace, against SMFCompat.h:
// ImGui:: goes to the framework's ImGui instead of the Dear ImGui this plugin bundles for its own window.

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "UI/ForgeWindow.h"
#include "UI/D3D11Hook.h"
#include "State/ForgeState.h"
#include "Papyrus/PapyrusBridge.h"

#define IMGUI_DISABLE
#include "SMFCompat.h"

namespace EFPage
{
    SMF_COMPAT_PAGE_SCOPE

    namespace EF
    {
        using namespace ::EF;
        namespace UI
        {
            using namespace ::EF::UI;
            // Sizes follow the framework's font (the window is laid out for 16 px).
            inline float GetUIScale() noexcept { return ::SMFC::ImGui::PageScale(16.0f); }
        }
    }

#include "UI/ForgeWindow.cpp"
}

namespace EF::UI
{
    namespace
    {
        void __stdcall RenderMenuPage()
        {
            EFPage::EF::UI::Render();
        }
    }

    void RegisterMenuFramework()
    {
        if (!SMF::SKSEMenuFramework::IsInstalled()) {
            return;
        }
        // The header looked the DLL up when this plugin loaded, possibly before SKSE Menu Framework itself.
        SMF::menuFramework = GetModuleHandleW(L"SKSEMenuFramework");
        if (!SMF::menuFramework || !GetProcAddress(SMF::menuFramework, "AddSectionItem")) {
            SKSE::log::warn("[EF] SKSE Menu Framework found on disk but not loaded (or too old): no page added.");
            return;
        }
        SMF::SKSEMenuFramework::SetSection("Enchantment Forge");
        SMF::SKSEMenuFramework::AddSectionItem("Forge", RenderMenuPage);
        SKSE::log::info("[EF] SKSE Menu Framework page added (Enchantment Forge > Forge).");
    }
}
