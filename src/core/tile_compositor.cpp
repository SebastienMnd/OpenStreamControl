#include "osc/tile_compositor.hpp"

#include <blend2d/blend2d.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <format>
#include <map>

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
    std::string currentFontId = "__uninitialized__";

    Impl() {
        canvas.create(kW, kH, BL_FORMAT_PRGB32);
        loadFont("");
    }

    void loadDefaultFont() {
        faceRegular.reset();
        faceBold.reset();
        fontLoaded = false;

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

    bool loadFont(std::string_view fontIdOrPath) {
        std::string key(fontIdOrPath);
        if (key == currentFontId) return fontLoaded;

        if (key.empty() || key == "default") {
            loadDefaultFont();
            currentFontId = key;
            return fontLoaded;
        }

        std::string regPath = key;
        std::string boldPath;
        const auto catalog = TileCompositor::listAvailableFonts();
        for (const auto& f : catalog) {
            if (f.id == key || f.regularPath == key || f.name == key) {
                regPath = f.regularPath;
                boldPath = f.boldPath;
                break;
            }
        }

        BLFontFace nextReg;
        std::error_code ec;
        if (!regPath.empty() && std::filesystem::exists(regPath, ec) &&
            nextReg.create_from_file(regPath.c_str()) == BL_SUCCESS) {
            BLFontFace nextBold;
            if (!boldPath.empty() && std::filesystem::exists(boldPath, ec) &&
                nextBold.create_from_file(boldPath.c_str()) == BL_SUCCESS) {
                faceBold = std::move(nextBold);
            } else {
                faceBold = nextReg;
            }
            faceRegular = std::move(nextReg);
            fontLoaded = true;
            currentFontId = key;
            return true;
        }

        loadDefaultFont();
        currentFontId = key;
        return fontLoaded;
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

bool TileCompositor::setFont(std::string_view fontIdOrPath) {
    return impl_ ? impl_->loadFont(fontIdOrPath) : false;
}

std::vector<LcdFontInfo> TileCompositor::listAvailableFonts() {
    auto toLower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    auto trim = [](std::string s) {
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
        while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
        return s;
    };
    auto isExcludedName = [&](const std::string& lowerName) {
        static constexpr const char* kBad[] = {
            "italic", "oblique", "symbol", "wingdings", "webdings", "marlett",
            "holomdl", "mdl2", "fluent icons", "emoji", "condensed", "narrow",
            "extralight", "extra light", "ultralight", "semilight", "thin", "hairline"
        };
        for (const char* b : kBad) {
            if (lowerName.find(b) != std::string::npos) return true;
        }
        return false;
    };

    std::map<std::string, LcdFontInfo> grouped; // key: lowercase family name

#ifdef _WIN32
    auto wideToUtf8 = [](const std::wstring& w) -> std::string {
        if (w.empty()) return {};
        const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
        if (n <= 0) return {};
        std::string out(static_cast<size_t>(n), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
        return out;
    };

    const std::filesystem::path winFontsDir = "C:/Windows/Fonts";
    auto scanRegKey = [&](HKEY root, const wchar_t* subKey) {
        HKEY hKey = nullptr;
        if (RegOpenKeyExW(root, subKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return;
        DWORD idx = 0;
        wchar_t valName[512]{};
        BYTE data[1024]{};
        for (;;) {
            DWORD nameLen = 512;
            DWORD dataLen = sizeof(data);
            DWORD type = 0;
            LONG rc = RegEnumValueW(hKey, idx++, valName, &nameLen, nullptr, &type, data, &dataLen);
            if (rc == ERROR_NO_MORE_ITEMS) break;
            if (rc != ERROR_SUCCESS || type != REG_SZ) continue;

            std::wstring wFile(reinterpret_cast<const wchar_t*>(data), (dataLen / sizeof(wchar_t)));
            while (!wFile.empty() && wFile.back() == L'\0') wFile.pop_back();
            std::string fileUtf8 = wideToUtf8(wFile);
            std::string fileLower = toLower(fileUtf8);
            if (!fileLower.ends_with(".ttf") && !fileLower.ends_with(".otf")) continue;

            std::filesystem::path fullPath(fileUtf8);
            if (fullPath.is_relative()) fullPath = winFontsDir / fullPath;
            std::error_code ec;
            if (!std::filesystem::exists(fullPath, ec)) continue;
            std::string normPath = fullPath.generic_string();

            std::string disp = wideToUtf8(std::wstring(valName, nameLen));
            if (auto p = disp.find(" ("); p != std::string::npos) disp = disp.substr(0, p);
            disp = trim(disp);
            if (disp.empty()) continue;

            std::string lower = toLower(disp);
            if (isExcludedName(lower)) continue;

            bool isBold = false;
            if (lower.ends_with(" bold")) {
                isBold = true;
                disp = trim(disp.substr(0, disp.size() - 5));
                lower = toLower(disp);
            } else if (lower.ends_with(" regular")) {
                disp = trim(disp.substr(0, disp.size() - 8));
                lower = toLower(disp);
            } else if (lower.find(" bold") != std::string::npos || lower.find(" light") != std::string::npos ||
                       lower.find(" semibold") != std::string::npos || lower.find(" black") != std::string::npos ||
                       lower.find(" medium") != std::string::npos) {
                continue;
            }
            if (disp.empty()) continue;

            auto& entry = grouped[lower];
            if (entry.name.empty()) entry.name = disp;
            if (isBold) {
                if (entry.boldPath.empty()) entry.boldPath = normPath;
            } else {
                entry.id = normPath;
                entry.regularPath = normPath;
            }
        }
        RegCloseKey(hKey);
    };

    scanRegKey(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
    scanRegKey(HKEY_CURRENT_USER,  L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion\\Fonts");
#else
    const std::filesystem::path dirs[] = {
        "/usr/share/fonts/truetype",
        "/usr/share/fonts/opentype",
        "/System/Library/Fonts",
        "/Library/Fonts"
    };
    std::error_code ec;
    for (const auto& dir : dirs) {
        if (!std::filesystem::exists(dir, ec)) continue;
        for (const auto& it : std::filesystem::recursive_directory_iterator(dir, ec)) {
            if (!it.is_regular_file(ec)) continue;
            const auto ext = toLower(it.path().extension().string());
            if (ext != ".ttf" && ext != ".otf") continue;
            std::string stem = it.path().stem().string();
            std::string lower = toLower(stem);
            if (isExcludedName(lower)) continue;
            bool isBold = false;
            if (lower.ends_with("-bold") || lower.ends_with(" bold")) {
                isBold = true;
                stem = trim(stem.substr(0, stem.size() - 5));
                lower = toLower(stem);
            }
            auto& entry = grouped[lower];
            if (entry.name.empty()) entry.name = stem;
            if (isBold) {
                if (entry.boldPath.empty()) entry.boldPath = it.path().generic_string();
            } else {
                entry.id = it.path().generic_string();
                entry.regularPath = entry.id;
            }
        }
    }
#endif

    std::vector<LcdFontInfo> out;
    out.reserve(grouped.size());
    for (auto& [k, v] : grouped) {
        if (!v.regularPath.empty()) {
            out.push_back(std::move(v));
        }
    }
    std::sort(out.begin(), out.end(), [](const LcdFontInfo& a, const LcdFontInfo& b) {
        return a.name < b.name;
    });
    return out;
}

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
            const std::string busMode = getParam(t, "bus", "auto");
            const bool useCreator = (busMode == "creator") || (busMode == "both") || (busMode == "auto" && live.isCreatorMode);
            const auto& busVolMap  = useCreator ? live.creatorVolumes : live.audienceVolumes;
            const auto& busMuteMap = useCreator ? live.creatorMuted   : live.audienceMuted;

            float peak = 0.0f;
            if (auto it = live.audioLevels.find(src); it != live.audioLevels.end()) {
                peak = std::clamp(it->second, 0.0f, 1.0f);
            }
            float volume = 1.0f;
            if (auto it = busVolMap.find(src); it != busVolMap.end()) {
                volume = std::clamp(it->second, 0.0f, 1.0f);
            } else if (auto it = live.audioVolumes.find(src); it != live.audioVolumes.end()) {
                volume = std::clamp(it->second, 0.0f, 1.0f);
            } else {
                volume = peak;
            }
            bool muted = false;
            if (auto it = busMuteMap.find(src); it != busMuteMap.end()) {
                muted = it->second;
            } else if (auto it = live.audioMuted.find(src); it != live.audioMuted.end()) {
                muted = it->second;
            }

            // Header label
            const std::string hdr = truncateText(toUpperAscii(src), maxHdrChars);
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, hdr.c_str(), hdr.size());
            }

            if (mode == "mute") {
                std::vector<std::string> muteSources;
                muteSources.push_back(src);
                if (const std::string s2 = getParam(t, "source2", ""); !s2.empty()) muteSources.push_back(s2);
                if (const std::string s3 = getParam(t, "source3", ""); !s3.empty()) muteSources.push_back(s3);

                if (muteSources.size() == 1) {
                    const std::string pillTxt = muted ? "MUET" : "ACTIF";
                    const uint32_t pCol = muted ? theme.danger : theme.ok;
                    drawPill(ctx, fPill, px, y + h - 30.0, 20.0, pillTxt, withAlpha(pCol, 55), pCol);
                } else {
                    // Compact stacked rows for 2 or 3 audio sources on a single Mute tile
                    // Overwrite tile background cleanly so multi-row layout uses full card height
                    ctx.set_fill_style(BLRgba32(theme.tileBg));
                    ctx.fill_round_rect(x + 1.5, y + 1.5, w - 3.0, h - 3.0, 7.0);

                    const double padY = 6.0;
                    const double rowH = (h - padY * 2.0) / static_cast<double>(muteSources.size());
                    const size_t maxRowChars = static_cast<size_t>(std::max(5, static_cast<int>((innerW - 44.0) / 6.5)));

                    for (size_t idx = 0; idx < muteSources.size(); ++idx) {
                        const std::string& ms = muteSources[idx];
                        bool isM = false;
                        if (auto it = busMuteMap.find(ms); it != busMuteMap.end()) {
                            isM = it->second;
                        } else if (auto it = live.audioMuted.find(ms); it != live.audioMuted.end()) {
                            isM = it->second;
                        }
                        const double ry = y + padY + static_cast<double>(idx) * rowH;
                        const double cy = ry + rowH * 0.5;
                        const uint32_t col = isM ? theme.danger : theme.ok;

                        // Subtle divider between rows
                        if (idx > 0) {
                            ctx.set_fill_style(BLRgba32(withAlpha(theme.tileBorder, 150)));
                            ctx.fill_rect(px, ry, innerW, 1.0);
                        }

                        // Status dot + source label
                        ctx.set_fill_style(BLRgba32(col));
                        ctx.fill_circle(px + 3.5, cy, 3.0);

                        if (impl_->fontLoaded) {
                            const std::string lbl = truncateText(toUpperAscii(ms), maxRowChars);
                            ctx.set_fill_style(BLRgba32(isM ? theme.textMuted : theme.text));
                            ctx.fill_utf8_text(BLPoint(px + 10.0, cy + 3.5), fSub, lbl.c_str(), lbl.size());
                        }

                        // Compact status pill aligned right
                        const std::string pTxt = isM ? "MUET" : "ON";
                        const double pW = isM ? 36.0 : 26.0;
                        const double pH = std::min(16.0, rowH - 4.0);
                        const double pX = x + w - 8.0 - pW;
                        const double pY = cy - pH * 0.5;
                        ctx.set_fill_style(BLRgba32(withAlpha(col, 55)));
                        ctx.fill_round_rect(pX, pY, pW, pH, pH * 0.45);
                        if (impl_->fontLoaded) {
                            ctx.set_fill_style(BLRgba32(col));
                            ctx.fill_utf8_text(BLPoint(pX + 5.0, cy + 3.2), fPill, pTxt.c_str(), pTxt.size());
                        }
                    }
                }
            } else if (busMode == "dual") {
                // DUAL BUS VU-METER: shows BOTH Creator (C) and Audience (A) with active bus highlighted!
                const float creVol = live.creatorVolumes.contains(src) ? std::clamp(live.creatorVolumes.at(src), 0.0f, 1.0f) : volume;
                const bool  creMut = live.creatorMuted.contains(src)   ? live.creatorMuted.at(src) : muted;
                const float audVol = live.audienceVolumes.contains(src)? std::clamp(live.audienceVolumes.at(src), 0.0f, 1.0f) : volume;
                const bool  audMut = live.audienceMuted.contains(src)  ? live.audienceMuted.at(src) : muted;
                const bool  showVal = (mode != "vu");

                if (t.height > t.width) {
                    // VERTICAL DUAL (2 side-by-side bars: C left, A right)
                    const double colW = innerW * 0.5;
                    const double barW = 14.0;
                    const double barTop = showVal ? (y + 52.0) : (y + 38.0);
                    const double barBottom = y + h - 10.0;
                    const double barH = std::max(24.0, barBottom - barTop);

                    struct BusCol { const char* tag; float vol; bool mut; bool active; uint32_t col; double cx; };
                    const BusCol cols[2] = {
                        {"C", creVol, creMut, live.isCreatorMode,  theme.accent2, px + colW * 0.5},
                        {"A", audVol, audMut, !live.isCreatorMode, theme.accent,  px + colW * 1.5}
                    };

                    for (const auto& c : cols) {
                        const uint8_t alpha = c.active ? 255 : 105;
                        // Active bus pill tag ('C' / 'A')
                        const double tagW = 18.0;
                        const double tagH = 14.0;
                        const double tagX = c.cx - tagW * 0.5;
                        const double tagY = y + 22.0;
                        ctx.set_fill_style(BLRgba32(c.active ? withAlpha(c.col, 65) : withAlpha(theme.textMuted, 25)));
                        ctx.fill_round_rect(tagX, tagY, tagW, tagH, 4.0);
                        if (c.active) {
                            ctx.set_stroke_style(BLRgba32(c.col));
                            ctx.set_stroke_width(1.0);
                            ctx.stroke_round_rect(tagX + 0.5, tagY + 0.5, tagW - 1.0, tagH - 1.0, 4.0);
                        }
                        if (impl_->fontLoaded) {
                            ctx.set_fill_style(BLRgba32(c.active ? c.col : withAlpha(theme.textMuted, 175)));
                            ctx.fill_utf8_text(BLPoint(tagX + 5.5, tagY + 10.5), fPill, c.tag, 1);
                            if (showVal) {
                                const int pct = static_cast<int>(std::lround(c.vol * 100.0f));
                                const std::string vt = c.mut ? "M" : std::format("{}%", pct);
                                ctx.set_fill_style(BLRgba32(c.mut ? withAlpha(theme.danger, alpha) : withAlpha(theme.text, alpha)));
                                ctx.fill_utf8_text(BLPoint(c.cx - (vt.size() > 2 ? 12.0 : 7.0), y + 47.0), fSub, vt.c_str(), vt.size());
                            }
                        }

                        const double bx = c.cx - barW * 0.5;
                        const double volH = barH * static_cast<double>(c.vol);
                        ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, c.active ? 32 : 18)));
                        ctx.fill_round_rect(bx, barTop, barW, barH, barW * 0.45);
                        if (volH > 1.0) {
                            ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, c.active ? 72 : 34)));
                            ctx.fill_round_rect(bx, barBottom - volH, barW, volH, barW * 0.45);
                        }
                        const double peakH = c.mut ? std::min(volH, barH * 0.10) : (volH * static_cast<double>(peak));
                        if (peakH > 1.0) {
                            const double drawH = std::min(volH, peakH);
                            ctx.set_fill_style(BLRgba32(c.mut ? withAlpha(theme.danger, c.active ? 190 : 90)
                                                              : withAlpha(c.col, alpha)));
                            ctx.fill_round_rect(bx, barBottom - drawH, barW, drawH, barW * 0.45);
                        }
                        if (c.vol > 0.02f && c.vol < 0.99f) {
                            const double tickY = barBottom - volH;
                            ctx.set_fill_style(BLRgba32(withAlpha(theme.text, c.active ? 225 : 100)));
                            ctx.fill_round_rect(bx - 2.0, tickY - 1.0, barW + 4.0, 2.0, 1.0);
                        }
                    }
                } else {
                    // HORIZONTAL DUAL (2 stacked rows: C top, A bottom)
                    struct BusRow { const char* tag; float vol; bool mut; bool active; uint32_t col; double ry; };
                    const double startY = y + 26.0;
                    const double rowGap = std::max(20.0, (h - 32.0) * 0.5);
                    const BusRow rows[2] = {
                        {"C", creVol, creMut, live.isCreatorMode,  theme.accent2, startY},
                        {"A", audVol, audMut, !live.isCreatorMode, theme.accent,  startY + rowGap}
                    };
                    const double barX = px + 22.0;
                    const double valW = showVal ? 32.0 : 0.0;
                    const double barW = std::max(24.0, innerW - 22.0 - valW);
                    const double barH = (t.height >= 2) ? 10.0 : 7.0;

                    for (const auto& r : rows) {
                        const uint8_t alpha = r.active ? 255 : 105;
                        const double cy = r.ry + 8.0;

                        // Active bus badge 'C' / 'A'
                        ctx.set_fill_style(BLRgba32(r.active ? withAlpha(r.col, 65) : withAlpha(theme.textMuted, 24)));
                        ctx.fill_round_rect(px, cy - 7.0, 16.0, 14.0, 4.0);
                        if (r.active) {
                            ctx.set_stroke_style(BLRgba32(r.col));
                            ctx.set_stroke_width(1.0);
                            ctx.stroke_round_rect(px + 0.5, cy - 6.5, 15.0, 13.0, 4.0);
                        }
                        if (impl_->fontLoaded) {
                            ctx.set_fill_style(BLRgba32(r.active ? r.col : withAlpha(theme.textMuted, 170)));
                            ctx.fill_utf8_text(BLPoint(px + 4.5, cy + 3.5), fPill, r.tag, 1);
                        }

                        const double by = cy - barH * 0.5;
                        const double volW = barW * static_cast<double>(r.vol);
                        ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, r.active ? 32 : 18)));
                        ctx.fill_round_rect(barX, by, barW, barH, barH * 0.5);
                        if (volW > 1.0) {
                            ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, r.active ? 72 : 34)));
                            ctx.fill_round_rect(barX, by, volW, barH, barH * 0.5);
                        }
                        const double peakW = r.mut ? std::min(volW, barW * 0.10) : (volW * static_cast<double>(peak));
                        if (peakW > 1.0) {
                            ctx.set_fill_style(BLRgba32(r.mut ? withAlpha(theme.danger, r.active ? 190 : 90)
                                                              : withAlpha(r.col, alpha)));
                            ctx.fill_round_rect(barX, by, std::min(volW, peakW), barH, barH * 0.5);
                        }
                        if (r.vol > 0.02f && r.vol < 0.99f) {
                            ctx.set_fill_style(BLRgba32(withAlpha(theme.text, r.active ? 220 : 100)));
                            ctx.fill_round_rect(barX + volW - 1.0, by - 1.5, 2.0, barH + 3.0, 1.0);
                        }
                        if (showVal && impl_->fontLoaded) {
                            const int pct = static_cast<int>(std::lround(r.vol * 100.0f));
                            const std::string vt = r.mut ? "MUTE" : std::format("{}%", pct);
                            ctx.set_fill_style(BLRgba32(r.mut ? withAlpha(theme.danger, alpha) : withAlpha(theme.text, alpha)));
                            ctx.fill_utf8_text(BLPoint(barX + barW + 5.0, cy + 3.5), fSub, vt.c_str(), vt.size());
                        }
                    }
                }
            } else if (t.height > t.width) {
                // VERTICAL VU-meter layout (1x2 or 1x3)
                const bool showVal = (mode != "vu");
                if (showVal) {
                    const int volPct = static_cast<int>(std::lround(volume * 100.0f));
                    const std::string valTxt = muted ? "MUTE" : std::format("{}%", volPct);
                    if (impl_->fontLoaded) {
                        ctx.set_fill_style(BLRgba32(muted ? theme.danger : theme.text));
                        ctx.fill_utf8_text(BLPoint(px, y + 38.0), fVal, valTxt.c_str(), valTxt.size());
                    }
                }

                const double barW = 18.0;
                const double barX = x + (w - barW) * 0.5;
                const double barTop = showVal ? (y + 48.0) : (y + 28.0);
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
                const bool showVal = (mode != "vu");
                if (showVal) {
                    const int volPct = static_cast<int>(std::lround(volume * 100.0f));
                    const std::string valTxt = muted ? "MUTE" : std::format("{}%", volPct);
                    if (impl_->fontLoaded) {
                        ctx.set_fill_style(BLRgba32(muted ? theme.danger : theme.text));
                        const BLFont& fv = (t.height >= 2) ? fValLg : fVal;
                        ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), fv, valTxt.c_str(), valTxt.size());
                    }
                }

                // Rounded VU-meter bar with active zone [0..volume] and dimmed/grayed zone [volume..100%]
                const double barH = (t.height >= 2) ? 14.0 : (showVal ? 8.0 : 12.0);
                const double barY = showVal ? (y + h - barH - 9.0) : (y + (h - barH) * 0.58);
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
        } else if (t.type == "disp_lineout") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "LINE-OUT");
                const std::string pillTxt = live.lineOutMuted ? "MUET" : "ACTIF";
                const uint32_t pCol = live.lineOutMuted ? theme.danger : theme.ok;
                drawPill(ctx, fPill, px, y + h - 30.0, 20.0, pillTxt, withAlpha(pCol, 55), pCol);
                if (t.width >= 2 || t.height >= 2) {
                    std::string srcLbl = toUpperAscii(live.lineOutSource);
                    if (srcLbl == "LINE_IN") srcLbl = "LINE-IN";
                    if (srcLbl == "MICROPHONE") srcLbl = "MICRO";
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.52), fSub, srcLbl.c_str(), srcLbl.size());
                }
            }
        } else if (t.type == "disp_lineout_src") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "SRC LINE-OUT");
                std::string srcLbl = toUpperAscii(live.lineOutSource);
                if (srcLbl == "LINE_IN") srcLbl = "LINE-IN";
                else if (srcLbl == "MICROPHONE") srcLbl = "MICRO XLR";
                else if (srcLbl.empty()) srcLbl = "AUDIENCE";
                const BLFont& fSrc = (t.width == 1 && srcLbl.size() > 7) ? fSub : fVal;
                ctx.set_fill_style(BLRgba32(live.lineOutMuted ? theme.danger : theme.accent2));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.62), fSrc, srcLbl.c_str(), srcLbl.size());
                if (live.lineOutMuted) {
                    ctx.set_fill_style(BLRgba32(theme.danger));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 10.0), fSub, "MUET");
                }
            }
        } else if (t.type == "disp_brightness") {
            const int pct = std::clamp(live.lcdBrightness, 0, 100);
            const double norm = static_cast<double>(pct) / 100.0;
            const bool showBar = getParam(t, "showBar", "true") != "false";
            const std::string pctTxt = std::format("{}%", pct);
            const std::string hdr = truncateText("LUMINOSITE", maxHdrChars);

            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, hdr.c_str(), hdr.size());
            }

            if (t.height > t.width) {
                // Vertical VU-meter style (1x2 / 1x3)
                if (impl_->fontLoaded) {
                    ctx.set_fill_style(BLRgba32(pct == 0 ? theme.danger : theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + 38.0), fVal, pctTxt.c_str(), pctTxt.size());
                }
                if (showBar) {
                    const double barW = 18.0;
                    const double barX = x + (w - barW) * 0.5;
                    const double barTop = y + 48.0;
                    const double barBottom = y + h - 10.0;
                    const double barH = std::max(24.0, barBottom - barTop);
                    const double fillH = barH * norm;

                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 28)));
                    ctx.fill_round_rect(barX, barTop, barW, barH, barW * 0.45);
                    if (fillH > 1.0) {
                        BLGradient grad(BLLinearGradientValues(barX, barBottom, barX, barTop));
                        grad.add_stop(0.0, BLRgba32(theme.accent));
                        grad.add_stop(1.0, BLRgba32(theme.accent2));
                        ctx.set_fill_style(grad);
                        ctx.fill_round_rect(barX, barBottom - fillH, barW, fillH, barW * 0.45);
                    }
                    if (norm > 0.02 && norm < 0.99) {
                        const double tickY = barBottom - fillH;
                        ctx.set_fill_style(BLRgba32(withAlpha(theme.text, 210)));
                        ctx.fill_round_rect(barX - 3.0, tickY - 1.0, barW + 6.0, 2.0, 1.0);
                    }
                }
            } else {
                // Horizontal VU-meter style (1x1, 2x1, 2x2, etc.)
                if (impl_->fontLoaded) {
                    ctx.set_fill_style(BLRgba32(pct == 0 ? theme.danger : theme.text));
                    const BLFont& fv = (t.height >= 2) ? fValLg : fVal;
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), fv, pctTxt.c_str(), pctTxt.size());
                }
                if (showBar) {
                    const double barH = (t.height >= 2) ? 14.0 : 8.0;
                    const double barY = y + h - barH - 9.0;
                    const double fillW = innerW * norm;

                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 28)));
                    ctx.fill_round_rect(px, barY, innerW, barH, barH * 0.5);
                    if (fillW > 1.0) {
                        BLGradient grad(BLLinearGradientValues(px, barY, px + innerW, barY));
                        grad.add_stop(0.0, BLRgba32(theme.accent));
                        grad.add_stop(1.0, BLRgba32(theme.accent2));
                        ctx.set_fill_style(grad);
                        ctx.fill_round_rect(px, barY, fillW, barH, barH * 0.5);
                    }
                    if (norm > 0.02 && norm < 0.99) {
                        ctx.set_fill_style(BLRgba32(withAlpha(theme.text, 200)));
                        ctx.fill_round_rect(px + fillW - 1.0, barY - 1.5, 2.0, barH + 3.0, 1.0);
                    }
                }
            }
        } else if (t.type == "disp_media") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "MEDIA");
                const uint32_t col = live.mediaPlaying ? theme.ok : theme.textMuted;
                drawPill(ctx, fPill, x + w - 50.0, y + 7.0, 16.0, live.mediaPlaying ? "PLAY" : "PAUSE", withAlpha(col, 50), col);

                const bool compactTitle = (t.width == 1) || (live.mediaTitle == "Aucun media" && t.width <= 1);
                const BLFont& fMediaTitle = compactTitle ? fSub : fVal;
                const double charPx = compactTitle ? 6.8 : 9.8;
                const size_t maxTitleChars = static_cast<size_t>(std::max(6, static_cast<int>(innerW / charPx)));
                const std::string title = truncateText(live.mediaTitle, maxTitleChars);
                ctx.set_fill_style(BLRgba32(theme.text));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.60), fMediaTitle, title.c_str(), title.size());

                if (!live.mediaArtist.empty()) {
                    const std::string art = truncateText(live.mediaArtist, maxHdrChars + 4);
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 10.0), fSub, art.c_str(), art.size());
                }
            }
        } else if (t.type == "disp_cpu_ram") {
            const std::string mode = getParam(t, "mode", "both"); // "both" | "cpu" | "ram"
            const int cpu = static_cast<int>(std::lround(live.telemetry.cpuPercent));
            const int ram = static_cast<int>(std::lround(live.telemetry.ramPercent));
            if (impl_->fontLoaded) {
                if (mode == "cpu") {
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, py), fLabel, "CPU");
                    const std::string v = std::format("{}%", cpu);
                    ctx.set_fill_style(BLRgba32(cpu >= 85 ? theme.danger : theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), t.height >= 2 ? fValLg : fVal, v.c_str(), v.size());
                    const double barY = y + h - 14.0;
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 40)));
                    ctx.fill_round_rect(px, barY, innerW, 7.0, 3.5);
                    ctx.set_fill_style(BLRgba32(cpu >= 85 ? theme.danger : theme.accent2));
                    ctx.fill_round_rect(px, barY, innerW * std::clamp(live.telemetry.cpuPercent / 100.0, 0.0, 1.0), 7.0, 3.5);
                } else if (mode == "ram") {
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, py), fLabel, "RAM");
                    const std::string v = std::format("{}%", ram);
                    ctx.set_fill_style(BLRgba32(ram >= 85 ? theme.danger : theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.54), t.height >= 2 ? fValLg : fVal, v.c_str(), v.size());
                    if (live.telemetry.ramTotalGb > 0.1f && (t.width >= 2 || t.height >= 2)) {
                        const std::string sub = std::format("{:.1f}/{:.0f} Go", live.telemetry.ramUsedGb, live.telemetry.ramTotalGb);
                        ctx.set_fill_style(BLRgba32(theme.textMuted));
                        ctx.fill_utf8_text(BLPoint(px, y + h - 22.0), fSub, sub.c_str(), sub.size());
                    }
                    const double barY = y + h - 14.0;
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 40)));
                    ctx.fill_round_rect(px, barY, innerW, 7.0, 3.5);
                    ctx.set_fill_style(BLRgba32(ram >= 85 ? theme.danger : theme.accent));
                    ctx.fill_round_rect(px, barY, innerW * std::clamp(live.telemetry.ramPercent / 100.0, 0.0, 1.0), 7.0, 3.5);
                } else {
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, py), fLabel, "CPU / RAM");
                    const std::string cTxt = std::format("CPU {}%", cpu);
                    const std::string rTxt = std::format("RAM {}%", ram);
                    const double y1 = y + h * 0.48;
                    const double y2 = y + h * 0.78;
                    ctx.set_fill_style(BLRgba32(cpu >= 85 ? theme.danger : theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y1), fSub, cTxt.c_str(), cTxt.size());
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 38)));
                    ctx.fill_round_rect(px, y1 + 4.0, innerW, 5.0, 2.5);
                    ctx.set_fill_style(BLRgba32(cpu >= 85 ? theme.danger : theme.accent2));
                    ctx.fill_round_rect(px, y1 + 4.0, innerW * std::clamp(live.telemetry.cpuPercent / 100.0, 0.0, 1.0), 5.0, 2.5);

                    ctx.set_fill_style(BLRgba32(ram >= 85 ? theme.danger : theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y2), fSub, rTxt.c_str(), rTxt.size());
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 38)));
                    ctx.fill_round_rect(px, y2 + 4.0, innerW, 5.0, 2.5);
                    ctx.set_fill_style(BLRgba32(ram >= 85 ? theme.danger : theme.accent));
                    ctx.fill_round_rect(px, y2 + 4.0, innerW * std::clamp(live.telemetry.ramPercent / 100.0, 0.0, 1.0), 5.0, 2.5);
                }
            }
        } else if (t.type == "disp_gpu") {
            const std::string mode = getParam(t, "mode", "both"); // "both" | "usage" | "temp"
            const int usage = static_cast<int>(std::lround(live.telemetry.gpuPercent));
            const int temp  = static_cast<int>(std::lround(live.telemetry.gpuTempC));
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "GPU");
                if (!live.telemetry.gpuAvailable) {
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.60), fVal, "N/A");
                } else if (mode == "temp") {
                    const std::string v = std::format("{} C", temp);
                    ctx.set_fill_style(BLRgba32(temp >= 80 ? theme.danger : (temp >= 68 ? 0xFFF59E0Bu : theme.ok)));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.62), t.height >= 2 ? fValLg : fVal, v.c_str(), v.size());
                } else if (mode == "usage") {
                    const std::string v = std::format("{}%", usage);
                    ctx.set_fill_style(BLRgba32(theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), t.height >= 2 ? fValLg : fVal, v.c_str(), v.size());
                    const double barY = y + h - 14.0;
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 40)));
                    ctx.fill_round_rect(px, barY, innerW, 7.0, 3.5);
                    ctx.set_fill_style(BLRgba32(theme.ok));
                    ctx.fill_round_rect(px, barY, innerW * std::clamp(live.telemetry.gpuPercent / 100.0, 0.0, 1.0), 7.0, 3.5);
                } else {
                    const std::string uTxt = std::format("{}%", usage);
                    const std::string tTxt = std::format("{} C", temp);
                    ctx.set_fill_style(BLRgba32(theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), fVal, uTxt.c_str(), uTxt.size());
                    const uint32_t tCol = temp >= 80 ? theme.danger : (temp >= 68 ? 0xFFF59E0Bu : theme.ok);
                    ctx.set_fill_style(BLRgba32(tCol));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 18.0), fSub, tTxt.c_str(), tTxt.size());
                    const double barY = y + h - 10.0;
                    ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 40)));
                    ctx.fill_round_rect(px, barY, innerW, 5.0, 2.5);
                    ctx.set_fill_style(BLRgba32(tCol));
                    ctx.fill_round_rect(px, barY, innerW * std::clamp(live.telemetry.gpuPercent / 100.0, 0.0, 1.0), 5.0, 2.5);
                }
            }
        } else if (t.type == "disp_net") {
            const std::string mode = getParam(t, "mode", "both"); // "both" | "down" | "up"
            auto fmtRate = [](float kbps) -> std::string {
                if (kbps >= 1024.0f) return std::format("{:.1f} Mo/s", kbps / 1024.0f);
                return std::format("{:.0f} Ko/s", kbps);
            };
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "RESEAU");
                if (mode == "down") {
                    const std::string v = "DL " + fmtRate(live.telemetry.netDownKBps);
                    ctx.set_fill_style(BLRgba32(theme.accent2));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.62), fVal, v.c_str(), v.size());
                } else if (mode == "up") {
                    const std::string v = "UL " + fmtRate(live.telemetry.netUpKBps);
                    ctx.set_fill_style(BLRgba32(theme.accent));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.62), fVal, v.c_str(), v.size());
                } else {
                    const std::string dl = "DL " + fmtRate(live.telemetry.netDownKBps);
                    const std::string ul = "UL " + fmtRate(live.telemetry.netUpKBps);
                    ctx.set_fill_style(BLRgba32(theme.accent2));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.54), fSub, dl.c_str(), dl.size());
                    ctx.set_fill_style(BLRgba32(theme.accent));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.82), fSub, ul.c_str(), ul.size());
                }
            }
        } else if (t.type == "disp_clock") {
            const std::string mode = getParam(t, "mode", "both"); // "both" | "time" | "date"
            const bool showSec = getParam(t, "showSeconds", "false") == "true";
            const std::string tStr = showSec
                ? (live.telemetry.timeSecStr.empty() ? "00:00:00" : live.telemetry.timeSecStr)
                : (live.telemetry.timeStr.empty() ? "00:00" : live.telemetry.timeStr);
            const std::string dStr = live.telemetry.dateStr.empty() ? "--" : live.telemetry.dateStr;
            if (impl_->fontLoaded) {
                if (mode == "date") {
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, py), fLabel, "DATE");
                    ctx.set_fill_style(BLRgba32(theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.64), fVal, dStr.c_str(), dStr.size());
                } else if (mode == "time") {
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, py), fLabel, "HEURE");
                    ctx.set_fill_style(BLRgba32(theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.66), (t.width >= 2 || t.height >= 2) ? fValLg : fVal, tStr.c_str(), tStr.size());
                } else {
                    ctx.set_fill_style(BLRgba32(theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * 0.50), (t.width >= 2 && !showSec) ? fValLg : fVal, tStr.c_str(), tStr.size());
                    ctx.set_fill_style(BLRgba32(theme.accent2));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 12.0), fSub, dStr.c_str(), dStr.size());
                }
            }
        } else if (t.type == "disp_timer") {
            const uint64_t totalSec = live.timerElapsedMs / 1000ull;
            const uint64_t hrs = totalSec / 3600ull;
            const uint64_t mins = (totalSec % 3600ull) / 60ull;
            const uint64_t secs = totalSec % 60ull;
            const std::string txt = hrs > 0
                ? std::format("{:02}:{:02}:{:02}", hrs, mins, secs)
                : std::format("{:02}:{:02}", mins, secs);
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "CHRONO");
                const uint32_t col = live.timerRunning ? theme.ok : theme.textMuted;
                drawPill(ctx, fPill, x + w - 42.0, y + 7.0, 16.0, live.timerRunning ? "ON" : "OFF", withAlpha(col, 50), col);
                ctx.set_fill_style(BLRgba32(live.timerRunning ? theme.text : theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.66), (t.width >= 2 || t.height >= 2) ? fValLg : fVal, txt.c_str(), txt.size());
            }
        } else if (t.type == "disp_page") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "PAGE");
                const std::string v = std::format("{} / {}", activePageIndex + 1, std::max(1, totalPages));
                ctx.set_fill_style(BLRgba32(theme.accent2));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.62), t.height >= 2 ? fValLg : fVal, v.c_str(), v.size());
                if (!page.name.empty() && (t.width >= 2 || t.height >= 2)) {
                    const std::string nm = truncateText(page.name, maxHdrChars + 4);
                    ctx.set_fill_style(BLRgba32(theme.textMuted));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 12.0), fSub, nm.c_str(), nm.size());
                }
            }
        } else if (t.type == "disp_mic_preset") {
            if (impl_->fontLoaded) {
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, "PRESET MICRO");
                const std::string nm = truncateText(live.activeMicPresetName.empty() ? "Custom" : live.activeMicPresetName, maxHdrChars + 4);
                ctx.set_fill_style(BLRgba32(theme.text));
                ctx.fill_utf8_text(BLPoint(px, y + h * 0.56), fVal, nm.c_str(), nm.size());
                std::string flags;
                if (live.micGateEnabled) flags += "GATE ";
                if (live.micCompEnabled) flags += "COMP ";
                if (live.micLimiterEnabled) flags += "LIM";
                if (!flags.empty()) {
                    ctx.set_fill_style(BLRgba32(theme.accent2));
                    ctx.fill_utf8_text(BLPoint(px, y + h - 10.0), fSub, flags.c_str(), flags.size());
                }
            }
        } else {
            // Structured JSON-RPC 2.0 plugin tile or generic fallback
            std::string title = toUpperAscii(t.type);
            if (title.starts_with("DISP_")) title = title.substr(5);
            else if (title.starts_with("PLUGIN:")) {
                const auto lastColon = title.rfind(':');
                if (lastColon != std::string::npos) title = title.substr(lastColon + 1);
            }
            std::string mainVal = "--";
            std::string subVal;
            std::string badge;
            uint32_t accentCol = theme.accent2;
            float progress = -1.0f;
            std::vector<std::string> lines;

            if (auto pit = live.pluginTiles.find(t.uid); pit != live.pluginTiles.end()) {
                const auto& ps = pit->second;
                if (!ps.title.empty()) title = toUpperAscii(ps.title);
                if (!ps.value.empty()) mainVal = ps.value;
                subVal   = ps.subtitle;
                badge    = ps.badge;
                progress = ps.progress;
                lines    = ps.lines;
                if (ps.accentHex.size() == 7 && ps.accentHex[0] == '#') {
                    try {
                        const uint32_t rgb = static_cast<uint32_t>(std::stoul(ps.accentHex.substr(1), nullptr, 16));
                        accentCol = 0xFF000000u | rgb;
                    } catch (...) {}
                }
            } else if (auto it = live.customText.find(t.uid); it != live.customText.end()) {
                mainVal = it->second.first;
                subVal  = it->second.second;
            }

            if (impl_->fontLoaded) {
                const std::string hdr = truncateText(title, badge.empty() ? maxHdrChars : std::max<size_t>(4, maxHdrChars - 4));
                ctx.set_fill_style(BLRgba32(theme.textMuted));
                ctx.fill_utf8_text(BLPoint(px, py), fLabel, hdr.c_str(), hdr.size());

                if (!badge.empty()) {
                    const std::string bUp = truncateText(toUpperAscii(badge), 6);
                    const double pillW = std::max(28.0, static_cast<double>(bUp.size()) * 6.2 + 10.0);
                    drawPill(ctx, fPill, x + w - pillW - 6.0, y + 6.0, 15.0, bUp, withAlpha(accentCol, 55), accentCol);
                }

                if (!lines.empty()) {
                    // Multi-line feed rendering (e.g. Twitch Live Chat on 2x2 / 3x2 / 4x2 tiles)
                    const double lineH = 16.0;
                    const double startY = y + 36.0;
                    const int maxLines = std::max(1, static_cast<int>((h - 42.0) / lineH));
                    const size_t maxChars = static_cast<size_t>(std::max(12, static_cast<int>(innerW / 5.9)));
                    const size_t startIdx = (lines.size() > static_cast<size_t>(maxLines))
                                          ? (lines.size() - static_cast<size_t>(maxLines)) : 0;
                    for (size_t i = startIdx; i < lines.size(); ++i) {
                        const double ly = startY + static_cast<double>(i - startIdx) * lineH;
                        const std::string& raw = lines[i];
                        const auto colon = raw.find(": ");
                        if (colon != std::string::npos && colon > 0 && colon < 18) {
                            const std::string user = raw.substr(0, colon + 1);
                            const std::string rest = raw.substr(colon + 1);
                            const double userW = static_cast<double>(user.size()) * 6.2;
                            ctx.set_fill_style(BLRgba32(accentCol));
                            ctx.fill_utf8_text(BLPoint(px, ly), fSub, user.c_str(), user.size());
                            const size_t remChars = (maxChars > user.size() + 1) ? (maxChars - user.size()) : 4;
                            const std::string msgTxt = truncateText(rest, remChars);
                            ctx.set_fill_style(BLRgba32(theme.text));
                            ctx.fill_utf8_text(BLPoint(px + userW, ly), fSub, msgTxt.c_str(), msgTxt.size());
                        } else {
                            const std::string lnTxt = truncateText(raw, maxChars);
                            ctx.set_fill_style(BLRgba32(theme.text));
                            ctx.fill_utf8_text(BLPoint(px, ly), fSub, lnTxt.c_str(), lnTxt.size());
                        }
                    }
                } else {
                    const BLFont& fMain = (t.height >= 2 && mainVal.size() <= 7) ? fValLg
                                        : (t.width == 1 && mainVal.size() > 7)  ? fSub
                                                                                : fVal;
                    const size_t maxValChars = static_cast<size_t>(std::max(5, static_cast<int>(innerW / (fMain.size() * 0.56))));
                    const std::string valTxt = truncateText(mainVal, maxValChars);
                    ctx.set_fill_style(BLRgba32(theme.text));
                    ctx.fill_utf8_text(BLPoint(px, y + h * (progress >= 0.0f ? 0.52 : 0.58)), fMain, valTxt.c_str(), valTxt.size());

                    if (!subVal.empty()) {
                        const size_t maxSubChars = static_cast<size_t>(std::max(6, static_cast<int>(innerW / 6.2)));
                        const std::string sTxt = truncateText(subVal, maxSubChars);
                        ctx.set_fill_style(BLRgba32(accentCol));
                        const double subY = (progress >= 0.0f) ? (y + h - 18.0) : (y + h - 10.0);
                        ctx.fill_utf8_text(BLPoint(px, subY), fSub, sTxt.c_str(), sTxt.size());
                    }
                }
            }

            if (progress >= 0.0f) {
                const double norm = std::clamp(static_cast<double>(progress), 0.0, 1.0);
                const double barH = 6.0;
                const double barY = y + h - barH - 6.0;
                ctx.set_fill_style(BLRgba32(withAlpha(theme.textMuted, 35)));
                ctx.fill_round_rect(px, barY, innerW, barH, 3.0);
                if (norm > 0.01) {
                    ctx.set_fill_style(BLRgba32(accentCol));
                    ctx.fill_round_rect(px, barY, innerW * norm, barH, 3.0);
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
    const int bright = std::clamp(brightnessPercent, 0, 100);
    if (bright == 0) {
        std::fill(outRgb565.begin(), outRgb565.end(), uint8_t{0});
        return true;
    }
    const auto* base = static_cast<const uint8_t*>(imgData.pixel_data);
    auto* dst16 = reinterpret_cast<uint16_t*>(outRgb565.data());

    if (bright >= 100) {
        for (int row = 0; row < kH; ++row) {
            const uint8_t* srcRow = base + static_cast<size_t>(row) * static_cast<size_t>(imgData.stride);
            for (int col = 0; col < kW; ++col) {
                const uint8_t b = srcRow[col * 4 + 0];
                const uint8_t g = srcRow[col * 4 + 1];
                const uint8_t r = srcRow[col * 4 + 2];
                *dst16++ = packRgb565(r, g, b);
            }
        }
    } else {
        for (int row = 0; row < kH; ++row) {
            const uint8_t* srcRow = base + static_cast<size_t>(row) * static_cast<size_t>(imgData.stride);
            for (int col = 0; col < kW; ++col) {
                const uint8_t b = static_cast<uint8_t>((static_cast<int>(srcRow[col * 4 + 0]) * bright) / 100);
                const uint8_t g = static_cast<uint8_t>((static_cast<int>(srcRow[col * 4 + 1]) * bright) / 100);
                const uint8_t r = static_cast<uint8_t>((static_cast<int>(srcRow[col * 4 + 2]) * bright) / 100);
                *dst16++ = packRgb565(r, g, b);
            }
        }
    }

    return true;
}

} // namespace osc
