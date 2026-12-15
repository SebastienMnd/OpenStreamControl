#pragma once

#include <array>
#include <cstdint>
#include <string_view>

namespace osc {

/// ARGB32 (0xAARRGGBB) color palette for the Stream 200 XLR 480x272 LCD.
struct LcdTheme {
    std::string_view id;
    std::string_view displayName;
    uint32_t bg         = 0xFF080B12;
    uint32_t tileBg     = 0xFF111624;
    uint32_t tileBorder = 0xFF1E263B;
    uint32_t text       = 0xFFF8FAFC;
    uint32_t textMuted  = 0xFF8B9BB4;
    uint32_t accent     = 0xFF6366F1;
    uint32_t accent2    = 0xFF22D3EE;
    uint32_t ok         = 0xFF10B981;
    uint32_t danger     = 0xFFEF4444;
};

inline constexpr std::array<LcdTheme, 5> kLcdThemes = {{
    {
        "midnight", "Midnight Obsidian",
        0xFF080B12, 0xFF111624, 0xFF1E263B,
        0xFFF8FAFC, 0xFF8B9BB4,
        0xFF6366F1, 0xFF22D3EE, 0xFF10B981, 0xFFEF4444
    },
    {
        "amber", "Broadcast Amber",
        0xFF0D0A07, 0xFF1A140D, 0xFF332515,
        0xFFFEF3C7, 0xFFC29D67,
        0xFFF59E0B, 0xFF10B981, 0xFF10B981, 0xFFEF4444
    },
    {
        "nordic", "Nordic Slate",
        0xFF0F1419, 0xFF19222C, 0xFF2A3746,
        0xFFECEFF4, 0xFF8FA1B3,
        0xFF88C0D0, 0xFFA3BE8C, 0xFFA3BE8C, 0xFFBF616A
    },
    {
        "emerald", "Matrix Emerald",
        0xFF050D0A, 0xFF0C1C15, 0xFF19382A,
        0xFFECFDF5, 0xFF6EE7B7,
        0xFF10B981, 0xFF34D399, 0xFF34D399, 0xFFF87171
    },
    {
        "daylight", "High-Contrast Daylight",
        0xFFE2E8F0, 0xFFFFFFFF, 0xFFCBD5E1,
        0xFF0F172A, 0xFF475569,
        0xFF4338CA, 0xFF0284C7, 0xFF15803D, 0xFFDC2626
    }
}};

inline const LcdTheme& getLcdTheme(std::string_view id) {
    for (const auto& t : kLcdThemes) {
        if (t.id == id) return t;
    }
    return kLcdThemes[0];
}

} // namespace osc
