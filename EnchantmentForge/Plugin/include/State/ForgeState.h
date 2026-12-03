#pragma once
// ===========================================================================
// ForgeState.h
// Shared data model between the ImGui UI and the native C++ game bridge.
// ===========================================================================

#include <array>
#include <vector>
#include <string>
#include <string_view>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cctype>
#include <atomic>
#include <mutex>

namespace EF
{
    // Replaces Skyrim's <mag> and <dur> placeholders in MGEF descriptions with live values
    inline std::string FormatEffectDescription(std::string_view rawDesc, float mag, int dur)
    {
        if (rawDesc.empty())
            return "";

        std::string out;
        out.reserve(rawDesc.size() + 16);

        char numBuf[32];
        for (std::size_t i = 0; i < rawDesc.size(); )
        {
            if (rawDesc[i] == '<')
            {
                auto closePos = rawDesc.find('>', i + 1);
                if (closePos != std::string_view::npos)
                {
                    std::string_view tag = rawDesc.substr(i + 1, closePos - i - 1);
                    if (tag == "mag" || tag == "Mag" || tag == "MAG")
                    {
                        std::snprintf(numBuf, sizeof(numBuf), "%.0f", mag);
                        out += numBuf;
                    }
                    else if (tag == "dur" || tag == "Dur" || tag == "DUR")
                    {
                        std::snprintf(numBuf, sizeof(numBuf), "%d", dur > 0 ? dur : 1);
                        out += numBuf;
                    }
                    else
                    {
                        out += tag;
                    }
                    i = closePos + 1;
                    continue;
                }
            }
            out.push_back(rawDesc[i]);
            ++i;
        }
        return out;
    }

    struct Slot
    {
        bool        active       = false;
        std::string label        = "";
        std::string rawDesc      = "";
        float       magnitude    = 25.0f;
        int         duration     = 0;
        int         area         = 0;
        uint32_t    effectFormID = 0;
        bool        isWeapon     = false;
        float       defaultMag   = 25.0f;  // used for Balanced Mode caps and Earned Mode cost
        int         defaultDur   = 0;
        bool        noDuration   = false;  // duration slider is hidden (constant effects, kNoDuration)
        bool        noMagnitude  = false;  // magnitude has no effect (e.g. Muffle, Waterbreathing)
    };

    // -----------------------------------------------------------------------
    // User settings loaded from Data/SKSE/Plugins/EnchantmentForge.ini
    // -----------------------------------------------------------------------
    struct Config
    {
        // [Interface]
        float       uiScale        = 0.0f;     // 0 = auto (based on screen height)
        std::string fontFile       = "auto";   // "auto" = Segoe UI if present, "default" = ImGui ProggyClean, or a .ttf path
        float       fontSize       = 16.0f;    // pixels at UI scale 1.0 (TTF fonts only)

        // [Balance]
        bool        balancedMode       = false;
        float       balancedMultiplier = 2.0f;    // Balanced cap = effect's default power x this
        float       maxMagnitude       = 1000.0f; // cap when Balanced Mode is off
        int         maxDuration        = 120;

        // [EarnedMode]
        bool        earnedMode             = false;
        int         goldPerEnchantment     = 500;
        int         soulGemsPerEnchantment = 1;
        bool        grantEnchantingXP      = false;
        float       xpPerEnchantment       = 25.0f;

        // 1.3.0
        bool        balancedSkillScaling   = false; // Balanced cap follows Enchanting skill
        bool        costSkillScaling       = false; // Earned Mode cost follows Enchanting skill
    };

    struct ForgeCost
    {
        int gold     = 0;
        int soulGems = 0;
    };

    enum class ItemCategory : int
    {
        All = 0,
        Sword,
        Dagger,
        WarAxe,
        Mace,
        Greatsword,
        BattleaxeWarhammer,
        Bow,
        Crossbow,
        Staff,
        BodyArmor,
        Helmet,
        Gauntlets,
        Boots,
        Shield,
        Ring,
        Amulet,
        AccessoriesAndCloaks,
        COUNT
    };

    inline bool CaseInsensitiveContains(std::string_view haystack, std::string_view needle)
    {
        if (needle.empty()) return true;
        auto it = std::search(
            haystack.begin(), haystack.end(),
            needle.begin(), needle.end(),
            [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) ==
                       std::tolower(static_cast<unsigned char>(b));
            });
        return it != haystack.end();
    }

    inline constexpr bool IsWeaponCategory(ItemCategory cat) noexcept
    {
        switch (cat)
        {
        case ItemCategory::Sword:
        case ItemCategory::Dagger:
        case ItemCategory::WarAxe:
        case ItemCategory::Mace:
        case ItemCategory::Greatsword:
        case ItemCategory::BattleaxeWarhammer:
        case ItemCategory::Bow:
        case ItemCategory::Crossbow:
        case ItemCategory::Staff:
            return true;
        default:
            return false;
        }
    }

    struct CatalogItem
    {
        uint32_t     formID     = 0;
        std::string  name       = "";
        std::string  pluginName = "";
        ItemCategory category   = ItemCategory::All;
        bool         isWeapon   = false;
        bool         hasBaseEnchant = false;
    };

    enum class EffectCategory : int
    {
        All = 0,
        WeaponTrad,
        ArmorStats,
        ArmorSkills,
        ArmorResistUtility,
        SpecialAbility,
        InGameDynamic,
        COUNT
    };

    struct CatalogEffect
    {
        uint32_t       formID      = 0;
        std::string    name        = "";
        std::string    description = "";
        std::string    sourceInfo  = "";
        EffectCategory category    = EffectCategory::All;
        float          defaultMag  = 25.0f;
        int            defaultDur  = 0;
        bool           isWeapon    = false;
        bool           noDuration  = false;
        bool           noMagnitude = false;
    };

    struct EquippedItemEntry
    {
        uint32_t    formID      = 0;
        std::string name        = "";
        std::string pluginName  = "";
        std::string slotLabel   = "";
        bool        isWeapon    = false;
        bool        isEnchanted = false;
        bool        hasBaseEnchant = false;
        std::string enchantName = "";
    };

    class ForgeState
    {
    public:
        static ForgeState& Get() noexcept
        {
            static ForgeState instance;
            return instance;
        }
        ForgeState(const ForgeState&)            = delete;
        ForgeState& operator=(const ForgeState&) = delete;

        // 5 configurable slots
        std::array<Slot, 5> slots{};

        // Target base item
        uint32_t     targetBaseFormID     = 0;
        std::string  targetBaseName       = "<None - Pick a Category, Specific Item, or Equipped>";
        bool         targetHasType        = false;
        bool         targetIsWeapon       = false;
        ItemCategory randomCategoryMode   = ItemCategory::All; // If != All and rollRandomOnForge is true, rolls on each forge
        bool         rollRandomOnForge    = false;

        // Catalogs populated from TESDataHandler
        std::vector<CatalogItem>       allItems{};
        std::vector<CatalogEffect>     allEffects{};
        bool                           catalogsBuilt = false;

        // Equipped items captured dynamically from the player
        std::vector<EquippedItemEntry> equippedItems{};
        bool                           pendingRefreshEquipped = false;
        char                           equippedSearchBuf[128] = {};

        // Search & filter state in UI
        int  baseSelectionTab      = 0; // 0 = Random Category, 1 = Specific Item Search (AddItemMenu), 2 = Equipped
        int  itemCategoryFilter    = 0; // ItemCategory int
        char itemSearchBuf[128]    = {};
        char effectSearchBuf[128]  = {};

        // Custom display name for the generated item
        char  customItemName[128]  = {};
        float maxCharge            = 3000.0f;

        // Safety settings
        bool checkCompatibility    = true;
        bool preventDuplicates     = false;

        // UI state
        int         selectedSlot         = 0; // 0-4
        int         selectedCategory     = 0; // EffectCategory int
        bool        pendingForge         = false;
        bool        pendingBaseCapture   = false;
        int         pendingBaseSlot      = 0;
        bool        pendingRandomRoll    = false;
        int         pendingRandomCat     = 0;
        bool        pendingExtract       = false;
        int         pendingExtractSlot   = 0;
        uint32_t    pendingExtractFormID = 0;     // 1.3.0: extract from any equipped item
        std::string lastResultMessage    = "";
        bool        lastResultIsError    = false;

        // Settings from EnchantmentForge.ini
        Config config{};

        // Re-enchant in place (only when the target was picked from equipped gear)
        bool targetFromEquipped = false;
        bool replaceEquipped    = false;
        bool targetHasBaseEnchantment = false;

        // Earned Mode: player resources, refreshed on the game thread
        bool pendingResourceRefresh = false;
        int  playerGold             = 0;
        int  playerFilledSoulGems   = 0;
        float playerEnchantSkill    = 15.0f;  // refreshed on the game thread

        // Enchanting skill factor: 0.5 at skill 0, 1.0 at skill 50, 1.5 at skill 100.
        float SkillFactor() const noexcept
        {
            return std::clamp(0.5f + playerEnchantSkill / 100.0f, 0.5f, 2.0f);
        }

        // Earned Mode cost factor: 1.5 at skill 0, 1.0 at skill 50, 0.5 at skill 100.
        float CostSkillFactor() const noexcept
        {
            return std::clamp(1.5f - playerEnchantSkill / 100.0f, 0.5f, 1.5f);
        }

        float BalancedMultiplierNow() const noexcept
        {
            return config.balancedSkillScaling ? config.balancedMultiplier * SkillFactor() : config.balancedMultiplier;
        }

        // Presets (stored in Data/SKSE/Plugins/EnchantmentForge_Presets.ini)
        enum class PresetOp : int { None = 0, Save, Load, Delete };
        std::vector<std::string> presetNames{};
        int      selectedPreset   = -1;
        char     presetNameBuf[64] = {};
        PresetOp pendingPresetOp  = PresetOp::None;
        std::string pendingPresetName{};

        void SetResult(std::string a_msg, bool a_isError = false)
        {
            lastResultMessage = std::move(a_msg);
            lastResultIsError = a_isError;
        }

        // --- Limits ---------------------------------------------------------
        float MaxMagnitudeFor(const Slot& s) const noexcept
        {
            if (config.balancedMode)
                return (std::max)(1.0f, s.defaultMag * BalancedMultiplierNow());
            return (std::max)(1.0f, config.maxMagnitude);
        }

        int MaxDurationFor(const Slot& s) const noexcept
        {
            if (config.balancedMode)
                return s.defaultDur > 0 ? (std::max)(5, static_cast<int>(s.defaultDur * BalancedMultiplierNow())) : 30;
            return (std::max)(1, config.maxDuration);
        }

        void ClampSlot(Slot& s) const noexcept
        {
            s.magnitude = std::clamp(s.magnitude, 1.0f, MaxMagnitudeFor(s));
            s.duration  = std::clamp(s.duration, 0, MaxDurationFor(s));
        }

        // --- Earned Mode cost -------------------------------------------------
        ForgeCost ComputeCost() const noexcept
        {
            ForgeCost cost{};
            if (!config.earnedMode)
                return cost;

            double gold  = 0.0;
            int    count = 0;
            for (const auto& s : slots)
            {
                if (!s.active || (s.effectFormID == 0 && s.label.empty()))
                    continue;
                ++count;
                double strength = s.noMagnitude ? 1.0
                    : (std::max)(0.25, static_cast<double>(s.magnitude) / (std::max)(1.0f, s.defaultMag));
                double durFactor = 1.0;
                if (!s.noDuration && s.defaultDur > 0)
                    durFactor = (std::max)(0.5, static_cast<double>(s.duration) / s.defaultDur);
                gold += config.goldPerEnchantment * strength * durFactor;
            }
            if (targetIsWeapon && count > 0)
                gold *= (std::max)(0.5, static_cast<double>(maxCharge) / 3000.0);

            double gems = static_cast<double>(count * (std::max)(0, config.soulGemsPerEnchantment));
            if (config.costSkillScaling)
            {
                gold *= CostSkillFactor();
                gems *= CostSkillFactor();
            }
            cost.gold     = static_cast<int>(gold + 0.5);
            cost.soulGems = static_cast<int>(gems + 0.5);
            if (count > 0 && config.soulGemsPerEnchantment > 0 && cost.soulGems < 1)
                cost.soulGems = 1;
            return cost;
        }

        // True if two active slots use the same magic effect (they don't stack the way people expect)
        bool HasDuplicateEffects() const noexcept
        {
            for (int i = 0; i < 5; ++i)
            {
                if (!slots[i].active || slots[i].effectFormID == 0) continue;
                for (int j = i + 1; j < 5; ++j)
                    if (slots[j].active && slots[j].effectFormID == slots[i].effectFormID)
                        return true;
            }
            return false;
        }

        // Hotkey state
        std::atomic<bool>          menuOpen{ false };
        // Overlay watchdog: menu open but no overlay frame drawn for 2 s -> closed so controls come back.
        std::atomic<std::uint64_t> menuOpenedAtMs{ 0 };
        std::atomic<std::uint64_t> lastOverlayFrameMs{ 0 };
        std::atomic<std::uint32_t> toggleKeyDIK{ 0x0D };  // Default '=' (DIK_EQUALS = 0x0D)
        std::atomic<std::uint64_t> lastSinkInputTick{ 0 }; // GetTickCount64 of the last input event the game sent us
        std::string                toggleKeyName = "=";

        std::mutex mutex;

        // Sets whether the current target is a Weapon or Armor/Jewelry, and automatically
        // strips any active slots that belong to the opposite type.
        int EnforceTargetType(bool a_isWeapon) noexcept
        {
            targetHasType  = true;
            targetIsWeapon = a_isWeapon;

            // Reset category filter if it was pointing to the wrong type's category
            if (a_isWeapon && (selectedCategory >= static_cast<int>(EffectCategory::ArmorStats) &&
                               selectedCategory <= static_cast<int>(EffectCategory::SpecialAbility)))
            {
                selectedCategory = 0;
            }
            else if (!a_isWeapon && selectedCategory == static_cast<int>(EffectCategory::WeaponTrad))
            {
                selectedCategory = 0;
            }

            int removed = 0;
            for (int i = 0; i < 5; ++i)
            {
                if (slots[i].active && slots[i].isWeapon != a_isWeapon)
                {
                    slots[i] = Slot{};
                    ++removed;
                }
            }
            return removed;
        }

        void ResetSlot(int i) noexcept
        {
            if (i >= 0 && i < 5)
                slots[i] = Slot{};
        }

        void ResetAll() noexcept
        {
            for (auto& s : slots)
                s = Slot{};
            targetBaseFormID   = 0;
            targetBaseName     = "<None - Pick a Category, Specific Item, or Equipped>";
            targetHasType      = false;
            targetIsWeapon     = false;
            randomCategoryMode = ItemCategory::All;
            rollRandomOnForge  = false;
            std::memset(customItemName, 0, sizeof(customItemName));
            maxCharge                = 3000.0f;
            targetFromEquipped       = false;
            replaceEquipped          = false;
            targetHasBaseEnchantment = false;
            SetResult("");
        }

        int ActiveSlotCount() const noexcept
        {
            int count = 0;
            for (const auto& s : slots)
                if (s.active && (s.effectFormID != 0 || !s.label.empty()))
                    ++count;
            return count;
        }

    private:
        ForgeState() = default;
    };

} // namespace EF
