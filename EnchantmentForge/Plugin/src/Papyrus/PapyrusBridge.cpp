// ===========================================================================
// PapyrusBridge.cpp
// Native C++ game bridge for Enchantment Forge.
// Scans all loaded items & genuine gear enchantments from TESDataHandler,
// filters out non-enchantment/Hearthfire/hidden effects, extracts effect
// descriptions, enforces strict Weapon vs Armor/Jewelry compatibility,
// and forges 5-slot items directly into the player's inventory.
// ===========================================================================

#include "Papyrus/PapyrusBridge.h"
#include "State/ForgeState.h"

#include <RE/Skyrim.h>
#include <SKSE/SKSE.h>
#include <unordered_set>
#include <algorithm>
#include <random>
#include <string>
#include <string_view>
#include <cctype>
#include <new>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <mutex>

// windows.h (mmsystem) defines PlaySound as a macro, which hides RE::PlaySound
#ifdef PlaySound
#   undef PlaySound
#endif

// (The ExtraDataList constructor workaround is gone: CommonLibSSE-NG 16 calls the game's own constructor.)

namespace EF::Papyrus
{
    static RE::ExtraDataList* CreateSafeExtraDataList()
    {
        auto* raw = RE::calloc<std::uint8_t>(0x30);
        if (!raw) return nullptr;
        auto* list = reinterpret_cast<RE::ExtraDataList*>(raw);
        if (REL::Module::IsAE() && REL::Module::get().version() >= SKSE::RUNTIME_SSE_1_6_629)
        {
            if (auto* player = RE::PlayerCharacter::GetSingleton())
            {
                *reinterpret_cast<std::uintptr_t*>(list) =
                    *reinterpret_cast<std::uintptr_t*>(&player->extraList);
            }
        }
        return list;
    }

    static bool IsEffectValidForWeapon(const RE::EffectSetting* a_mgef) noexcept
    {
        if (!a_mgef) return false;
        return a_mgef->data.castingType == RE::MagicSystem::CastingType::kFireAndForget &&
               (a_mgef->data.delivery == RE::MagicSystem::Delivery::kTouch ||
                a_mgef->data.delivery == RE::MagicSystem::Delivery::kAimed ||
                a_mgef->data.delivery == RE::MagicSystem::Delivery::kTargetActor);
    }

    static bool IsEffectValidForArmor(const RE::EffectSetting* a_mgef) noexcept
    {
        if (!a_mgef) return false;
        return a_mgef->data.castingType == RE::MagicSystem::CastingType::kConstantEffect &&
               a_mgef->data.delivery == RE::MagicSystem::Delivery::kSelf;
    }

    static bool ContainsWordCI(std::string_view haystack, std::string_view needle) noexcept
    {
        if (needle.empty() || haystack.size() < needle.size()) return false;
        auto it = std::search(
            haystack.begin(), haystack.end(),
            needle.begin(), needle.end(),
            [](char a, char b) {
                return std::tolower(static_cast<unsigned char>(a)) ==
                       std::tolower(static_cast<unsigned char>(b));
            });
        return it != haystack.end();
    }

    // Filters out internal/Hearthfire/shrine/trap/disease/perk effects that are not real gear enchantments
    static bool IsJunkOrNonEnchantmentEffect(const RE::EffectSetting* a_mgef, std::string_view a_name, std::string_view a_file) noexcept
    {
        if (!a_mgef) return true;

        // Exclude effects flagged HideInUI
        if (a_mgef->data.flags.any(RE::EffectSetting::EffectSettingData::Flag::kHideInUI))
            return true;

        // Exclude HearthFires.esm completely (contains only adoption/shrine/baking scripts, no gear enchantments)
        if (ContainsWordCI(a_file, "HearthFires.esm"))
            return true;

        // Require a real in-game description (DNAM) so the player always knows what the effect does
        const char* desc = a_mgef->magicItemDescription.c_str();
        if (!desc || std::strlen(desc) < 5)
            return true;

        // Exclude obvious non-gear effect names
        static constexpr std::string_view kBlockedTerms[] = {
            "Hearthfire", "Adoption", "Shrine", "Blessing of", "Pray",
            "Trap", "Hazard", "Dummy", "Test", "Brawl", "Food", "Drink",
            "Well Rested", "Rested", "Lover's Comfort", "Mother's Love", "Father's Love",
            "Sanguinare", "Ataxia", "Bone Break", "Brain Rot", "Rattles", "Rockjoint", "Witbane",
            "Werewolf", "Vampire Lord", "Disguise", "CloakDmg", "debug", " Tracker"
        };
        for (auto term : kBlockedTerms)
        {
            if (ContainsWordCI(a_name, term))
                return true;
        }

        return false;
    }

    struct TraditionalEffectDef
    {
        const char*    label;
        const char*    editorID;
        uint32_t       formID;
        EffectCategory category;
        float          defaultMag;
        int            defaultDur;
        bool           isWeapon;
        const char*    fallbackDesc;
    };

    // Complete catalog of all traditional Skyrim weapon & armor enchantments with descriptions
    static constexpr TraditionalEffectDef kTraditionalEffects[] = {
        // --- Weapon Enchantments ---
        { "Fire Damage",              "EnchFireDamageFFContact",            0x0004605A, EffectCategory::WeaponTrad, 25.f, 0, true,  "Targets on fire take <mag> points of fire damage. Targets on fire take extra damage." },
        { "Frost Damage",             "EnchFrostDamageFFContact",           0x0004605B, EffectCategory::WeaponTrad, 25.f, 0, true,  "Target takes <mag> points of frost damage to Health and Stamina." },
        { "Shock Damage",             "EnchShockDamageFFContact",           0x0004605C, EffectCategory::WeaponTrad, 25.f, 0, true,  "Target takes <mag> points of shock damage, and half as much Magicka damage." },
        { "Chaos Damage",             "DLC2EnchChaosDamageFFContact",       0x0004605A, EffectCategory::WeaponTrad, 30.f, 0, true,  "50% chance for each element of Fire, Frost, and Shock to deal <mag> points of damage." },
        { "Fiery Soul Trap",          "EnchFierySoulTrapFFContact",         0x0004605A, EffectCategory::WeaponTrad, 15.f, 5, true,  "If target dies within <dur> seconds, fills a soul gem. Also deals <mag> fire damage." },
        { "Absorb Health",            "EnchAbsorbHealthFFContact",          0x000AA155, EffectCategory::WeaponTrad, 20.f, 0, true,  "Absorb <mag> points of health from the target on hit." },
        { "Absorb Magicka",           "EnchAbsorbMagickaFFContact",         0x000AA156, EffectCategory::WeaponTrad, 25.f, 0, true,  "Absorb <mag> points of magicka from the target on hit." },
        { "Absorb Stamina",           "EnchAbsorbStaminaFFContact",         0x000AA157, EffectCategory::WeaponTrad, 25.f, 0, true,  "Absorb <mag> points of stamina from the target on hit." },
        { "Magicka Damage",           "EnchMagickaDamageFFContact",         0x0005B44F, EffectCategory::WeaponTrad, 30.f, 0, true,  "Target takes <mag> points of Magicka damage." },
        { "Stamina Damage",           "EnchStaminaDamageFFContact",         0x0005B450, EffectCategory::WeaponTrad, 30.f, 0, true,  "Target takes <mag> points of Stamina damage." },
        { "Soul Trap",                "EnchSoulTrapFFContact",              0x0005B452, EffectCategory::WeaponTrad,  1.f, 5, true,  "If target dies within <dur> seconds, fills a soul gem." },
        { "Paralysis",                "EnchParalysisFFContact",             0x000ACBB6, EffectCategory::WeaponTrad,  1.f, 3, true,  "Chance to paralyze the target for <dur> seconds." },
        { "Banish Daedra",            "EnchBanishFFContact",                0x000ACBB5, EffectCategory::WeaponTrad, 25.f, 0, true,  "Summoned Daedra up to level <mag> are sent back to Oblivion." },
        { "Turn Undead",              "EnchTurnUndeadFFContact",            0x0005B46B, EffectCategory::WeaponTrad, 25.f, 5, true,  "Undead up to level <mag> flee for <dur> seconds." },
        { "Fear (Flee)",              "EnchInfluenceConfDownFFContactHigh", 0x000BEE94, EffectCategory::WeaponTrad, 25.f, 10, true, "Creatures and people up to level <mag> flee from combat for <dur> seconds." },
        { "Silent Moons Lunar Burn",  "dunSilentMoonsEnchFFContact",        0x0003B0B1, EffectCategory::WeaponTrad, 20.f, 0, true,  "While the moons are out, burns the target for <mag> points of damage." },

        // --- Armor Core Stats & Regen ---
        { "Fortify Health",           "EnchFortifyHealthConstantSelf",      0x000493AA, EffectCategory::ArmorStats, 50.f, 0, false, "Increases your Health by <mag> points." },
        { "Fortify Magicka",          "EnchFortifyMagickaConstantSelf",     0x00049504, EffectCategory::ArmorStats, 50.f, 0, false, "Increases your Magicka by <mag> points." },
        { "Fortify Stamina",          "EnchFortifyStaminaConstantSelf",     0x00049507, EffectCategory::ArmorStats, 50.f, 0, false, "Increases your Stamina by <mag> points." },
        { "Fortify Health Regen",     "EnchFortifyHealRateConstantSelf",    0x0007A0F8, EffectCategory::ArmorStats, 50.f, 0, false, "Health regenerates <mag>% faster." },
        { "Fortify Magicka Regen",    "EnchFortifyMagickaRateConstantSelf", 0x0007A0FD, EffectCategory::ArmorStats, 50.f, 0, false, "Magicka regenerates <mag>% faster." },
        { "Fortify Stamina Regen",    "EnchFortifyStaminaRateConstantSelf", 0x0007A105, EffectCategory::ArmorStats, 50.f, 0, false, "Stamina regenerates <mag>% faster." },
        { "Fortify Carry Weight",     "EnchFortifyCarryConstantSelf",       0x0007A0F4, EffectCategory::ArmorStats, 50.f, 0, false, "Carrying capacity increased by <mag> points." },
        { "Fortify Unarmed Damage",   "AbFortifyUnarmedDamage",             0x000424E2, EffectCategory::ArmorStats, 25.f, 0, false, "Unarmed strikes do <mag> additional damage." },
        { "Fortify Armor Rating",     "EnchFortifyArmorRatingSelf",         0x00017120, EffectCategory::ArmorStats, 50.f, 0, false, "Increases Armor Rating by <mag> points." },

        // --- Armor Skills (Combat, Magic, Stealth, Crafting) ---
        { "Fortify One-Handed",       "EnchFortifyOneHandedConstantSelf",   0x0007A0FF, EffectCategory::ArmorSkills, 30.f, 0, false, "One-handed attacks do <mag>% more damage." },
        { "Fortify Two-Handed",       "EnchFortifyTwoHandedConstantSelf",   0x0007A106, EffectCategory::ArmorSkills, 30.f, 0, false, "Two-handed attacks do <mag>% more damage." },
        { "Fortify Archery (Bows)",   "EnchFortifyArcheryConstantSelf",     0x0007A0FE, EffectCategory::ArmorSkills, 30.f, 0, false, "Bows and crossbows do <mag>% more damage." },
        { "Fortify Block",            "EnchFortifyBlockConstantSelf",       0x0007A0F3, EffectCategory::ArmorSkills, 30.f, 0, false, "Blocking absorbs <mag>% more damage with your shield or weapon." },
        { "Fortify Heavy Armor",      "EnchFortifyHeavy ArmorConstantSelf", 0x0007A0F9, EffectCategory::ArmorSkills, 25.f, 0, false, "Increases Heavy Armor skill by <mag> points." },
        { "Fortify Light Armor",      "EnchFortifyLightArmorConstantSelf",  0x0007A0FB, EffectCategory::ArmorSkills, 25.f, 0, false, "Increases Light Armor skill by <mag> points." },
        { "Fortify Destruction",      "EnchFortifyDestructionConstantSelf", 0x0007A0F6, EffectCategory::ArmorSkills, 25.f, 0, false, "Destruction spells cost <mag>% less to cast." },
        { "Fortify Restoration",      "EnchFortifyRestorationConstantSelf", 0x0007A101, EffectCategory::ArmorSkills, 25.f, 0, false, "Restoration spells cost <mag>% less to cast." },
        { "Fortify Conjuration",      "EnchFortifyConjurationConstantSelf", 0x0007A0F5, EffectCategory::ArmorSkills, 25.f, 0, false, "Conjuration spells cost <mag>% less to cast." },
        { "Fortify Illusion",         "EnchFortifyIllusionConstantSelf",    0x0007A0FA, EffectCategory::ArmorSkills, 25.f, 0, false, "Illusion spells cost <mag>% less to cast." },
        { "Fortify Alteration",       "EnchFortifyAlterationConstantSelf",  0x0007A0F2, EffectCategory::ArmorSkills, 25.f, 0, false, "Alteration spells cost <mag>% less to cast." },
        { "Fortify Smithing",         "EnchFortifySmithingConstantSelf",    0x0007A102, EffectCategory::ArmorSkills, 30.f, 0, false, "Weapons and armor can be improved <mag>% better." },
        { "Fortify Alchemy",          "EnchFortifyAlchemyConstantSelf",     0x0008B65C, EffectCategory::ArmorSkills, 30.f, 0, false, "Created potions are <mag>% more powerful." },
        { "Fortify Enchanting",       "EnchRobesFortifyEnchantingConstantSelf", 0x00109632, EffectCategory::ArmorSkills, 25.f, 0, false, "New enchantments are <mag>% stronger." },
        { "Fortify Sneak",            "EnchFortifySneakConstantSelf",       0x0007A103, EffectCategory::ArmorSkills, 30.f, 0, false, "You are <mag>% harder to detect while sneaking." },
        { "Fortify Lockpicking",      "EnchFortifyLockpickingConstantSelf", 0x0007A0FC, EffectCategory::ArmorSkills, 30.f, 0, false, "Lockpicking is <mag>% easier." },
        { "Fortify Pickpocket",       "EnchFortifyPickpocketConstantSelf",  0x0007A100, EffectCategory::ArmorSkills, 30.f, 0, false, "Pickpocketing success is <mag>% higher." },
        { "Fortify Barter & Speech",  "EnchFortifySpeechcraftConstantSelf", 0x0007A104, EffectCategory::ArmorSkills, 25.f, 0, false, "Prices are <mag>% better and persuasion is easier." },

        // --- Armor Resistances & Utility ---
        { "Resist Magic",             "EnchResistMagicConstantSelf",        0x000B7A35, EffectCategory::ArmorResistUtility, 25.f, 0, false, "Increases Magic Resistance by <mag>%." },
        { "Resist Fire",              "EnchResistFireConstantSelf",         0x00048C8B, EffectCategory::ArmorResistUtility, 35.f, 0, false, "Increases Fire Resistance by <mag>%." },
        { "Resist Frost",             "EnchResistFrostConstantSelf",        0x00048F45, EffectCategory::ArmorResistUtility, 35.f, 0, false, "Increases Frost Resistance by <mag>%." },
        { "Resist Shock",             "EnchResistShocktConstantSelf",       0x00049295, EffectCategory::ArmorResistUtility, 35.f, 0, false, "Increases Shock Resistance by <mag>%." },
        { "Resist Poison",            "EnchResistPoisonConstantSelf",       0x000FF15E, EffectCategory::ArmorResistUtility, 50.f, 0, false, "Increases Poison Resistance by <mag>%." },
        { "Resist Disease",           "EnchResistDiseaseConstantSelf",      0x00100E60, EffectCategory::ArmorResistUtility, 50.f, 0, false, "Increases Disease Resistance by <mag>%." },
        { "Muffle (Silent Movement)", "EnchMuffleConstantSelf",             0x00092A57, EffectCategory::ArmorResistUtility,  1.f, 0, false, "Wearer is muffled and moves silently." },
        { "Waterbreathing",           "EnchWaterbreathingConstantSelf",     0x00092A48, EffectCategory::ArmorResistUtility,  1.f, 0, false, "Can breathe underwater without drowning." },
        { "Backstab (2x Sneak Dmg)",  "DBEnchBackstab",                     0x000FF15C, EffectCategory::ArmorResistUtility,  2.f, 0, false, "One-handed sneak attacks do double damage." },

        // --- Special Abilities ---
        { "Shout Recovery Cooldown",  "EnchFortifyShoutTimerConstantSelf",  0x0008850D, EffectCategory::SpecialAbility, 25.f, 0, false, "Time between shouts is reduced by <mag>%." },
        { "Movement Speed Boost",     "WispSpeedBuff",                      0x000EFC62, EffectCategory::SpecialAbility, 25.f, 0, false, "Increases movement speed by <mag>%." },
        { "Weapon Attack Speed",      "PerkDualFlurryWeaponSpeed",          0x00108A3E, EffectCategory::SpecialAbility, 20.f, 0, false, "Increases weapon swing speed by <mag>%." },
    };

    static ItemCategory ClassifyWeapon(RE::TESObjectWEAP* a_weap)
    {
        if (a_weap->IsOneHandedSword())  return ItemCategory::Sword;
        if (a_weap->IsOneHandedDagger()) return ItemCategory::Dagger;
        if (a_weap->IsOneHandedAxe())    return ItemCategory::WarAxe;
        if (a_weap->IsOneHandedMace())   return ItemCategory::Mace;
        if (a_weap->IsTwoHandedSword())  return ItemCategory::Greatsword;
        if (a_weap->IsTwoHandedAxe())    return ItemCategory::BattleaxeWarhammer;
        if (a_weap->IsBow())             return ItemCategory::Bow;
        if (a_weap->IsCrossbow())        return ItemCategory::Crossbow;
        if (a_weap->IsStaff())           return ItemCategory::Staff;
        return ItemCategory::Sword;
    }

    static ItemCategory ClassifyArmor(RE::TESObjectARMO* a_armo)
    {
        using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
        if (a_armo->IsShield() || a_armo->HasPartOf(Slot::kShield))
            return ItemCategory::Shield;

        // Slot masks for rings:
        // Slot::kRing is bit 6 (0x40, Right Ring).
        // Common left hand ring mod slots: slot 44 (bit 14), slot 49 (bit 19), slot 56 (bit 26), slot 60 (bit 30).
        constexpr uint32_t kLeftRingMask = (1u << 14) | (1u << 19) | (1u << 26) | (1u << 30);
        const uint32_t slotMask = a_armo->GetSlotMask().underlying();

        if (a_armo->HasPartOf(Slot::kRing) || (slotMask & kLeftRingMask) != 0)
            return ItemCategory::Ring;

        if (a_armo->HasPartOf(Slot::kAmulet))
            return ItemCategory::Amulet;

        const char* name = a_armo->GetName();
        if (name && name[0] != '\0')
        {
            if (CaseInsensitiveContains(name, "ring") || CaseInsensitiveContains(name, "band") || CaseInsensitiveContains(name, "loop"))
                return ItemCategory::Ring;
            if (CaseInsensitiveContains(name, "amulet") || CaseInsensitiveContains(name, "necklace") ||
                CaseInsensitiveContains(name, "locket") || CaseInsensitiveContains(name, "choker") || CaseInsensitiveContains(name, "pendant"))
                return ItemCategory::Amulet;
        }

        if (a_armo->HasPartOf(Slot::kHead) || a_armo->HasPartOf(Slot::kHair) || a_armo->HasPartOf(Slot::kCirclet))
            return ItemCategory::Helmet;
        if (a_armo->HasPartOf(Slot::kHands) || a_armo->HasPartOf(Slot::kForearms))
            return ItemCategory::Gauntlets;
        if (a_armo->HasPartOf(Slot::kFeet) || a_armo->HasPartOf(Slot::kCalves))
            return ItemCategory::Boots;
        if (a_armo->HasPartOf(Slot::kBody))
            return ItemCategory::BodyArmor;

        // Any other wearable armor / cloak / backpack / accessory / jewelry:
        return ItemCategory::AccessoriesAndCloaks;
    }

    // Constant (armor) effects ignore duration; some effects also ignore magnitude (Muffle, Waterbreathing).
    static void ApplyEffectFlags(CatalogEffect& a_ce, const RE::EffectSetting* a_mgef) noexcept
    {
        using Flag = RE::EffectSetting::EffectSettingData::Flag;
        a_ce.noDuration  = !a_ce.isWeapon;
        a_ce.noMagnitude = false;
        if (a_mgef)
        {
            if (a_mgef->data.flags.any(Flag::kNoDuration))  a_ce.noDuration  = true;
            if (a_mgef->data.flags.any(Flag::kNoMagnitude)) a_ce.noMagnitude = true;
        }
    }

    static void ApplySlotFlags(Slot& a_slot, const RE::EffectSetting* a_mgef) noexcept
    {
        using Flag = RE::EffectSetting::EffectSettingData::Flag;
        a_slot.noDuration  = !a_slot.isWeapon;
        a_slot.noMagnitude = false;
        if (a_mgef)
        {
            if (a_mgef->data.flags.any(Flag::kNoDuration))  a_slot.noDuration  = true;
            if (a_mgef->data.flags.any(Flag::kNoMagnitude)) a_slot.noMagnitude = true;
        }
    }

    static const CatalogEffect* FindCatalogEffect(const ForgeState& a_state, uint32_t a_formID) noexcept
    {
        for (const auto& ce : a_state.allEffects)
            if (ce.formID == a_formID)
                return &ce;
        return nullptr;
    }

    static void BuildCatalogs()
    {
        auto& state = ForgeState::Get();
        if (state.catalogsBuilt) return;

        auto* dataHandler = RE::TESDataHandler::GetSingleton();
        if (!dataHandler) return;

        std::lock_guard lock(state.mutex);
        if (state.catalogsBuilt) return;

        state.allItems.clear();
        state.allEffects.clear();

        // Track EnchantmentItems that are genuinely used on playable Weapons or Armors/Jewelry
        std::unordered_set<RE::EnchantmentItem*> genuineGearEnchants;

        // 1. Scan all playable Weapons
        for (auto* weap : dataHandler->GetFormArray<RE::TESObjectWEAP>())
        {
            if (!weap) continue;
            if (!weap->GetPlayable() || weap->IsBound()) continue;
            if ((weap->formFlags & 4) != 0) continue;

            const char* name = weap->GetName();
            if (!name || name[0] == '\0') continue;

            if (weap->formEnchanting)
            {
                genuineGearEnchants.insert(weap->formEnchanting);
                if (weap->formEnchanting->data.baseEnchantment)
                    genuineGearEnchants.insert(weap->formEnchanting->data.baseEnchantment);
            }

            CatalogItem ci;
            ci.formID   = weap->GetFormID();
            ci.name     = name;
            ci.category = ClassifyWeapon(weap);
            ci.isWeapon = true;
            ci.hasBaseEnchant = weap->formEnchanting != nullptr;
            if (auto* file = weap->GetFile(0))
                ci.pluginName = file->GetFilename();
            state.allItems.push_back(std::move(ci));
        }

        // 2. Scan all playable Armors, Shields, Rings, Amulets, Helmets, Boots, Gauntlets, Cloaks, Backpacks & Accessories
        for (auto* armo : dataHandler->GetFormArray<RE::TESObjectARMO>())
        {
            if (!armo) continue;
            if ((armo->formFlags & RE::TESObjectARMO::RecordFlags::kNonPlayable) != 0) continue;

            const char* name = armo->GetName();
            if (!name || name[0] == '\0') continue;

            ItemCategory cat = ClassifyArmor(armo);

            if (armo->formEnchanting)
            {
                genuineGearEnchants.insert(armo->formEnchanting);
                if (armo->formEnchanting->data.baseEnchantment)
                    genuineGearEnchants.insert(armo->formEnchanting->data.baseEnchantment);
            }

            CatalogItem ci;
            ci.formID   = armo->GetFormID();
            ci.name     = name;
            ci.category = cat;
            ci.isWeapon = false;
            ci.hasBaseEnchant = armo->formEnchanting != nullptr;
            if (auto* file = armo->GetFile(0))
                ci.pluginName = file->GetFilename();
            state.allItems.push_back(std::move(ci));
        }

        std::sort(state.allItems.begin(), state.allItems.end(),
            [](const CatalogItem& a, const CatalogItem& b) {
                return a.name < b.name;
            });

        // 3. Add all curated traditional Skyrim enchantments first
        std::unordered_set<uint32_t> seenEffectFormIDs;
        for (const auto& def : kTraditionalEffects)
        {
            RE::TESForm* foundForm = RE::TESForm::LookupByEditorID(def.editorID);
            if (!foundForm && def.formID != 0)
            {
                foundForm = RE::TESForm::LookupByID(def.formID);
            }
            if (foundForm)
            {
                uint32_t fid = foundForm->GetFormID();
                // Without editor-ID support (e.g. no powerofthree's Tweaks) some entries fall back to a
                // shared form ID (Chaos Damage / Fiery Soul Trap -> Fire Damage). Skip those duplicates;
                // the real effects are still picked up by the load-order scan below.
                if (seenEffectFormIDs.contains(fid))
                    continue;
                std::string desc = def.fallbackDesc;
                if (auto* mgef = foundForm->As<RE::EffectSetting>())
                {
                    const char* gameDesc = mgef->magicItemDescription.c_str();
                    if (gameDesc && std::strlen(gameDesc) >= 5)
                        desc = gameDesc;
                }

                CatalogEffect ce;
                ce.formID      = fid;
                ce.name        = def.label;
                ce.description = std::move(desc);
                ce.sourceInfo  = "Traditional Skyrim";
                ce.category    = def.category;
                ce.defaultMag  = def.defaultMag;
                ce.defaultDur  = def.defaultDur;
                ce.isWeapon    = def.isWeapon;
                ApplyEffectFlags(ce, foundForm->As<RE::EffectSetting>());
                state.allEffects.push_back(std::move(ce));
                seenEffectFormIDs.insert(fid);
            }
        }

        // 4. Scan genuine gear EnchantmentItem (ENCH) records across Vanilla + DLC + Mods
        for (auto* ench : dataHandler->GetFormArray<RE::EnchantmentItem>())
        {
            if (!ench) continue;

            // Skip food items
            if (ench->data.flags.any(RE::EnchantmentItem::EnchantmentFlag::kFoodItem))
                continue;

            // Only include EnchantmentItems that are actually used on playable Weapons/Armors,
            // or have wornRestrictions / baseEnchantment defined as real gear enchantments!
            bool isGearEnch = genuineGearEnchants.contains(ench) ||
                              (ench->data.wornRestrictions != nullptr) ||
                              (ench->data.baseEnchantment != nullptr);
            if (!isGearEnch)
                continue;

            const char* enchName = ench->GetFullName();

            for (auto* eff : ench->effects)
            {
                if (!eff || !eff->baseEffect) continue;
                auto* mgef = eff->baseEffect;
                uint32_t fid = mgef->GetFormID();
                if (seenEffectFormIDs.contains(fid)) continue;

                const char* mgefName = mgef->GetFullName();
                if (!mgefName || mgefName[0] == '\0' || mgefName[0] == '_')
                    continue;

                std::string fileStr = "In-Game";
                if (auto* file = mgef->GetFile(0))
                {
                    fileStr = file->GetFilename();
                }

                // Filter out Hearthfire, hidden UI effects, script/trap/disease effects, and effects without descriptions
                if (IsJunkOrNonEnchantmentEffect(mgef, mgefName, fileStr))
                    continue;

                bool validWeap  = IsEffectValidForWeapon(mgef);
                bool validArmor = IsEffectValidForArmor(mgef);
                if (!validWeap && !validArmor)
                    continue;

                seenEffectFormIDs.insert(fid);

                std::string displayName = mgefName;
                if (enchName && enchName[0] != '\0' && std::string_view(enchName) != std::string_view(mgefName))
                {
                    displayName = std::string(mgefName) + " (" + enchName + ")";
                }

                float defMag = eff->effectItem.magnitude > 0.f ? eff->effectItem.magnitude : 25.f;
                int defDur   = static_cast<int>(eff->effectItem.duration);

                CatalogEffect ce;
                ce.formID      = fid;
                ce.name        = std::move(displayName);
                ce.description = mgef->magicItemDescription.c_str();
                ce.sourceInfo  = std::move(fileStr);
                ce.category    = EffectCategory::InGameDynamic;
                ce.defaultMag  = defMag;
                ce.defaultDur  = defDur;
                ce.isWeapon    = validWeap;
                ApplyEffectFlags(ce, mgef);
                state.allEffects.push_back(std::move(ce));
            }
        }

        state.catalogsBuilt = true;
        SKSE::log::info("[EF] Built catalogs: {} playable items, {} genuine gear enchantments.",
            state.allItems.size(), state.allEffects.size());
    }

    static bool HasBaseEnchantment(uint32_t a_formID) noexcept
    {
        auto* form = RE::TESForm::LookupByID(a_formID);
        auto* ench = form ? form->As<RE::TESEnchantableForm>() : nullptr;
        return ench && ench->formEnchanting != nullptr;
    }

    static bool RollRandomItemInternal(ForgeState& state, ItemCategory cat)
    {
        std::vector<const CatalogItem*> candidates;
        candidates.reserve(256);

        // Prefer unenchanted base items first so random rolls produce clean base gear
        for (const auto& item : state.allItems)
        {
            if (cat != ItemCategory::All && item.category != cat)
                continue;

            auto* form = RE::TESForm::LookupByID(item.formID);
            if (auto* enchForm = form ? form->As<RE::TESEnchantableForm>() : nullptr)
            {
                if (enchForm->formEnchanting != nullptr)
                    continue;
            }
            candidates.push_back(&item);
        }

        // Fallback to any item in that category if all were pre-enchanted
        if (candidates.empty())
        {
            for (const auto& item : state.allItems)
            {
                if (cat == ItemCategory::All || item.category == cat)
                    candidates.push_back(&item);
            }
        }

        if (candidates.empty())
        {
            state.SetResult("No items found in that category!", true);
            return false;
        }

        static std::mt19937 rng{ std::random_device{}() };
        std::uniform_int_distribution<std::size_t> dist(0, candidates.size() - 1);
        const CatalogItem* chosen = candidates[dist(rng)];

        int cleared = state.EnforceTargetType(chosen->isWeapon);
        state.targetBaseFormID   = chosen->formID;
        state.targetBaseName     = chosen->name + " (" + chosen->pluginName + ")";
        state.targetFromEquipped = false;
        state.replaceEquipped    = false;
        state.targetHasBaseEnchantment = HasBaseEnchantment(chosen->formID);
        if (cleared > 0)
        {
            state.SetResult("Rolled random item: " + chosen->name +
                " (cleared " + std::to_string(cleared) + " incompatible enchantment slot(s)).");
        }
        else
        {
            state.SetResult("Rolled random item: " + chosen->name);
        }
        return true;
    }

    static std::string GetEquippedSlotLabel(RE::TESBoundObject* obj, RE::InventoryEntryData* entry, RE::PlayerCharacter* player)
    {
        if (!obj) return "Equipped Item";

        if (obj->IsWeapon())
        {
            if (player && player->GetEquippedObject(false) == obj)
                return "Weapon (Right Hand)";
            if (player && player->GetEquippedObject(true) == obj)
                return "Off-Hand / Left Weapon";
            return "Equipped Weapon";
        }

        if (auto* armor = obj->As<RE::TESObjectARMO>())
        {
            const auto mask = armor->GetSlotMask().underlying();

            // Left Hand Ring slots (commonly 44, 49, 56)
            if (mask & (1 << 14) || mask & (1 << 19) || mask & (1 << 26))
                return "Left Hand Ring";
            // Cloak / Cape (commonly 46)
            if (mask & (1 << 16))
                return "Cloak / Cape";
            // Backpack / Quiver (commonly 47)
            if (mask & (1 << 17))
                return "Backpack / Quiver";
            // Earrings (commonly 43, 55)
            if (mask & (1 << 13) || mask & (1 << 25))
                return "Earrings / Ears";
            // Vanilla slots
            if (mask & (1 << 6))
                return "Ring (Right Hand)";
            if (mask & (1 << 5))
                return "Amulet / Necklace";
            if (mask & (1 << 2))
                return "Body Armor / Robes";
            if (mask & (1 << 0) || mask & (1 << 1) || mask & (1 << 12))
                return "Head / Circlet / Hood";
            if (mask & (1 << 3) || mask & (1 << 4))
                return "Gauntlets / Gloves";
            if (mask & (1 << 7) || mask & (1 << 8))
                return "Boots / Shoes";
            if (mask & (1 << 9))
                return "Shield";
            if (mask & (1 << 24))
                return "Belt / Waist";
            if (mask & (1 << 10))
                return "Tail";

            return "Accessory (Modded Slot)";
        }

        return "Equipped Item";
    }

    static void RefreshEquippedItemsInternal()
    {
        auto& state = ForgeState::Get();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        std::vector<EquippedItemEntry> list;
        std::unordered_set<uint32_t> addedForms;

        auto addEntry = [&](RE::TESBoundObject* obj, RE::InventoryEntryData* entry) {
            if (!obj) return;
            uint32_t fid = obj->GetFormID();
            if (addedForms.count(fid)) return;
            addedForms.insert(fid);

            EquippedItemEntry e;
            e.formID   = fid;
            e.isWeapon = obj->IsWeapon();

            // Name
            const char* dispName = entry ? entry->GetDisplayName() : nullptr;
            if (dispName && dispName[0] != '\0')
                e.name = dispName;
            else if (obj->GetName() && obj->GetName()[0] != '\0')
                e.name = obj->GetName();
            else
                e.name = "Unnamed Equipped Item";

            // Plugin source
            auto* file = obj->GetFile(0);
            e.pluginName = file ? file->GetFilename() : "In-Game / Dynamic";

            // Slot label
            e.slotLabel = GetEquippedSlotLabel(obj, entry, player);

            // Enchantment info
            if (auto* ef = obj->As<RE::TESEnchantableForm>())
                e.hasBaseEnchant = ef->formEnchanting != nullptr;
            if (entry && entry->IsEnchanted())
            {
                e.isEnchanted = true;
                if (auto* ench = entry->GetEnchantment())
                {
                    if (ench->GetName() && ench->GetName()[0] != '\0')
                        e.enchantName = ench->GetName();
                    else
                        e.enchantName = "Custom Enchantment";
                }
            }
            else if (auto* ench = obj->As<RE::TESEnchantableForm>() ? obj->As<RE::TESEnchantableForm>()->formEnchanting : nullptr)
            {
                e.isEnchanted = true;
                if (ench->GetName() && ench->GetName()[0] != '\0')
                    e.enchantName = ench->GetName();
                else
                    e.enchantName = "Base Enchantment";
            }

            list.push_back(std::move(e));
        };

        // 1. Scan player's inventory changes for all worn items (catches ALL modded slots: rings, cloaks, earrings, etc.)
        auto* invChanges = player->GetInventoryChanges(false);
        if (invChanges && invChanges->entryList)
        {
            for (auto* entry : *invChanges->entryList)
            {
                if (entry && entry->object && entry->IsWorn())
                {
                    addEntry(entry->object, entry);
                }
            }
        }

        // 2. Scan right and left hand
        if (auto* rh = player->GetEquippedObject(false))
        {
            if (auto* bo = rh->As<RE::TESBoundObject>())
                addEntry(bo, nullptr);
        }
        if (auto* lh = player->GetEquippedObject(true))
        {
            if (auto* bo = lh->As<RE::TESBoundObject>())
                addEntry(bo, nullptr);
        }

        // 3. Fallback scan for standard and common modded worn armor slots
        using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
        static const std::array<Slot, 12> kScanSlots = {
            Slot::kBody,
            static_cast<Slot>(static_cast<uint32_t>(Slot::kHead) | static_cast<uint32_t>(Slot::kCirclet)),
            Slot::kHands,
            Slot::kFeet,
            Slot::kRing,
            Slot::kAmulet,
            Slot::kShield,
            static_cast<Slot>(1 << 14), // Slot 44 (Left Hand Ring / Face)
            static_cast<Slot>(1 << 16), // Slot 46 (Cloaks / Capes)
            static_cast<Slot>(1 << 17), // Slot 47 (Backpacks)
            static_cast<Slot>(1 << 19), // Slot 49 (Left Hand Ring alt)
            static_cast<Slot>(1 << 25)  // Slot 55 (Earrings)
        };
        for (auto s : kScanSlots)
        {
            if (auto* arm = player->GetWornArmor(s))
            {
                addEntry(arm, nullptr);
            }
        }

        // Sort items logically: Weapons first, then by slot label, then by name
        std::sort(list.begin(), list.end(), [](const EquippedItemEntry& a, const EquippedItemEntry& b) {
            if (a.isWeapon != b.isWeapon)
                return a.isWeapon > b.isWeapon;
            if (a.slotLabel != b.slotLabel)
                return a.slotLabel < b.slotLabel;
            return a.name < b.name;
        });

        std::lock_guard lock(state.mutex);
        state.equippedItems = std::move(list);
    }

    static void CaptureBaseItem(int slotCode)
    {
        auto& state  = ForgeState::Get();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        RE::TESBoundObject* item = nullptr;

        if (slotCode == 0) // Right hand
        {
            auto* form = player->GetEquippedObject(false);
            if (form) item = form->As<RE::TESBoundObject>();
        }
        else if (slotCode == 1) // Left hand
        {
            auto* form = player->GetEquippedObject(true);
            if (form) item = form->As<RE::TESBoundObject>();
        }
        else
        {
            using Slot = RE::BGSBipedObjectForm::BipedObjectSlot;
            Slot mask  = Slot::kBody;
            if      (slotCode == 3) mask = static_cast<Slot>(static_cast<uint32_t>(Slot::kHead) | static_cast<uint32_t>(Slot::kHair) | static_cast<uint32_t>(Slot::kCirclet));
            else if (slotCode == 4) mask = Slot::kRing;
            else if (slotCode == 5) mask = Slot::kAmulet;
            else if (slotCode == 6) mask = Slot::kHands;
            else if (slotCode == 7) mask = Slot::kFeet;
            else if (slotCode == 8) mask = Slot::kShield;

            item = player->GetWornArmor(mask);
        }

        std::lock_guard lock(state.mutex);
        if (item)
        {
            int cleared = state.EnforceTargetType(item->IsWeapon());
            state.targetBaseFormID   = item->GetFormID();
            state.targetBaseName     = item->GetName();
            state.randomCategoryMode = ItemCategory::All;
            state.rollRandomOnForge  = false;
            state.targetFromEquipped = true;
            state.targetHasBaseEnchantment = HasBaseEnchantment(item->GetFormID());
            if (state.targetBaseName.empty())
                state.targetBaseName = "Selected Equipped Item";
            if (cleared > 0)
            {
                state.SetResult("Captured equipped: " + state.targetBaseName +
                    " (cleared " + std::to_string(cleared) + " incompatible enchantment slot(s)).");
            }
            else
            {
                state.SetResult("Captured equipped: " + state.targetBaseName);
            }
        }
        else
        {
            state.SetResult("Nothing equipped in that slot!", true);
        }
    }

    static RE::ExtraDataList* FindWornExtraList(RE::PlayerCharacter* a_player, RE::FormID a_formID, RE::TESBoundObject** a_outObj);

    // 1.3.0: extracts the enchantment of ANY equipped item (weapon, armour, jewellery,
    // modded slots). 1.2.0 only read the right-hand weapon.
    static void ExtractEnchantmentFromForm(RE::FormID a_formID)
    {
        auto& state  = ForgeState::Get();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        RE::EnchantmentItem* enchant = nullptr;
        RE::TESBoundObject*  obj     = nullptr;
        if (auto* xList = FindWornExtraList(player, a_formID, &obj))
        {
            if (auto* xEnch = xList->GetByType<RE::ExtraEnchantment>())
                enchant = xEnch->enchantment;
        }
        if (!obj)
            obj = RE::TESForm::LookupByID<RE::TESBoundObject>(a_formID);
        if (!enchant && obj)
        {
            if (auto* ef = obj->As<RE::TESEnchantableForm>())
                enchant = ef->formEnchanting;
        }
        const bool isWeapon = obj && obj->IsWeapon();
        const std::string itemName = obj && obj->GetName() ? obj->GetName() : "that item";

        std::lock_guard lock(state.mutex);
        if (!enchant)
        {
            state.SetResult("No enchantment found on " + itemName + ".", true);
            return;
        }

        // Slots of the other item type can't be combined with these effects
        state.EnforceTargetType(isWeapon);

        // Fill the selected slot first, then the next free slots (wrapping around),
        // so enchantments from several items can be combined.
        std::vector<int> order;
        const int start = std::clamp(state.selectedSlot, 0, 4);
        order.push_back(start);
        for (int k = 1; k < 5; ++k)
        {
            const int idx = (start + k) % 5;
            if (!state.slots[idx].active)
                order.push_back(idx);
        }

        uint32_t filled = 0;
        uint32_t total  = 0;
        for (uint32_t i = 0; i < enchant->effects.size(); ++i)
        {
            auto* eff = enchant->effects[i];
            if (!eff || !eff->baseEffect) continue;
            ++total;
            if (filled >= order.size()) continue;

            auto& slot        = state.slots[order[filled]];
            slot = Slot{};
            slot.effectFormID = eff->baseEffect->GetFormID();
            slot.label        = eff->baseEffect->GetFullName();
            slot.rawDesc      = eff->baseEffect->magicItemDescription.c_str()
                                ? eff->baseEffect->magicItemDescription.c_str() : "";
            slot.magnitude    = eff->effectItem.magnitude;
            slot.duration     = eff->effectItem.duration;
            slot.area         = eff->effectItem.area;
            slot.isWeapon     = isWeapon;
            slot.active       = true;
            slot.defaultMag   = slot.magnitude > 0.f ? slot.magnitude : 25.f;
            slot.defaultDur   = slot.duration;
            if (const auto* ce = FindCatalogEffect(state, slot.effectFormID))
            {
                slot.defaultMag = ce->defaultMag;
                slot.defaultDur = ce->defaultDur;
            }
            ApplySlotFlags(slot, eff->baseEffect);
            state.ClampSlot(slot);
            ++filled;
        }
        if (filled > 0)
            state.selectedSlot = order[filled - 1];
        std::string msg = "Extracted " + std::to_string(filled) + (isWeapon ? " weapon" : " armor") +
                          " effect(s) from " + itemName + " starting at slot " + std::to_string(start + 1) + ".";
        if (total > filled)
            msg += " " + std::to_string(total - filled) + " didn't fit: free a slot first.";
        state.SetResult(msg, total > filled && filled == 0);
    }

    static void ExtractEnchantment(int slotCode)
    {
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;
        // slot 1 = right hand (the button above the slots)
        auto* form = slotCode == 1 ? player->GetEquippedObject(false) : nullptr;
        if (!form)
        {
            auto& state = ForgeState::Get();
            std::lock_guard lock(state.mutex);
            state.SetResult("Nothing equipped in your right hand.", true);
            return;
        }
        ExtractEnchantmentFromForm(form->GetFormID());
    }

    // -----------------------------------------------------------------------
    // Presets: Data/SKSE/Plugins/EnchantmentForge_Presets.ini
    //   [Preset Name]
    //   Type = Weapon | Armor
    //   ItemName = optional custom name
    //   Charge = 3000
    //   Slot1 = Skyrim.esm|0x04605A|25|0|0     (plugin | local form ID | power | duration | area)
    // Effects are stored by plugin + local ID so presets survive load-order changes.
    // -----------------------------------------------------------------------
    static constexpr const char* kPresetPath = "Data/SKSE/Plugins/EnchantmentForge_Presets.ini";

    struct PresetSlot
    {
        std::string plugin;
        uint32_t    localID  = 0;
        float       mag      = 25.f;
        int         dur      = 0;
        int         area     = 0;
    };

    struct Preset
    {
        std::string             name;
        bool                    isWeapon = false;
        std::string             itemName;
        float                   charge   = 3000.f;
        std::vector<PresetSlot> slots;
    };

    static std::vector<Preset> g_presets;
    static bool                g_presetsLoaded = false;

    static std::string TrimCopy(std::string_view a_sv)
    {
        std::size_t b = 0, e = a_sv.size();
        while (b < e && std::isspace(static_cast<unsigned char>(a_sv[b]))) ++b;
        while (e > b && std::isspace(static_cast<unsigned char>(a_sv[e - 1]))) --e;
        return std::string(a_sv.substr(b, e - b));
    }

    static std::vector<std::string> SplitPipe(const std::string& a_s)
    {
        std::vector<std::string> out;
        std::size_t start = 0;
        while (true)
        {
            auto pos = a_s.find('|', start);
            out.push_back(TrimCopy(std::string_view(a_s).substr(start, pos == std::string::npos ? std::string::npos : pos - start)));
            if (pos == std::string::npos) break;
            start = pos + 1;
        }
        return out;
    }

    static void PublishPresetNames()
    {
        auto& state = ForgeState::Get();
        std::vector<std::string> names;
        names.reserve(g_presets.size());
        for (const auto& p : g_presets) names.push_back(p.name);

        std::lock_guard lock(state.mutex);
        state.presetNames = std::move(names);
        if (state.selectedPreset >= static_cast<int>(state.presetNames.size()))
            state.selectedPreset = static_cast<int>(state.presetNames.size()) - 1;
    }

    static void LoadPresetsFile()
    {
        g_presets.clear();
        std::ifstream file(kPresetPath);
        if (file.is_open())
        {
            std::string line;
            Preset* cur = nullptr;
            while (std::getline(file, line))
            {
                std::string t = TrimCopy(line);
                if (t.empty() || t[0] == ';' || t[0] == '#') continue;
                if (t.front() == '[' && t.back() == ']')
                {
                    g_presets.push_back(Preset{});
                    cur = &g_presets.back();
                    cur->name = TrimCopy(std::string_view(t).substr(1, t.size() - 2));
                    continue;
                }
                if (!cur) continue;
                auto eq = t.find('=');
                if (eq == std::string::npos) continue;
                std::string key = TrimCopy(std::string_view(t).substr(0, eq));
                std::string val = TrimCopy(std::string_view(t).substr(eq + 1));

                if (key == "Type")          cur->isWeapon = (val == "Weapon");
                else if (key == "ItemName") cur->itemName = val;
                else if (key == "Charge")   cur->charge   = std::strtof(val.c_str(), nullptr);
                else if (key.rfind("Slot", 0) == 0)
                {
                    auto parts = SplitPipe(val);
                    if (parts.size() < 4) continue;
                    PresetSlot ps;
                    ps.plugin  = parts[0];
                    ps.localID = static_cast<uint32_t>(std::strtoul(parts[1].c_str(), nullptr, 0));
                    ps.mag     = std::strtof(parts[2].c_str(), nullptr);
                    ps.dur     = static_cast<int>(std::strtol(parts[3].c_str(), nullptr, 10));
                    ps.area    = parts.size() > 4 ? static_cast<int>(std::strtol(parts[4].c_str(), nullptr, 10)) : 0;
                    if (cur->slots.size() < 5) cur->slots.push_back(std::move(ps));
                }
            }
            // Drop unnamed / empty sections
            std::erase_if(g_presets, [](const Preset& p) { return p.name.empty(); });
        }
        g_presetsLoaded = true;
        PublishPresetNames();
        SKSE::log::info("[EF] Loaded {} preset(s) from {}", g_presets.size(), kPresetPath);
    }

    static bool SavePresetsFile()
    {
        std::ofstream file(kPresetPath, std::ios::trunc);
        if (!file.is_open())
        {
            SKSE::log::error("[EF] Could not write {}", kPresetPath);
            return false;
        }
        file << "; Enchantment Forge presets. Managed in-game; safe to edit or share.\n";
        file << "; SlotN = Plugin | LocalFormID | Power | Duration | Area\n\n";
        for (const auto& p : g_presets)
        {
            file << '[' << p.name << "]\n";
            file << "Type = " << (p.isWeapon ? "Weapon" : "Armor") << '\n';
            if (!p.itemName.empty()) file << "ItemName = " << p.itemName << '\n';
            file << "Charge = " << static_cast<int>(p.charge) << '\n';
            for (std::size_t i = 0; i < p.slots.size(); ++i)
            {
                const auto& s = p.slots[i];
                char idBuf[16];
                std::snprintf(idBuf, sizeof(idBuf), "0x%06X", s.localID);
                file << "Slot" << (i + 1) << " = " << s.plugin << " | " << idBuf << " | "
                     << static_cast<int>(s.mag) << " | " << s.dur << " | " << s.area << '\n';
            }
            file << '\n';
        }
        return true;
    }

    static std::string SanitizePresetName(std::string a_name)
    {
        for (auto& c : a_name)
            if (c == '[' || c == ']' || c == '|' || c == '=' || c == ';' || c == '#' || c == '\r' || c == '\n')
                c = ' ';
        return TrimCopy(a_name);
    }

    static void SavePresetFromState(const std::string& a_rawName)
    {
        auto& state = ForgeState::Get();
        const std::string name = SanitizePresetName(a_rawName);

        std::lock_guard lock(state.mutex);
        if (name.empty())
        {
            state.SetResult("Type a preset name first.", true);
            return;
        }

        Preset p;
        p.name     = name;
        p.itemName = SanitizePresetName(state.customItemName);
        p.charge   = state.maxCharge;
        bool typeKnown = state.targetHasType;
        p.isWeapon = state.targetIsWeapon;

        int skipped = 0;
        for (const auto& s : state.slots)
        {
            if (!s.active || s.effectFormID == 0) continue;
            auto* form = RE::TESForm::LookupByID(s.effectFormID);
            auto* file = form ? form->GetFile(0) : nullptr;
            if (!file) { ++skipped; continue; }   // runtime-created effects can't be saved

            if (!typeKnown) { p.isWeapon = s.isWeapon; typeKnown = true; }

            PresetSlot ps;
            ps.plugin  = file->GetFilename();
            ps.localID = file->IsLight() ? (s.effectFormID & 0xFFF) : (s.effectFormID & 0xFFFFFF);
            ps.mag     = s.magnitude;
            ps.dur     = s.duration;
            ps.area    = s.area;
            p.slots.push_back(std::move(ps));
        }

        if (p.slots.empty())
        {
            state.SetResult("Nothing to save: add at least one enchantment to a slot first.", true);
            return;
        }

        bool replaced = false;
        for (auto& existing : g_presets)
        {
            if (existing.name == p.name) { existing = p; replaced = true; break; }
        }
        if (!replaced) g_presets.push_back(p);

        if (!SavePresetsFile())
        {
            state.SetResult("Error: could not write EnchantmentForge_Presets.ini", true);
            return;
        }

        std::vector<std::string> names;
        for (const auto& pr : g_presets) names.push_back(pr.name);
        state.presetNames = std::move(names);
        for (int i = 0; i < static_cast<int>(state.presetNames.size()); ++i)
            if (state.presetNames[i] == p.name) state.selectedPreset = i;

        std::string msg = (replaced ? "Updated preset '" : "Saved preset '") + p.name + "' (" + std::to_string(p.slots.size()) + " enchantments)";
        if (skipped > 0) msg += ", skipped " + std::to_string(skipped) + " runtime effect(s)";
        state.SetResult(msg + ".");
    }

    static void LoadPresetIntoState(const std::string& a_name)
    {
        auto& state = ForgeState::Get();
        auto* dh    = RE::TESDataHandler::GetSingleton();

        const Preset* preset = nullptr;
        for (const auto& p : g_presets)
            if (p.name == a_name) { preset = &p; break; }

        std::lock_guard lock(state.mutex);
        if (!preset || !dh)
        {
            state.SetResult("Preset not found.", true);
            return;
        }

        if (state.targetHasType && state.targetIsWeapon != preset->isWeapon)
        {
            state.SetResult(std::string("'") + preset->name + "' is a " + (preset->isWeapon ? "weapon" : "armor/jewelry") +
                " preset. Pick a " + (preset->isWeapon ? "weapon" : "armor or jewelry") + " item first.", true);
            return;
        }

        state.EnforceTargetType(preset->isWeapon);
        for (auto& s : state.slots) s = Slot{};

        int loaded = 0, missing = 0;
        for (const auto& ps : preset->slots)
        {
            const RE::FormID fid = dh->LookupFormID(ps.localID, ps.plugin);
            auto* mgef = fid ? RE::TESForm::LookupByID<RE::EffectSetting>(fid) : nullptr;
            if (!mgef || loaded >= 5) { ++missing; continue; }

            auto& slot        = state.slots[loaded];
            slot.active       = true;
            slot.effectFormID = fid;
            slot.isWeapon     = preset->isWeapon;
            slot.magnitude    = ps.mag;
            slot.duration     = ps.dur;
            slot.area         = ps.area;
            if (const auto* ce = FindCatalogEffect(state, fid))
            {
                slot.label      = ce->name;
                slot.rawDesc    = ce->description;
                slot.defaultMag = ce->defaultMag;
                slot.defaultDur = ce->defaultDur;
            }
            else
            {
                slot.label      = mgef->GetFullName() ? mgef->GetFullName() : "Effect";
                slot.rawDesc    = mgef->magicItemDescription.c_str() ? mgef->magicItemDescription.c_str() : "";
                slot.defaultMag = ps.mag > 0.f ? ps.mag : 25.f;
                slot.defaultDur = ps.dur;
            }
            ApplySlotFlags(slot, mgef);
            state.ClampSlot(slot);
            ++loaded;
        }

        std::memset(state.customItemName, 0, sizeof(state.customItemName));
        if (!preset->itemName.empty())
            std::snprintf(state.customItemName, sizeof(state.customItemName), "%s", preset->itemName.c_str());
        if (preset->charge > 0.f)
            state.maxCharge = std::clamp(preset->charge, 500.f, 20000.f);
        state.selectedSlot = loaded < 5 ? loaded : 0;

        std::string msg = "Loaded preset '" + preset->name + "' (" + std::to_string(loaded) + " enchantments)";
        if (missing > 0) msg += ", " + std::to_string(missing) + " effect(s) missing from your load order";
        state.SetResult(msg + ".", missing > 0 && loaded == 0);
    }

    static void DeletePreset(const std::string& a_name)
    {
        auto& state = ForgeState::Get();
        auto before = g_presets.size();
        std::erase_if(g_presets, [&](const Preset& p) { return p.name == a_name; });
        if (g_presets.size() == before)
        {
            std::lock_guard lock(state.mutex);
            state.SetResult("Preset not found.", true);
            return;
        }
        SavePresetsFile();
        PublishPresetNames();
        std::lock_guard lock(state.mutex);
        state.SetResult("Deleted preset '" + a_name + "'.");
    }

    // -----------------------------------------------------------------------
    // Earned Mode helpers: gold + filled soul gems in the player's inventory
    // -----------------------------------------------------------------------
    static constexpr RE::FormID kGoldFormID = 0x0000000F;

    // Only gems whose BASE form is filled (vanilla "Petty Soul Gem (Filled)" etc.).
    // Reusable gems that store their soul in ExtraSoul (Azura's Star, Black Star) are never consumed.
    static bool IsConsumableFilledGem(RE::TESBoundObject* a_obj) noexcept
    {
        auto* gem = a_obj ? a_obj->As<RE::TESSoulGem>() : nullptr;
        return gem && gem->GetContainedSoul() != RE::SOUL_LEVEL::kNone;
    }

    static void RefreshResourcesInternal()
    {
        auto& state  = ForgeState::Get();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        int gold = 0;
        int gems = 0;
        auto inv = player->GetInventory([](RE::TESBoundObject& a_obj) {
            return a_obj.GetFormID() == kGoldFormID || IsConsumableFilledGem(&a_obj);
        });
        for (const auto& [obj, data] : inv)
        {
            if (!obj || data.first <= 0) continue;
            if (obj->GetFormID() == kGoldFormID) gold += data.first;
            else                                 gems += data.first;
        }

        float skill = 15.0f;
        if (auto* avo = player->AsActorValueOwner())
            skill = avo->GetActorValue(RE::ActorValue::kEnchanting);

        std::lock_guard lock(state.mutex);
        state.playerGold           = gold;
        state.playerFilledSoulGems = gems;
        state.playerEnchantSkill   = skill;
    }



    // Removes a_count filled soul gems, smallest souls first. Returns how many were removed.
    static int ConsumeSoulGems(RE::PlayerCharacter* a_player, int a_count)
    {
        if (a_count <= 0) return 0;

        auto inv = a_player->GetInventory([](RE::TESBoundObject& a_obj) { return IsConsumableFilledGem(&a_obj); });
        std::vector<std::pair<RE::TESBoundObject*, int>> gems;
        for (const auto& [obj, data] : inv)
            if (obj && data.first > 0)
                gems.emplace_back(obj, data.first);

        std::sort(gems.begin(), gems.end(), [](const auto& a, const auto& b) {
            return a.first->As<RE::TESSoulGem>()->GetContainedSoul() < b.first->As<RE::TESSoulGem>()->GetContainedSoul();
        });

        int removed = 0;
        for (auto& [obj, have] : gems)
        {
            if (removed >= a_count) break;
            int take = (std::min)(have, a_count - removed);
            a_player->RemoveItem(obj, take, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
            removed += take;
        }
        return removed;
    }

    // Finds the ExtraDataList of the equipped instance of a_formID (right/left hand or worn armor)
    static RE::ExtraDataList* FindWornExtraList(RE::PlayerCharacter* a_player, RE::FormID a_formID, RE::TESBoundObject** a_outObj)
    {
        auto* invChanges = a_player->GetInventoryChanges(false);
        if (!invChanges || !invChanges->entryList) return nullptr;

        for (auto* entry : *invChanges->entryList)
        {
            if (!entry || !entry->object || entry->object->GetFormID() != a_formID || !entry->extraLists)
                continue;
            for (auto* xList : *entry->extraLists)
            {
                if (xList && (xList->HasType(RE::ExtraDataType::kWorn) || xList->HasType(RE::ExtraDataType::kWornLeft)))
                {
                    if (a_outObj) *a_outObj = entry->object;
                    return xList;
                }
            }
        }
        return nullptr;
    }

    static void ExecuteNativeForge()
    {
        auto& state  = ForgeState::Get();
        auto* player = RE::PlayerCharacter::GetSingleton();
        if (!player) return;

        std::unique_lock lock(state.mutex);

        const bool inPlace = state.replaceEquipped && state.targetFromEquipped;

        // If user enabled "Roll new random item on Forge", roll a fresh item from the chosen category!
        if (!inPlace && state.rollRandomOnForge && state.randomCategoryMode != ItemCategory::All)
        {
            RollRandomItemInternal(state, state.randomCategoryMode);
        }

        auto* baseObj = RE::TESForm::LookupByID<RE::TESBoundObject>(state.targetBaseFormID);
        if (!baseObj)
        {
            state.SetResult("Error: Please select a Base Item or Random Category first!", true);
            return;
        }

        const bool isTargetWeapon = baseObj->IsWeapon();
        state.EnforceTargetType(isTargetWeapon);

        RE::BSTArray<RE::Effect> effects;
        for (int i = 0; i < 5; ++i)
        {
            auto& slot = state.slots[i];
            if (!slot.active) continue;

            if (slot.effectFormID == 0 && !slot.label.empty())
            {
                for (const auto& ce : state.allEffects)
                {
                    if (ce.name == slot.label && ce.isWeapon == isTargetWeapon)
                    {
                        slot.effectFormID = ce.formID;
                        slot.isWeapon     = ce.isWeapon;
                        break;
                    }
                }
            }
            if (slot.effectFormID == 0) continue;

            if (slot.isWeapon != isTargetWeapon)
                continue;

            auto* mgef = RE::TESForm::LookupByID<RE::EffectSetting>(slot.effectFormID);
            if (!mgef) continue;

            if (isTargetWeapon && !IsEffectValidForWeapon(mgef))
                continue;
            if (!isTargetWeapon && !IsEffectValidForArmor(mgef))
                continue;

            // Enforce Balanced Mode / MaxMagnitude limits even if the UI was bypassed
            state.ClampSlot(slot);

            RE::Effect eff;
            eff.baseEffect           = mgef;
            eff.effectItem.magnitude = slot.magnitude;
            eff.effectItem.duration  = slot.noDuration ? 0u : static_cast<uint32_t>(slot.duration);
            eff.effectItem.area      = static_cast<uint32_t>(slot.area);
            eff.cost                 = 0.0f;
            effects.push_back(eff);
        }

        if (effects.empty())
        {
            state.SetResult(isTargetWeapon
                ? "Error: Please select at least 1 Weapon enchantment for this weapon!"
                : "Error: Please select at least 1 Armor/Jewelry enchantment for this item!", true);
            return;
        }

        // Re-enchant in place: make sure the item is still equipped before paying anything
        RE::ExtraDataList*  wornList = nullptr;
        RE::TESBoundObject* wornObj  = nullptr;
        if (inPlace)
        {
            wornList = FindWornExtraList(player, baseObj->GetFormID(), &wornObj);
            if (!wornList || !wornObj)
            {
                state.SetResult("Error: That item is no longer equipped. Refresh the Equipped list and select it again.", true);
                return;
            }
        }

        // Earned Mode: check and pay the cost
        const ForgeCost cost = state.ComputeCost();
        if (state.config.earnedMode)
        {
            lock.unlock();
            RefreshResourcesInternal();
            lock.lock();

            if (state.playerGold < cost.gold || state.playerFilledSoulGems < cost.soulGems)
            {
                state.SetResult("Not enough resources: need " + std::to_string(cost.gold) + " gold and " +
                    std::to_string(cost.soulGems) + " filled soul gem(s), you have " +
                    std::to_string(state.playerGold) + " gold and " + std::to_string(state.playerFilledSoulGems) + ".", true);
                return;
            }
        }

        auto* createdMgr = RE::BGSCreatedObjectManager::GetSingleton();
        if (!createdMgr)
        {
            state.SetResult("Error: BGSCreatedObjectManager unavailable!", true);
            return;
        }

        RE::EnchantmentItem* ench = isTargetWeapon
            ? createdMgr->AddWeaponEnchantment(effects)
            : createdMgr->AddArmorEnchantment(effects);

        if (!ench)
        {
            state.SetResult("Error: Engine failed to create EnchantmentItem!", true);
            return;
        }

        const uint16_t charge = isTargetWeapon
            ? static_cast<uint16_t>(state.maxCharge > 65535.f ? 65535.f : state.maxCharge)
            : 0;
        const std::string customName = state.customItemName;
        std::string finalName;

        if (inPlace)
        {
            // Swap the enchantment on the existing instance: keeps tempering, poison and any other extra data
            const bool isLeft = wornList->HasType(RE::ExtraDataType::kWornLeft);
            auto* aem = RE::ActorEquipManager::GetSingleton();
            const RE::BGSEquipSlot* equipSlot = nullptr;
            if (isTargetWeapon)
                equipSlot = RE::TESForm::LookupByID<RE::BGSEquipSlot>(isLeft ? 0x00013F43 : 0x00013F42);

            // Edit the extra data while the item is still worn: the list then always holds
            // ExtraEnchantment, so the engine never frees or merges it during the unequip below.
            wornList->RemoveByType(RE::ExtraDataType::kEnchantment);
            wornList->RemoveByType(RE::ExtraDataType::kCharge);
            wornList->Add(new RE::ExtraEnchantment(ench, charge, false));

            if (!customName.empty())
            {
                if (auto* xText = wornList->GetByType<RE::ExtraTextDisplayData>())
                    xText->SetName(customName.c_str());
                else
                    wornList->Add(new RE::ExtraTextDisplayData(customName.c_str()));
            }

            // Unequip + re-equip so the new constant effects / on-hit enchantment are applied now
            if (aem)
            {
                aem->UnequipObject(player, wornObj, wornList, 1, equipSlot, false, false, false, true);
                aem->EquipObject(player, wornObj, wornList, 1, equipSlot, false, false, false, true);
            }

            const char* shownName = nullptr;
            if (auto* xText = wornList->GetByType<RE::ExtraTextDisplayData>())
                shownName = xText->GetDisplayName(wornObj, 1.0f);
            finalName = customName.empty() ? (shownName && shownName[0] ? shownName : (baseObj->GetName() ? baseObj->GetName() : "Item")) : customName;
        }
        else
        {
            auto* extraList = CreateSafeExtraDataList();
            if (!extraList)
            {
                state.SetResult("Error: Failed to allocate ExtraDataList!", true);
                return;
            }

            extraList->Add(new RE::ExtraEnchantment(ench, charge, false));

            std::string baseItemTitle = baseObj->GetName() ? baseObj->GetName() : "Forged Item";
            finalName = customName.empty() ? baseItemTitle + " [Forged]" : customName;
            extraList->Add(new RE::ExtraTextDisplayData(finalName.c_str()));

            player->AddObjectToContainer(baseObj, extraList, 1, nullptr);
        }

        // Pay the Earned Mode cost only after the item was successfully created
        if (state.config.earnedMode)
        {
            if (cost.gold > 0)
                if (auto* gold = RE::TESForm::LookupByID<RE::TESBoundObject>(kGoldFormID))
                    player->RemoveItem(gold, cost.gold, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
            ConsumeSoulGems(player, cost.soulGems);
            state.pendingResourceRefresh = true;
        }

        if (state.config.grantEnchantingXP && state.config.xpPerEnchantment > 0.0f)
        {
            player->AddSkillExperience(RE::ActorValue::kEnchanting,
                state.config.xpPerEnchantment * static_cast<float>(effects.size()));
        }

        RE::PlaySound("UISmithingItemCreate");

        std::string msg = inPlace
            ? "SUCCESS! Re-enchanted '" + finalName + "' (" + std::to_string(effects.size()) + " enchants) in place!"
            : "SUCCESS! Added '" + finalName + "' (" + std::to_string(effects.size()) + " enchants) to inventory!";
        if (state.config.earnedMode && (cost.gold > 0 || cost.soulGems > 0))
            msg += " Paid " + std::to_string(cost.gold) + " gold + " + std::to_string(cost.soulGems) + " soul gem(s).";
        RE::SendHUDMessage::ShowHUDMessage(msg.c_str());
        state.SetResult(msg);
        SKSE::log::info("[EF] {}", msg);

        if (inPlace)
            state.pendingRefreshEquipped = true;
    }

    void PollAndDispatch()
    {
        auto& state = ForgeState::Get();

        if (!state.catalogsBuilt && state.menuOpen.load(std::memory_order_relaxed))
        {
            BuildCatalogs();
        }

        if (state.pendingRandomRoll)
        {
            state.pendingRandomRoll = false;
            std::lock_guard lock(state.mutex);
            RollRandomItemInternal(state, static_cast<ItemCategory>(state.pendingRandomCat));
        }

        if (state.pendingRefreshEquipped)
        {
            state.pendingRefreshEquipped = false;
            RefreshEquippedItemsInternal();
        }

        if (state.pendingBaseCapture)
        {
            state.pendingBaseCapture = false;
            CaptureBaseItem(state.pendingBaseSlot);
        }

        if (state.pendingExtract)
        {
            state.pendingExtract = false;
            const uint32_t fid = state.pendingExtractFormID;
            state.pendingExtractFormID = 0;
            if (fid != 0)
                ExtractEnchantmentFromForm(fid);
            else
                ExtractEnchantment(state.pendingExtractSlot);
        }

        if (state.pendingForge)
        {
            state.pendingForge = false;
            ExecuteNativeForge();
        }

        if (state.pendingPresetOp != ForgeState::PresetOp::None)
        {
            const auto op = state.pendingPresetOp;
            std::string name;
            {
                std::lock_guard lock(state.mutex);
                name = state.pendingPresetName;
                state.pendingPresetOp = ForgeState::PresetOp::None;
            }
            if (!g_presetsLoaded) LoadPresetsFile();
            switch (op)
            {
            case ForgeState::PresetOp::Save:   SavePresetFromState(name); break;
            case ForgeState::PresetOp::Load:   LoadPresetIntoState(name); break;
            case ForgeState::PresetOp::Delete: DeletePreset(name);        break;
            default: break;
            }
        }

        if (state.pendingResourceRefresh)
        {
            state.pendingResourceRefresh = false;
            if (state.config.earnedMode || state.config.balancedSkillScaling || state.config.costSkillScaling)
                RefreshResourcesInternal();
        }
    }

    void OnDataLoaded()
    {
        BuildCatalogs();
        LoadPresetsFile();
    }


} // namespace EF::Papyrus
