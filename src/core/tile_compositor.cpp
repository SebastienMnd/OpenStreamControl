#include "osc/tile_compositor.hpp"

#include <blend2d/blend2d.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace osc {

namespace {

constexpr int kW = static_cast<int>(hsm::kLcdWidth);   // 480
constexpr int kH = static_cast<int>(hsm::kLcdHeight);  // 272
constexpr double kPadX = 8.0;
constexpr double kPadTop = 8.0;
constexpr double kPadBottom = 14.0; // Leaves room for compact page indicator dots
constexpr double kGap = 6.0;

std::string getParam(const TileConfig& t, const std::string& key, const std::string& fallback = "") {
    if (auto it = t.params.find(key); it != t.params.end()) {
        return it->second;
    }
    return fallback;
}

std::string toUpperAscii(std::string s) {
    for (char& c : s) {
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
    }
    return s;
}

std::string truncateText(std::string s, size_t maxChars) {
    if (s.size() <= maxChars) return s;
    if (maxChars <= 3) return s.substr(0, maxChars);
    return s.substr(0, maxChars - 3) + "...";
}

uint32_t withAlpha(uint32_t argb, uint8_t alpha) {
    return (argb & 0x00FFFFFFu) | (static_cast<uint32_t>(alpha) << 24);
}

void drawPill(BLContext& ctx,
              const BLFont& font,
              double x,
              double y,
              double h,
              std::string_view text,
              uint32_t bgColor,
              uint32_t fgColor) {
    const double approxW = std::max(34.0, static_cast<double>(text.size()) * (font.size() * 0.62) + 14.0);
    ctx.set_fill_style(BLRgba32(bgColor));
    ctx.fill_round_rect(x, y, approxW, h, h * 0.5);
    ctx.set_fill_style(BLRgba32(fgColor));
    ctx.fill_utf8_text(BLPoint(x + 7.0, y + h * 0.72), font, text.data(), text.size());
}

} // namespace

struct TileCompositor::Impl {
    BLImage canvas;
    BLFontFace faceRegular;
    BLFontFace faceBold;
    bool fontLoaded = false;

    Impl() {
        canvas.create(kW, kH, BL_FORMAT_PRGB32);

        const std::filesystem::path regularCandidates[] = {
            "C:/Windows/Fonts/segoeui.ttf",
            "C:/Windows/Fonts/arial.ttf",
            "/System/Library/Fonts/SFNS.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
        };
        const std::filesystem::path boldCandidates[] = {
            "C:/Windows/Fonts/segoeuib.ttf",
            "C:/Windows/Fonts/arialbd.ttf",
            "/System/Library/Fonts/SFNS.ttf",
            "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
        };

        for (const auto& p : regularCandidates) {
            if (std::filesystem::exists(p) && faceRegular.create_from_file(p.string().c_str()) == BL_SUCCESS) {
                fontLoaded = true;
                break;
            }
        }
        for (const auto& p : boldCandidates) {
            if (std::filesystem::exists(p) && faceBold.create_from_file(p.string().c_str()) == BL_SUCCESS) {
                break;
            }
        }
        if (!faceBold.is_valid() && faceRegular.is_valid()) {
            faceBold = faceRegular;
        }
    }

    BLFont makeFont(float px, bool bold) const {
        BLFont f;
        if (fontLoaded) {
            f.create_from_face(bold ? faceBold : faceRegular, px);
        }
        return f;
    }
};

TileCompositor::TileCompositor() : impl_(std::make_unique<Impl>()) {}
TileCompositor::~TileCompositor() = default;

bool TileCompositor::hasFont() const noexcept {
    return impl_ && impl_->fontLoaded;
}

bool TileCompositor::renderPage(const PageConfig& page,
                                const LcdTheme& theme,
                                const LiveTileData& live,
                                int activePageIndex,
                                int totalPages,
                                std::vector<uint8_t>& outRgb565,
                                int brightnessPercent) {
    if (!impl_) return false;

    BLContext ctx(impl_->canvas);
    ctx.set_comp_op(BL_COMP_OP_SRC_COPY);
    ctx.set_fill_style(BLRgba32(theme.bg));
    ctx.fill_all();
    ctx.set_comp_op(BL_COMP_OP_SRC_OVER);

    const double gridW = static_cast<double>(kW) - 2.0 * kPadX;
    const double gridH = static_cast<double>(kH) - kPadTop - kPadBottom;
    const double cellW = (gridW - (kGridCols - 1) * kGap) / kGridCols;
    const double cellH = (gridH - (kGridRows - 1) * kGap) / kGridRows;

    const BLFont fLabel = impl_->makeFont(11.0f, true);
    const BLFont fPill  = impl_->makeFont(10.5f, true);
    const BLFont fVal   = impl_->makeFont(18.0f, true);
    const BLFont fValLg = impl_->makeFont(24.0f, true);
    const BLFont fSub   = impl_->makeFont(11.0f, false);

    // Subtle empty cell outlines (gives clean Bento Studio grid feel)
    ctx.set_stroke_style(BLRgba32(withAlpha(theme.tileBorder, 90)));
    ctx.set_stroke_width(1.0);
    for (int r = 0; r < kGridRows; ++r) {
        for (int c = 0; c < kGridCols; ++c) {
            const double cx = kPadX + c * (cellW + kGap);
            const double cy = kPadTop + r * (cellH + kGap);
            ctx.stroke_round_rect(cx + 0.5, cy + 0.5, cellW - 1.0, cellH - 1.0, 7.0);
        }
    }

    // Draw each placed Tile
    for (const auto& t : page.tiles) {
        const double x = kPadX + t.col * (cellW + kGap);
        const double y = kPadTop + t.row * (cellH + kGap);
        const double w = t.width * cellW + (t.width - 1) * kGap;
        const double h = t.height * cellH + (t.height - 1) * kGap;

        // Tile card background + crisp 1px border
        ctx.set_fill_style(BLRgba32(theme.tileBg));
        ctx.fill_round_rect(x, y, w, h, 8.0);
        ctx.set_stroke_style(BLRgba32(theme.tileBorder));
        ctx.set_stroke_width(1.2);
        ctx.stroke_round_rect(x + 0.6, y + 0.6, w - 1.2, h - 1.2, 8.0);

        const double px = x + 9.0;
        const double py = y + 18.0;
        const double innerW = w - 18.0;
        const size_t maxHdrChars = static_cast<size_t>(std::max(6, static_cast<int>(innerW / 7.2)));

        if (t.type == "disp_vu" || t.type == "disp_mute") {
            const std::string src = getParam(t, "source", "Microphone");
            const std::string mode = (t.type == "disp_mute") ? "mute" : getParam(t, "mode", "both");
            float peak = 0.0f;
            if (auto it = live.audioLevels.find(src); it != live.audioLevels.end()) {
                peak = std::clamp(it->second, 0.0f, 1.0f);
            }
            float volume = 1.0f;
            if (auto it = live.audioVolumes.find(src); it != live.audioVolumes.end()) {
                volume = std::clamp(it->second, 0.0f, 1.0f);
            } else {
                volume = peak; // fallback if only audioLevels was supplied
            }
            bool muted = false;
            if (auto it = live.audioMuted.find(src); it != live.audioMuted.end()) {
                muted = it->second;
            }

            // Header label
            const std::string hdr = truncateText(toUpperAscii(src), maxHdrChars);
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, hdr.c_str(), hdr.size());
            }

            if (mode == "mute") {
                const std::string pillTxt = muted ? "MUET" : "ACTIF";
                const uint32_t pCol = muted ? theme.danger : theme.ok;
                drawPill(ctx, fPill, px, y + h - 30.0, 20.0, pillTxt, withAlpha(pCol, 55), pCol);
            } else if (t.height > t.width) {
                // VERTICAL VU-meter layout (1x2 or 1x3)
                const int volPct = static_cast<int>(std::lround(volume * 100.0f));
                const std::string valTxt = muted ? "MUTE" : std::format("{}%", volPct);
                if (impl_->fontLoaded) {
                    ctx.set_fill_style(BLRgba32(muted ? theme.danger : theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + 38.0), fVal, valTxt.c_str(), valTxt.size());
                }

                const double barW = 18.0;
                const double barX = x + (w - barW) * 0.5;
                const double barTop = y + 48.0;
                const double barBottom = y + h - 10.0;
                const double barH = std::max(24.0, barBottom - barTop);
                const double volH = barH * static_cast<double>(volume);

                // Full bar base (grayed-out ceiling zone above selected volume)
                ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 28)));
                ctx.fill_round_rect(barX, barTop, barW, barH, barW * 0.45);

                // Active allowed range [0..volume] from bottom
                if (volH > 1.0) {
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 68)));
                    ctx.fill_round_rect(barX, barBottom - volH, barW, volH, barW * 0.45);
                }

                // Live vertical peak rising from bottom within [0..volume]
                const double peakH = muted ? std::min(volH, barH * 0.10) : (volH * static_cast<double>(peak));
                if (peakH > 1.0) {
                    const double drawH = std::min(volH, peakH);
                    if (muted) {
                        ctx.set_fill_style(BLRgba32(withAlpha(theme.danger, 175)));
                    } else {
                        BLGradient grad(BLLinearGradientValues(barX, barBottom, barX, barTop));
                        grad.add_stop(0.0, BLRgba32(theme.accent));
                        grad.add_stop(1.0, BLRgba32(theme.accent2));
                        ctx.set_fill_style(grad);
                    }
                    ctx.fill_round_rect(barX, barBottom - drawH, barW, drawH, barW * 0.45);
                }

                // Horizontal ceiling tick marker at exact selected volume %
                if (volume > 0.02f && volume < 0.99f) {
                    const double tickY = barBottom - volH;
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.text, 210)));
                    ctx.fill_round_rect(barX - 3.0, tickY - 1.0, barW + 6.0, 2.0, 1.0);
                }
            } else {
                // HORIZONTAL VU-meter layout (1x1, 2x1, 2x2, etc.)
                const int volPct = static_cast<int>(std::lround(volume * 100.0f));
                const std::string valTxt = muted ? "MUTE" : std::format("{}%", volPct);
                if (impl_->fontLoaded) {
                    ctx.set_fill_style(BLRgba32(muted ? theme.danger : theme.text));
                    const BLFont& fv = (t.height >= 2) ? fValLg : fVal;
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), fv, valTxt.c_str(), valTxt.size());
                }

                // Rounded VU-meter bar with active zone [0..volume] and dimmed/grayed zone [volume..100%]
                const double barH = (t.height >= 2) ? 12.0 : 8.0;
                const double barY = y + h - barH - 9.0;
                const double volW = innerW * static_cast<double>(volume);

                // Full bar base (grayed-out ceiling zone above selected volume)
                ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 28)));
                ctx.fill_round_rect(px, barY, innerW, barH, barH * 0.5);

                // Slightly brighter track inside the allowed volume range [0..volume]
                if (volW > 1.0) {
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 68)));
                    ctx.fill_round_rect(px, barY, volW, barH, barH * 0.5);
                }

                // Live peak fill scaled within [0..volume]
                const double peakW = muted ? std::min(volW, innerW * 0.10) : (volW * static_cast<double>(peak));
                if (peakW > 1.0) {
                    if (muted) {
                        ctx.set_fill_style(BLRgba32(withAlpha(theme.danger, 175)));
                    } else {
                        BLGradient grad(BLLinearGradientValues(px, barY, px + innerW, barY));
                        grad.add_stop(0.0, BLRgba32(theme.accent));
                        grad.add_stop(1.0, BLRgba32(theme.accent2));
                        ctx.set_fill_style(grad);
                    }
                    ctx.fill_round_rect(px, barY, std::min(volW, peakW), barH, barH * 0.5);
                }

                // Subtle ceiling tick marker at exact selected volume %
                if (volume > 0.02f && volume < 0.99f) {
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.text, 200)));
                    ctx.fill_round_rect(px + volW - 1.0, barY - 1.5, 2.0, barH + 3.0, 1.0);
                }
            }
        } else if (t.type == "disp_bus") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "SORTIE");
                const std::string bus = live.isCreatorMode ? "CREATOR" : "AUDIENCE";
                ctx.set_fill_style(BLRgba32(live.isCreatorMode ? theme.accent2 : theme.accent));
                ctx.fill_utf8_text(BLPoint(px, y + h - 14.0), fVal, bus.c_str(), bus.size());
            }
        } else if (t.type == "disp_media") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "MEDIA");
                const uint32_t col = live.mediaPlaying ? theme.ok : theme.textMuted;
                drawPill(ctx, fPill, x + w - 54.0, y + 7.0, 17.0, live.mediaPlaying ? "PLAY" : "PAUSE", withAlpha(col, 50), col);

                const size_t maxTitleChars = static_cast<size_t>(std::max(8, static_cast<int>(innerW / 8.5)));
                const std::string title = truncateText(live.mediaTitle, maxTitleChars);
                ctx.set_fill_style(BLRgba32(theme.text));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.60), fVal, title.c_str(), title.size());

                if (!live.mediaArtist.empty()) {
                    const std::string art = truncateText(live.mediaArtist, maxHdrChars + 4);
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 10.0), fSub, art.c_str(), art.size());
                }
            }
        } else {
            // Generic / plugin tile (Proxmox, Weather, Kuma, future plugins)
            std::string title = toUpperAscii(t.type);
            if (title.starts_with("DISP_")) title = title.substr(5);
            std::string mainVal = "--";
            std::string subVal;
            if (auto it = live.customText.find(t.uid); it != live.customText.end()) {
                mainVal = it->second.first;
                subVal  = it->second.second;
            }
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, title.c_str(), title.size());
                ctx.set_fill_style(BLRgba32(theme.text));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.62), fVal, mainVal.c_str(), mainVal.size());
                if (!subVal.empty()) {
                    ctx.set_fill_style(BLRgba32(theme.accent2));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 10.0), fSub, subVal.c_str(), subVal.size());
                }
            }
        }
    }

    // Compact bottom page indicator dots
    if (totalPages > 1) {
        const double dotGap = 10.0;
        const double totalW = (totalPages - 1) * dotGap;
        const double startX = (static_cast<double>(kW) - totalW) * 0.5;
        const double dotY   = static_cast<double>(kH) - 6.0;
        for (int i = 0; i < totalPages; ++i) {
            const bool active = (i == activePageIndex);
            ctx.set_fill_style(BLRgba32(active ? theme.accent2 : withAlpha(theme.textMuted, 90)));
            ctx.fill_circle(startX + i * dotGap, dotY, active ? 3.0 : 2.0);
        }
    }

    ctx.end();

    // Convert PRGB32 (little-endian B,G,R,A) -> 480x272 RGB565 little-endian (261,120 bytes)
    BLImageData imgData{};
    if (impl_->canvas.get_data(&imgData) != BL_SUCCESS) {
        return false;
    }

    outRgb565.resize(hsm::kLcdFrameBytesRgb565);
    const int bright = std::clamp(brightnessPercent, 20, 100);
    const auto* base = static_cast<const uint8_t*>(imgData.pixel_data);
    uint8_t* dst = outRgb565.data();

    for (int row = 0; row < kH; ++row) {
        const uint8_t* srcRow = base + static_cast<size_t>(row) * static_cast<size_t>(imgData.stride);
        for (int col = 0; col < kW; ++col) {
            uint8_t b = srcRow[col * 4 + 0];
            uint8_t g = srcRow[col * 4 + 1];
            uint8_t r = srcRow[col * 4 + 2];
            if (bright < 100) {
                r = static_cast<uint8_t>((static_cast<int>(r) * bright) / 100);
                g = static_cast<uint8_t>((static_cast<int>(g) * bright) / 100);
                b = static_cast<uint8_t>((static_cast<int>(b) * bright) / 100);
            }
            const uint16_t px565 = packRgb565(r, g, b);
            *dst++ = static_cast<uint8_t>(px565 & 0xFFu);
            *dst++ = static_cast<uint8_t>((px565 >> 8) & 0xFFu);
        }
    }

    return true;
}

} // namespace osc
