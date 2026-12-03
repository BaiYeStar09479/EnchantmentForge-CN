// ===========================================================================
// HotkeyManager.cpp
// Intercepts Skyrim's InputEvent queue at index 0 BEFORE all other sinks.
// Reads the configurable toggle hotkey from Data/SKSE/Plugins/EnchantmentForge.ini
// (defaults to '=' / DIK 0x0D), forwards typed keys, mouse wheel scrolling,
// and DirectInput mouse movement deltas to ImGui, and blocks all in-game and
// mod hotkeys while the window is open by returning BSEventNotifyControl::kStop.
// ===========================================================================

#include "Hotkey/HotkeyManager.h"
#include "State/ForgeState.h"
#include "Papyrus/PapyrusBridge.h"
#include "UI/D3D11Hook.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>

#include <atomic>
#include <fstream>
#include <string>
#include <algorithm>
#include <cctype>
#include <cstdlib>

// The new CommonLibSSE-NG calls the game's own ToggleControls (3 arguments).
// This keeps the exact behaviour of the old 2-argument helper: change the enabled
// controls (and the stored copy if one exists) and tell listeners.
static void SetGameControls(RE::ControlMap* a_cm, RE::ControlMap::UEFlag a_flags, bool a_enable)
{
    auto& rt = a_cm->GetRuntimeData();
    const auto oldState = rt.enabledControls;
    if (a_enable) {
        rt.enabledControls.set(a_flags);
        if (rt.storedControls != RE::ControlMap::UEFlag::kInvalid) {
            rt.storedControls.set(a_flags);
        }
    } else {
        rt.enabledControls.reset(a_flags);
        if (rt.storedControls != RE::ControlMap::UEFlag::kInvalid) {
            rt.storedControls.reset(a_flags);
        }
    }
    // RE::UserEventEnabled ev{ rt.enabledControls, oldState };
    // a_cm->SendEvent(std::addressof(ev));
}

namespace EF
{
    static constexpr std::uint32_t kDIK_EQUALS = 0x0D;
    static constexpr std::uint32_t kDIK_ESCAPE = 0x01;
    // When false the plugin never touches the engine's ControlMap (relies on kStop only).
    static std::atomic<bool> g_blockGameControls{ false };


    struct KeyEntry
    {
        std::uint32_t dik;
        const char*   name;
        const char*   alias;
    };

    static constexpr KeyEntry kKeyTable[] = {
        { 0x0D, "=",          "EQUALS" },
        { 0x0C, "-",          "MINUS" },
        { 0x29, "`",          "TILDE" },
        { 0x3B, "F1",         "F1" },
        { 0x3C, "F2",         "F2" },
        { 0x3D, "F3",         "F3" },
        { 0x3E, "F4",         "F4" },
        { 0x3F, "F5",         "F5" },
        { 0x40, "F6",         "F6" },
        { 0x41, "F7",         "F7" },
        { 0x42, "F8",         "F8" },
        { 0x43, "F9",         "F9" },
        { 0x44, "F10",        "F10" },
        { 0x57, "F11",        "F11" },
        { 0x58, "F12",        "F12" },
        { 0xD2, "Insert",     "INS" },
        { 0xD3, "Delete",     "DEL" },
        { 0xC7, "Home",       "HOME" },
        { 0xCF, "End",        "END" },
        { 0xC9, "PageUp",     "PGUP" },
        { 0xD1, "PageDown",   "PGDN" },
        { 0x1A, "[",          "LBRACKET" },
        { 0x1B, "]",          "RBRACKET" },
        { 0x2B, "\\",         "BACKSLASH" },
        { 0x27, ";",          "SEMICOLON" },
        { 0x28, "'",          "APOSTROPHE" },
        { 0x33, ",",          "COMMA" },
        { 0x34, ".",          "PERIOD" },
        { 0x35, "/",          "SLASH" },
        { 0x52, "NumPad0",    "NUM0" },
        { 0x4F, "NumPad1",    "NUM1" },
        { 0x50, "NumPad2",    "NUM2" },
        { 0x51, "NumPad3",    "NUM3" },
        { 0x4B, "NumPad4",    "NUM4" },
        { 0x4C, "NumPad5",    "NUM5" },
        { 0x4D, "NumPad6",    "NUM6" },
        { 0x47, "NumPad7",    "NUM7" },
        { 0x48, "NumPad8",    "NUM8" },
        { 0x49, "NumPad9",    "NUM9" },
        { 0x4A, "NumPad-",    "NUMMINUS" },
        { 0x4E, "NumPad+",    "NUMPLUS" },
        { 0x37, "NumPad*",    "NUMMULT" },
        { 0xB5, "NumPad/",    "NUMDIV" },
        { 0x02, "1",          "1" },
        { 0x03, "2",          "2" },
        { 0x04, "3",          "3" },
        { 0x05, "4",          "4" },
        { 0x06, "5",          "5" },
        { 0x07, "6",          "6" },
        { 0x08, "7",          "7" },
        { 0x09, "8",          "8" },
        { 0x0A, "9",          "9" },
        { 0x0B, "0",          "0" },
        { 0x10, "Q",          "Q" },
        { 0x11, "W",          "W" },
        { 0x12, "E",          "E" },
        { 0x13, "R",          "R" },
        { 0x14, "T",          "T" },
        { 0x15, "Y",          "Y" },
        { 0x16, "U",          "U" },
        { 0x17, "I",          "I" },
        { 0x18, "O",          "O" },
        { 0x19, "P",          "P" },
        { 0x1E, "A",          "A" },
        { 0x1F, "S",          "S" },
        { 0x20, "D",          "D" },
        { 0x21, "F",          "F" },
        { 0x22, "G",          "G" },
        { 0x23, "H",          "H" },
        { 0x24, "J",          "J" },
        { 0x25, "K",          "K" },
        { 0x26, "L",          "L" },
        { 0x2C, "Z",          "Z" },
        { 0x2D, "X",          "X" },
        { 0x2E, "C",          "C" },
        { 0x2F, "V",          "V" },
        { 0x30, "B",          "B" },
        { 0x31, "N",          "N" },
        { 0x32, "M",          "M" }
    };

    const char* HotkeyManager::GetDIKName(std::uint32_t a_dik) noexcept
    {
        for (const auto& entry : kKeyTable)
        {
            if (entry.dik == a_dik)
                return entry.name;
        }
        return "CustomKey";
    }

    static std::string TrimString(std::string_view a_sv)
    {
        std::size_t first = 0;
        while (first < a_sv.size() && std::isspace(static_cast<unsigned char>(a_sv[first])))
            ++first;
        std::size_t last = a_sv.size();
        while (last > first && std::isspace(static_cast<unsigned char>(a_sv[last - 1])))
            --last;
        return std::string(a_sv.substr(first, last - first));
    }

    static bool EqualsIgnoreCase(std::string_view a_lhs, std::string_view a_rhs)
    {
        if (a_lhs.size() != a_rhs.size())
            return false;
        for (std::size_t i = 0; i < a_lhs.size(); ++i)
        {
            if (std::toupper(static_cast<unsigned char>(a_lhs[i])) !=
                std::toupper(static_cast<unsigned char>(a_rhs[i])))
            {
                return false;
            }
        }
        return true;
    }

    static std::uint32_t ParseHotkeyValue(std::string a_val)
    {
        if (a_val.empty())
            return kDIK_EQUALS;

        // Strip optional DIK_ prefix
        if (a_val.size() > 4 && EqualsIgnoreCase(a_val.substr(0, 4), "DIK_"))
        {
            a_val = a_val.substr(4);
        }

        // Check named keys first (e.g. "=", "F10", "Insert", "NumPad0", "K")
        for (const auto& entry : kKeyTable)
        {
            if (EqualsIgnoreCase(a_val, entry.name) || EqualsIgnoreCase(a_val, entry.alias))
            {
                return entry.dik;
            }
        }

        // Otherwise parse as hex (0x0D) or decimal (13) DirectInput scan code
        char* endPtr = nullptr;
        unsigned long parsed = std::strtoul(a_val.c_str(), &endPtr, 0);
        if (endPtr != a_val.c_str() && parsed > 0 && parsed <= 0xFF)
        {
            return static_cast<std::uint32_t>(parsed);
        }

        return kDIK_EQUALS;
    }

    static bool ParseBool(const std::string& a_val)
    {
        return a_val == "1" || EqualsIgnoreCase(a_val, "true") || EqualsIgnoreCase(a_val, "yes") || EqualsIgnoreCase(a_val, "on");
    }

    static float ParseFloat(const std::string& a_val, float a_fallback)
    {
        char* endPtr = nullptr;
        float v = std::strtof(a_val.c_str(), &endPtr);
        return endPtr != a_val.c_str() ? v : a_fallback;
    }

    static int ParseInt(const std::string& a_val, int a_fallback)
    {
        char* endPtr = nullptr;
        long v = std::strtol(a_val.c_str(), &endPtr, 10);
        return endPtr != a_val.c_str() ? static_cast<int>(v) : a_fallback;
    }

    void HotkeyManager::LoadConfig()
    {
        constexpr const char* kIniPath = "Data/SKSE/Plugins/EnchantmentForge.ini";
        std::ifstream file(kIniPath);
        std::uint32_t configuredDIK = kDIK_EQUALS;
        Config cfg{};

        if (file.is_open())
        {
            std::string line;
            while (std::getline(file, line))
            {
                // Strip comments starting with ';' or '#'
                auto commentPos = line.find_first_of(";#");
                if (commentPos != std::string::npos)
                {
                    line.erase(commentPos);
                }

                line = TrimString(line);
                if (line.empty() || line.front() == '[')
                    continue;

                auto eqPos = line.find('=');
                if (eqPos == std::string::npos)
                    continue;

                std::string key = TrimString(std::string_view(line).substr(0, eqPos));
                std::string val = TrimString(std::string_view(line).substr(eqPos + 1));

                if (EqualsIgnoreCase(key, "ToggleKey") ||
                    EqualsIgnoreCase(key, "iToggleKey") ||
                    EqualsIgnoreCase(key, "Hotkey"))
                {
                    configuredDIK = ParseHotkeyValue(val);
                }
                else if (EqualsIgnoreCase(key, "BlockGameControls"))
                {
                    g_blockGameControls.store(ParseBool(val), std::memory_order_relaxed);
                }
                // [Interface]
                else if (EqualsIgnoreCase(key, "UIScale"))
                    cfg.uiScale = std::clamp(ParseFloat(val, 0.0f), 0.0f, 4.0f);
                else if (EqualsIgnoreCase(key, "FontFile"))
                    cfg.fontFile = val.empty() ? "auto" : val;
                else if (EqualsIgnoreCase(key, "FontSize"))
                    cfg.fontSize = std::clamp(ParseFloat(val, 16.0f), 8.0f, 48.0f);
                // [Balance]
                else if (EqualsIgnoreCase(key, "BalancedMode"))
                    cfg.balancedMode = ParseBool(val);
                else if (EqualsIgnoreCase(key, "BalancedMultiplier"))
                    cfg.balancedMultiplier = std::clamp(ParseFloat(val, 2.0f), 0.1f, 100.0f);
                else if (EqualsIgnoreCase(key, "MaxMagnitude"))
                    cfg.maxMagnitude = std::clamp(ParseFloat(val, 1000.0f), 1.0f, 100000.0f);
                else if (EqualsIgnoreCase(key, "MaxDuration"))
                    cfg.maxDuration = std::clamp(ParseInt(val, 120), 1, 3600);
                // [EarnedMode]
                else if (EqualsIgnoreCase(key, "EarnedMode"))
                    cfg.earnedMode = ParseBool(val);
                else if (EqualsIgnoreCase(key, "GoldPerEnchantment"))
                    cfg.goldPerEnchantment = std::clamp(ParseInt(val, 500), 0, 1000000);
                else if (EqualsIgnoreCase(key, "SoulGemsPerEnchantment"))
                    cfg.soulGemsPerEnchantment = std::clamp(ParseInt(val, 1), 0, 20);
                else if (EqualsIgnoreCase(key, "GrantEnchantingXP"))
                    cfg.grantEnchantingXP = ParseBool(val);
                else if (EqualsIgnoreCase(key, "XPPerEnchantment"))
                    cfg.xpPerEnchantment = std::clamp(ParseFloat(val, 25.0f), 0.0f, 10000.0f);
                else if (EqualsIgnoreCase(key, "BalancedSkillScaling"))
                    cfg.balancedSkillScaling = ParseBool(val);
                else if (EqualsIgnoreCase(key, "CostSkillScaling"))
                    cfg.costSkillScaling = ParseBool(val);

            }
        }
        else
        {
            SKSE::log::info("[EF] EnchantmentForge.ini not found at '{}'; using defaults (hotkey '=').", kIniPath);
        }

        auto& state = ForgeState::Get();
        state.toggleKeyDIK.store(configuredDIK, std::memory_order_relaxed);
        state.toggleKeyName = GetDIKName(configuredDIK);
        state.config        = std::move(cfg);

        SKSE::log::info("[EF] Configured ToggleKey: '{}' (DIK 0x{:02X} / {}).",
                        state.toggleKeyName, configuredDIK, configuredDIK);
        SKSE::log::info("[EF] Config: UIScale={} Font='{}' {}px | Balanced={} (x{}) MaxMag={} MaxDur={} | Earned={} gold={} gems={} XP={} ({})",
            state.config.uiScale, state.config.fontFile, state.config.fontSize,
            state.config.balancedMode, state.config.balancedMultiplier, state.config.maxMagnitude, state.config.maxDuration,
            state.config.earnedMode, state.config.goldPerEnchantment, state.config.soulGemsPerEnchantment,
            state.config.grantEnchantingXP, state.config.xpPerEnchantment);
        SKSE::log::info("[EF] Config: BalancedSkillScaling={} CostSkillScaling={}",
            state.config.balancedSkillScaling, state.config.costSkillScaling);
    }

    class HotkeyInputSink :
        public RE::BSTEventSink<RE::InputEvent*>
    {
    public:
        static HotkeyInputSink* GetSingleton()
        {
            static HotkeyInputSink instance;
            return &instance;
        }

        RE::BSEventNotifyControl ProcessEvent(
            RE::InputEvent* const* a_event,
            RE::BSTEventSource<RE::InputEvent*>* a_source) override
        {
            // Watchdog: the menu blocks game input while open. If the overlay hasn't drawn a frame for 2 s
            // (frame generation / another overlay took over presentation), close it instead of leaving the
            // player with an invisible menu and frozen controls.
            {
                auto& st = EF::ForgeState::Get();
                if (st.menuOpen.load(std::memory_order_relaxed))
                {
                    const std::uint64_t now = GetTickCount64();
                    const std::uint64_t ref = (std::max)(st.menuOpenedAtMs.load(std::memory_order_relaxed),
                                                         st.lastOverlayFrameMs.load(std::memory_order_relaxed));
                    if (ref != 0 && now > ref && now - ref > 2000)
                    {
                        st.menuOpen.store(false, std::memory_order_relaxed);
                        spdlog::warn("[EF] Overlay did not render for {} ms while open - menu closed to restore controls.", now - ref);
                        RE::SendHUDMessage::ShowHUDMessage("Enchantment Forge: the window could not be drawn, closed. See the log.");
                    }
                }
            }

            // NOTE: we deliberately do NOT reorder the dispatcher's sink array here.
            // Mutating it while the engine is iterating it during dispatch is unsafe.
            // The sink is moved to the front once, at registration time.

            // Defensive: other mods can inject ButtonEvents with uninitialised / out-of-range
            // ID codes. The engine indexes its input-map tables with that value and crashes,
            // so neutralise any such event before it travels further down the chain.
            if (a_event && *a_event)
            {
                for (auto* ev = *a_event; ev; ev = ev->next)
                {
                    auto* be = ev->AsButtonEvent();
                    if (!be) continue;
                    std::uint32_t maxId = 0xFF;
                    switch (be->GetDevice())
                    {
                    case RE::INPUT_DEVICE::kKeyboard: maxId = 0xFF; break;
                    case RE::INPUT_DEVICE::kMouse:    maxId = 0x0F; break;
                    case RE::INPUT_DEVICE::kGamepad:  maxId = 0xFFFF; break;
                    default:                          maxId = 0xFFFF; break;
                    }
                    if (be->GetIDCode() > maxId)
                    {
                        be->idCode        = 0;
                        be->value         = 0.0f;
                        be->heldDownSecs  = 0.0f;
                    }
                }
            }

            // Always service pending forge/capture/roll tasks on the main thread
            EF::Papyrus::PollAndDispatch();
            // A key reached this listener: the WndProc fallback then stays out of it
            // (it is only for setups where another mod catches the key first).
            if (a_event && *a_event) {
                for (auto* kev = *a_event; kev; kev = kev->next) {
                    auto* kbe = kev->AsButtonEvent();
                    if (kbe && kbe->GetDevice() == RE::INPUT_DEVICE::kKeyboard) {
                        ForgeState::Get().lastSinkInputTick.store(GetTickCount64(), std::memory_order_relaxed);
                        break;
                    }
                }
            }

            auto& state = ForgeState::Get();
            bool isOpen = state.menuOpen.load(std::memory_order_relaxed);
            const std::uint32_t toggleKey = state.toggleKeyDIK.load(std::memory_order_relaxed);

            // Sync ControlMap state when menu opens or closes
            if (isOpen != m_wasOpen)
            {
                m_wasOpen = isOpen;
                if (auto* cm = g_blockGameControls.load(std::memory_order_relaxed) ? RE::ControlMap::GetSingleton() : nullptr)
                {
                    using UEFlag = RE::ControlMap::UEFlag;
                    constexpr auto kBlockFlags = static_cast<UEFlag>(
                        static_cast<std::uint32_t>(UEFlag::kMovement)  |
                        static_cast<std::uint32_t>(UEFlag::kLooking)   |
                        static_cast<std::uint32_t>(UEFlag::kActivate)  |
                        static_cast<std::uint32_t>(UEFlag::kMenu)      |
                        static_cast<std::uint32_t>(UEFlag::kConsole)   |
                        static_cast<std::uint32_t>(UEFlag::kPOVSwitch) |
                        static_cast<std::uint32_t>(UEFlag::kFighting)  |
                        static_cast<std::uint32_t>(UEFlag::kSneaking)  |
                        static_cast<std::uint32_t>(UEFlag::kMainFour)  |
                        static_cast<std::uint32_t>(UEFlag::kWheelZoom) |
                        static_cast<std::uint32_t>(UEFlag::kVATS)
                    );
                    SetGameControls(cm, kBlockFlags, !isOpen);
                    cm->AllowTextInput(isOpen);
                }
            }

            if (!a_event || !*a_event)
                return isOpen ? RE::BSEventNotifyControl::kStop : RE::BSEventNotifyControl::kContinue;

            for (auto* event = *a_event; event; event = event->next)
            {
                if (isOpen && event->eventType == RE::INPUT_EVENT_TYPE::kMouseMove)
                {
                    auto* mouseMove = static_cast<RE::MouseMoveEvent*>(event);
                    if (mouseMove->mouseInputX != 0 || mouseMove->mouseInputY != 0)
                    {
                        EF::UI::ForwardMouseDeltaToImGui(
                            static_cast<float>(mouseMove->mouseInputX),
                            static_cast<float>(mouseMove->mouseInputY));
                        mouseMove->mouseInputX = 0;
                        mouseMove->mouseInputY = 0;
                    }
                    continue;
                }

                auto* buttonEvent = event->AsButtonEvent();
                if (!buttonEvent)
                    continue;

                const auto device  = buttonEvent->GetDevice();
                const auto keyCode = buttonEvent->GetIDCode();

                if (device == RE::INPUT_DEVICE::kKeyboard && buttonEvent->IsDown())
                {
                    if (keyCode == kDIK_ESCAPE && isOpen)
                    {
                        state.menuOpen.store(false, std::memory_order_relaxed);
                        isOpen = false;
                    }
                    // 1.3.0: Shift / Ctrl / Alt + key belongs to other mods (e.g. Build Forge on Shift+F2
                    // while the forge is on F2): only the plain key opens the forge.
                    else if (keyCode == toggleKey && !EF::UI::IsTypingInTextBox() &&
                             (isOpen || !((GetAsyncKeyState(VK_SHIFT) | GetAsyncKeyState(VK_CONTROL) | GetAsyncKeyState(VK_MENU)) & 0x8000)))
                    {
                        EF::UI::TriggerHotkeyToggle();
                        isOpen = state.menuOpen.load(std::memory_order_relaxed);
                    }
                    else if (isOpen)
                    {
                        EF::UI::ForwardKeyToImGui(keyCode);
                    }
                }
                else if (isOpen && device == RE::INPUT_DEVICE::kMouse && buttonEvent->Value() > 0.0f)
                {
                    // DirectInput Mouse Wheel: 8 = kWheelUp, 9 = kWheelDown
                    if (keyCode == RE::BSWin32MouseDevice::Key::kWheelUp)
                    {
                        EF::UI::ForwardMouseWheelToImGui(1.5f);
                    }
                    else if (keyCode == RE::BSWin32MouseDevice::Key::kWheelDown)
                    {
                        EF::UI::ForwardMouseWheelToImGui(-1.5f);
                    }
                }
            }

            // While the menu is open, zero buttonEvent->value/heldDownSecs and return kStop
            // from index 0 so NO downstream mod hotkeys or game menus can trigger while searching!
            if (isOpen)
            {
                for (auto* event = *a_event; event; event = event->next)
                {
                    if (auto* buttonEvent = event->AsButtonEvent())
                    {
                        buttonEvent->value        = 0.0f;
                        buttonEvent->heldDownSecs = 0.0f;
                    }
                }
                return RE::BSEventNotifyControl::kStop;
            }

            return RE::BSEventNotifyControl::kContinue;
        }

    private:
        HotkeyInputSink() = default;
        bool m_wasOpen = false;
    };

    // -----------------------------------------------------------------------
    // 1.3.0: input lock. The game hands each frame's input to its listeners at
    // one call site. Mods like Wheeler or OBody read it there, before (or
    // instead of) the listener list this mod sits at the front of, so they
    // still saw keys typed into the search boxes. While the forge is open, this
    // hook handles the events itself and passes nothing on.
    // -----------------------------------------------------------------------
    struct InputDispatchHook
    {
        static void thunk(RE::BSTEventSource<RE::InputEvent*>* a_dispatcher, RE::InputEvent* const* a_events)
        {
            auto& state = ForgeState::Get();
            if (state.menuOpen.load(std::memory_order_relaxed) && a_events && *a_events)
            {
                HotkeyInputSink::GetSingleton()->ProcessEvent(a_events, a_dispatcher);
                constexpr RE::InputEvent* const kNone[] = { nullptr };
                func(a_dispatcher, kNone);
                return;
            }
            func(a_dispatcher, a_events);
        }
        static inline REL::Relocation<decltype(thunk)> func;
    };

    static void InstallInputLock()
    {
        static bool installed = false;
        if (installed) return;
        installed = true;
        REL::Relocation<std::uintptr_t> target{ REL::RelocationID(67315, 68617), 0x7B };
        auto& trampoline = SKSE::GetTrampoline();
        InputDispatchHook::func = trampoline.write_call<5>(target.address(), InputDispatchHook::thunk);
        SKSE::log::info("[EF] Input lock installed (other mods get no input while the forge is open).");
    }

    void HotkeyManager::Register()
    {
        InstallInputLock();
        auto* idm = RE::BSInputDeviceManager::GetSingleton();
        if (idm)
        {
            auto* sink = HotkeyInputSink::GetSingleton();
            idm->AddEventSink(sink);
            if (idm->sinks.size() > 1 && idm->sinks.back() == sink)
            {
                for (std::uint32_t i = idm->sinks.size() - 1; i > 0; --i)
                {
                    idm->sinks[i] = idm->sinks[i - 1];
                }
                idm->sinks[0] = sink;
            }
            SKSE::log::info("[EF] HotkeyManager registered at front of input queue.");
        }
        else
        {
            SKSE::log::error("[EF] HotkeyManager: BSInputDeviceManager not available.");
        }
    }

} // namespace EF
