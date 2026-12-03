// ===========================================================================
// main.cpp
// SKSE plugin entry point for Enchantment Forge.
// Exports both SKSEPlugin_Query (1.5.97 SE / Nolvus) and SKSEPlugin_Version
// (1.6+ AE), hooks D3D11 Present + WndProc for standalone ImGui rendering,
// and registers the '=' hotkey input sink.
// ===========================================================================

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <spdlog/sinks/basic_file_sink.h>

#include "UI/ForgeWindow.h"
#include "UI/D3D11Hook.h"
#include "Hotkey/HotkeyManager.h"
#include "Papyrus/PapyrusBridge.h"

// ---------------------------------------------------------------------------
// Plugin declaration - exports BOTH SKSEPlugin_Query (1.5.97) and
// SKSEPlugin_Version (1.6+ AE) via CommonLibSSE-NG's SKSEPluginInfo macro.
// ---------------------------------------------------------------------------
SKSEPluginInfo(
    .Version = { 1, 3, 0, 0 },
    .Name = "Enchantment Forge",
    .Author = "soliqt",
    .StructCompatibility = SKSE::StructCompatibility::Independent,
    .RuntimeCompatibility = SKSE::VersionIndependence::AddressLibrary
)

static void TryInstallRendererHook()
{
    auto* renderer = RE::BSGraphics::Renderer::GetSingleton();
    if (!renderer) {
        SKSE::log::error("[EF] BSGraphics::Renderer::GetSingleton() returned null.");
        return;
    }

    // the renderer's data sits at a different offset depending on the game version
    auto& rd = renderer->GetRuntimeData();
    auto& win = rd.renderWindows[0];
    if (!rd.forwarder || !rd.context || !win.swapChain || !win.hWnd) {
        SKSE::log::error("[EF] Renderer D3D11 pointers not ready yet.");
        return;
    }

    EF::UI::InstallD3D11Hook(
        rd.forwarder,
        rd.context,
        win.swapChain,
        win.hWnd
    );
    SKSE::log::info("[EF] D3D11 Present + WndProc hook installed successfully.");
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse)
{
    // CommonLibSSE-NG 16 writes the log itself, as "Enchantment Forge.log" in the SKSE log folder
    SKSE::Init(a_skse, { .trampoline = true, .trampolineSize = 64 });
    SKSE::log::info("Enchantment Forge v1.4.0 loading (game runtime {})...", REL::Module::get().version().string("."));
    EF::HotkeyManager::LoadConfig();

    SKSE::GetMessagingInterface()->RegisterListener([](SKSE::MessagingInterface::Message* msg)
    {
        switch (msg->type)
        {
        case SKSE::MessagingInterface::kDataLoaded:
            SKSE::log::info("[EF] kDataLoaded: resolving effects and installing D3D11 hook...");
            EF::Papyrus::OnDataLoaded();
            TryInstallRendererHook();
            EF::UI::RegisterMenuFramework();
            break;

        case SKSE::MessagingInterface::kInputLoaded:
            EF::HotkeyManager::LoadConfig();
            TryInstallRendererHook();
            EF::HotkeyManager::Register();
            break;

        default:
            break;
        }
    });

    SKSE::log::info("[EF] Enchantment Forge plugin initialized.");
    return true;
}
