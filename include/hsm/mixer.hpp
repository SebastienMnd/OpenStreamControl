#pragma once

#include <cstdint>

namespace osc::hsm {

// ---------------------------------------------------------------------------
// Stream 200 XLR — Hardware Audio Mixer Channels (cmdId = 0x04, bits 0..22)
// Cross-verified live (Music + Chat) and against hsm_api_core_x64.dll
// ---------------------------------------------------------------------------
enum class Hsm02MixerChannel : uint8_t {
    // Bus Creator (0..7)
    CreatorMic       = 0,
    CreatorLineIn    = 1,
    CreatorOptical   = 2,
    CreatorSystem    = 3,
    CreatorGame      = 4,
    CreatorMusic     = 5,  // Verified live on Music
    CreatorChat      = 6,  // Verified live on Chat
    CreatorAux       = 7,

    // Bus Audience / Secondary (8..15)
    AudienceMic      = 8,
    AudienceLineIn   = 9,
    AudienceOptical  = 10,
    AudienceSystem   = 11,
    AudienceGame     = 12,
    AudienceMusic    = 13,
    AudienceChat     = 14, // Exact ch 14 from hsm_api_core_x64.dll jump table 0x105E4
    AudienceAux      = 15,

    // Masters & Physical Outputs (16..22)
    Output16         = 16,
    Output17         = 17,
    Output18         = 18,
    Output19         = 19,
    Output20         = 20,
    MasterLineOut    = 21, // Verified live (--test-lineout): cuts physical LINE-OUT
    HeadphonesOut    = 22, // Verified live: cuts physical Headphones output
};

// Hardware Audio Mixer Switches (cmdId = 0x04, flags = 0x01)
namespace Hsm02MixerSwitch {
    inline constexpr uint32_t OutputBusToggle   = 0x00000002u; // bit 1
    inline constexpr uint32_t HeadphonesCreator = 0x00000004u; // bit 2 (verified live: 0x04=Creator, 0x00=Audience)
    inline constexpr uint32_t RoutingMask       = 0x00000078u; // bits 3..6 (one-hot: 0x08/0x10/0x20/0x40)
    inline constexpr uint32_t AuxOrLinkToggle   = 0x00000080u; // bit 7
    inline constexpr uint32_t FactoryMode       = 0x80000000u; // bit 31
} // namespace Hsm02MixerSwitch

} // namespace osc::hsm
