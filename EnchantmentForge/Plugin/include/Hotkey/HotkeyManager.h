#pragma once
// ===========================================================================
// HotkeyManager.h
// ===========================================================================
#include <cstdint>
#include <string_view>

namespace EF
{
    class HotkeyManager
    {
    public:
        static void LoadConfig();
        static void Register();
        static const char* GetDIKName(std::uint32_t a_dik) noexcept;
    };
} // namespace EF
