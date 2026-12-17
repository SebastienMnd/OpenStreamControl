#include "hsm/device_service.hpp"
#include "hsm/gesture_detector.hpp"
#include "hsm/mic_dsp.hpp"
#include "hsm/mixer.hpp"
#include "hsm/stream200_xlr.hpp"
#include "osc/config.hpp"
#include "osc/engine.hpp"
#include "osc/hercules_xml.hpp"
#include "osc/lcd_theme.hpp"
#include "osc/tile_compositor.hpp"
#include "osc/wasapi_audio.hpp"

#include <conio.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace {

void printUsage() {
    std::cout <<
        "OpenStream Control v0.1 — hsm_probe (Socle USB Natif Pur)\n"
        "Usage:\n"
        "  hsm_probe --info                      Handshake EP0 Stream 200 XLR\n"
        "  hsm_probe --service                   Mode service asynchrone + reconnexion hot-plug + mire 4x3 + LEDs live\n"
        "  hsm_probe --live                      Mode temps reel decode (multigestes, encodeurs, volume + synchro LEDs)\n"
        "  hsm_probe --poll                      Affiche en direct les deltas bruts cmdId=0x01\n"
        "  hsm_probe --test-lcd                  Mire 4x3 (12 Tiles) 480x272 RGB565\n"
        "  hsm_probe --wizard-buttons <dossier>  Assistant boutons & encodeurs (anti-rebond encodeur) -> buttons_mapping.*\n"
        "  hsm_probe --wizard-leds <dossier>     Assistant 17 LEDs + correlation bouton -> leds_mapping.*\n"
        "  hsm_probe --test-mixer <dossier>      Scan guide des 23 canaux mixeur (cmdId=0x04) -> mixer_mapping.*\n"
        "  hsm_probe --test-dsp                  Test interactif du DSP Micro XLR (Gain, +48V, Gate, EQ 6 bandes)\n";
}

std::string bytesToHex(const std::vector<uint8_t>& v) {
    std::string out;
    out.reserve(v.size() * 3);
    for (size_t i = 0; i < v.size(); ++i) {
        if (i > 0) out += ' ';
        out += std::format("{:02X}", v[i]);
    }
    return out;
}

std::string jsonEscape(std::string_view s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:   out += c; break;
        }
    }
    return out;
}

void printHexDiff(const std::vector<uint8_t>& prev, const std::vector<uint8_t>& curr) {
    std::cout << std::format("[RX {} o] ", curr.size());
    for (size_t i = 0; i < curr.size(); ++i) {
        const bool changed = (i >= prev.size()) || (prev[i] != curr[i]);
        if (changed) {
            std::cout << std::format("*{:02X}:{:02X}* ", i, curr[i]);
        }
    }
    std::cout << "\n";
}

struct ByteDiff {
    size_t  offset  = 0;
    uint8_t before  = 0;
    uint8_t after   = 0;
    uint8_t xorMask = 0;
};

std::vector<ByteDiff> computeDiffs(const std::vector<uint8_t>& base, const std::vector<uint8_t>& curr) {
    std::vector<ByteDiff> diffs;
    const size_t n = std::max(base.size(), curr.size());
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = (i < base.size()) ? base[i] : 0;
        const uint8_t c = (i < curr.size()) ? curr[i] : 0;
        if (b != c) {
            diffs.push_back(ByteDiff{ i, b, c, static_cast<uint8_t>(b ^ c) });
        }
    }
    return diffs;
}

std::string formatDiffsShort(const std::vector<ByteDiff>& diffs) {
    if (diffs.empty()) return "(aucun changement)";
    std::string out;
    for (size_t i = 0; i < diffs.size(); ++i) {
        if (i > 0) out += ", ";
        out += std::format("off 0x{:02X}: {:02X}->{:02X} (xor {:02X})",
                           diffs[i].offset, diffs[i].before, diffs[i].after, diffs[i].xorMask);
    }
    return out;
}

void flushKeyboard() {
    while (_kbhit()) {
        (void)_getch();
    }
}

// Wait until hardware sends identical packets for quietMs consecutive milliseconds.
// Prevents residual encoder ticks or button release edges from bleeding into the next step.
bool waitUntilQuiet(osc::hsm::Stream200XlrWinUsb& dev,
                    std::vector<uint8_t>& outStable,
                    std::string& outError,
                    int quietMs = 650) {
    if (!dev.pollRawInput(outStable, outError)) return false;
    auto lastChange = std::chrono::steady_clock::now();
    std::vector<uint8_t> curr;

    while (true) {
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        if (!dev.pollRawInput(curr, outError)) return false;
        if (curr != outStable) {
            outStable = curr;
            lastChange = std::chrono::steady_clock::now();
        }
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - lastChange
        ).count();
        if (elapsed >= quietMs) {
            return true;
        }
    }
}

enum class CaptureOutcome {
    HardwareEvent,
    Skipped,
    ManualComment,
    Error
};

// Captures hardware input with reduced encoder sensitivity:
// - For rotary encoders (requiredHits = 3): ignores accidental 1-tick micro-bumps,
//   requires `requiredHits` changes (or a sustained turn) and waits for full quiet settle afterwards.
// - Records both the primary delta and any distinct packet samples seen during the gesture.
CaptureOutcome captureHardwareGesture(osc::hsm::Stream200XlrWinUsb& dev,
                                      const std::vector<uint8_t>& baseline,
                                      int requiredHits,
                                      bool allowManualKey,
                                      std::vector<uint8_t>& outPrimaryPayload,
                                      std::vector<ByteDiff>& outPrimaryDiffs,
                                      std::vector<std::string>& outSamplesHex,
                                      std::string& outError) {
    flushKeyboard();
    outPrimaryPayload.clear();
    outPrimaryDiffs.clear();
    outSamplesHex.clear();

    std::vector<uint8_t> prev = baseline;
    std::vector<uint8_t> curr;
    int hitCount = 0;

    while (true) {
        if (!dev.pollRawInput(curr, outError)) {
            return CaptureOutcome::Error;
        }

        if (curr != prev) {
            auto diffs = computeDiffs(baseline, curr);
            if (!diffs.empty()) {
                ++hitCount;
                if (outPrimaryDiffs.empty()) {
                    outPrimaryPayload = curr;
                    outPrimaryDiffs   = std::move(diffs);
                }
                const std::string hex = bytesToHex(curr);
                if (outSamplesHex.size() < 6 &&
                    std::find(outSamplesHex.begin(), outSamplesHex.end(), hex) == outSamplesHex.end()) {
                    outSamplesHex.push_back(hex);
                }
                if (requiredHits > 1 && hitCount < requiredHits) {
                    std::cout << "." << std::flush;
                }
                if (hitCount >= requiredHits) {
                    // Wait until user finishes turning/releasing (700 ms of complete stillness)
                    std::vector<uint8_t> settled;
                    (void)waitUntilQuiet(dev, settled, outError, 700);
                    return CaptureOutcome::HardwareEvent;
                }
            }
            prev = curr;
        }

        if (_kbhit()) {
            const int ch = _getch();
            if (ch == 's' || ch == 'S') {
                return CaptureOutcome::Skipped;
            }
            if (allowManualKey && (ch == 'c' || ch == 'C' || ch == '\r' || ch == '\n')) {
                return CaptureOutcome::ManualComment;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
    }
}

struct ControlRecord {
    std::string id;
    std::string label;
    bool isEncoder = false;
    bool skipped   = false;
    std::vector<ByteDiff> diffs;
    std::vector<uint8_t> rawPayload;
    std::vector<std::string> samplesHex;
};

struct LedRecord {
    uint32_t bitIndex = 0;
    uint32_t bitMask  = 0;
    bool lit          = true;
    std::string userNote;
    std::vector<ByteDiff> diffs;
    std::vector<uint8_t> rawPayload;
};

void clearLcdToDark(osc::hsm::Stream200XlrWinUsb& dev) {
    using namespace osc::hsm;
    const uint16_t px = packRgb565(11, 14, 20);
    std::vector<uint8_t> frame(kLcdFrameBytesRgb565);
    for (size_t i = 0; i < kLcdFrameBytesRgb565; i += 2) {
        frame[i]     = static_cast<uint8_t>(px & 0xFFu);
        frame[i + 1] = static_cast<uint8_t>((px >> 8) & 0xFFu);
    }
    std::string ignoreErr;
    (void)dev.writeFrameRgb565(frame, ignoreErr);
}

int runButtonsWizard(osc::hsm::Stream200XlrWinUsb& dev, const std::filesystem::path& resultsDir) {
    std::string err;
    std::error_code ec;
    std::filesystem::create_directories(resultsDir, ec);

    // Clear previous Hercules LCD screen & reset all LEDs cleanly
    clearLcdToDark(dev);
    (void)dev.setLeds(0xFFFFFFFFu, 0u, 0u, err);

    std::cout << "\n==================================================================\n";
    std::cout << "  SCAN 1/2 : BOUTONS, ENCODEURS & POTENTIOMETRE — STREAM 200 XLR\n";
    std::cout << "==================================================================\n";
    std::cout << "Ecran LCD nettoye. Sensibilite encodeurs reduite (3 crans + 0.7 s repos).\n";
    std::cout << "Appuyez sur [S] pour passer une etape non applicable.\n\n";
    std::cout << "Calibration repos en cours (ne touchez a rien)... " << std::flush;

    std::vector<uint8_t> baseline;
    if (!waitUntilQuiet(dev, baseline, err, 700)) {
        std::cerr << "\n[ERREUR] Calibration impossible: " << err << "\n";
        return 2;
    }
    std::cout << std::format("OK ({} octets)\n\n", baseline.size());

    struct StepDef { const char* id; const char* prompt; bool isEncoderRotation; };
    const std::vector<StepDef> steps = {
        { "enc1_cw",          "Encodeur 1 (gauche sous ecran) -> TOURNEZ A DROITE (3 crans)", true  },
        { "enc1_ccw",         "Encodeur 1 (gauche sous ecran) -> TOURNEZ A GAUCHE (3 crans)", true  },
        { "enc1_click",       "Encodeur 1 (gauche sous ecran) -> APPUYEZ (clic)",             false },

        { "enc2_cw",          "Encodeur 2 (2e sous ecran) -> TOURNEZ A DROITE (3 crans)",     true  },
        { "enc2_ccw",         "Encodeur 2 (2e sous ecran) -> TOURNEZ A GAUCHE (3 crans)",     true  },
        { "enc2_click",       "Encodeur 2 (2e sous ecran) -> APPUYEZ (clic)",                 false },

        { "enc3_cw",          "Encodeur 3 (3e sous ecran) -> TOURNEZ A DROITE (3 crans)",     true  },
        { "enc3_ccw",         "Encodeur 3 (3e sous ecran) -> TOURNEZ A GAUCHE (3 crans)",     true  },
        { "enc3_click",       "Encodeur 3 (3e sous ecran) -> APPUYEZ (clic)",                 false },

        { "enc4_cw",          "Encodeur 4 (droite sous ecran) -> TOURNEZ A DROITE (3 crans)", true  },
        { "enc4_ccw",         "Encodeur 4 (droite sous ecran) -> TOURNEZ A GAUCHE (3 crans)", true  },
        { "enc4_click",       "Encodeur 4 (droite sous ecran) -> APPUYEZ (clic)",             false },

        { "btn_bottom_1",     "Bouton d'action bas 1 (gauche) -> APPUYEZ",                    false },
        { "btn_bottom_2",     "Bouton d'action bas 2 -> APPUYEZ",                             false },
        { "btn_bottom_3",     "Bouton d'action bas 3 -> APPUYEZ",                             false },
        { "btn_bottom_4",     "Bouton d'action bas 4 (droite) -> APPUYEZ",                    false },

        { "vol_knob_click",   "Molette Volume Sortie -> APPUYEZ (ou [S] si non cliquable)",   false },
        { "btn_creator_aud",  "Bouton CREATOR / AUDIENCE -> APPUYEZ (ou [S] si absent)",      false },
        { "btn_link",         "Bouton LINK -> APPUYEZ (ou [S] si absent)",                    false },
        { "btn_panic_mute",   "Bouton PANIC / MUTE ALL -> APPUYEZ (ou [S] si absent)",        false },
        { "btn_page",         "Bouton PAGE -> APPUYEZ (ou [S] si absent)",                    false },
    };

    std::vector<ControlRecord> controls;
    controls.reserve(steps.size() + 3);

    for (size_t i = 0; i < steps.size(); ++i) {
        std::vector<uint8_t> stepBase;
        if (!waitUntilQuiet(dev, stepBase, err, 250)) {
            std::cerr << "\n[ERREUR] " << err << "\n";
            return 2;
        }

        std::cout << std::format("[{:2}/{}] {} : ", i + 1, steps.size(), steps[i].prompt) << std::flush;

        ControlRecord rec;
        rec.id        = steps[i].id;
        rec.label     = steps[i].prompt;
        rec.isEncoder = steps[i].isEncoderRotation;

        const int reqHits = steps[i].isEncoderRotation ? 3 : 1;
        auto outcome = captureHardwareGesture(
            dev, stepBase, reqHits, false,
            rec.rawPayload, rec.diffs, rec.samplesHex, err
        );

        if (outcome == CaptureOutcome::Error) {
            std::cerr << "\n[ERREUR] " << err << "\n";
            return 2;
        }
        if (outcome == CaptureOutcome::Skipped) {
            rec.skipped = true;
            std::cout << " [PASSE]\n";
        } else {
            std::cout << " [OK] " << formatDiffsShort(rec.diffs) << "\n";
        }
        controls.push_back(std::move(rec));
    }

    // ---- CALIBRATION POTENTIOMETRE VOLUME (MIN / MID / MAX) ----
    std::cout << "\n--- CALIBRATION POTENTIOMETRE VOLUME (BUTEE MIN -> MILIEU -> BUTEE MAX) ---\n";
    struct CalStep { const char* id; const char* prompt; };
    const std::vector<CalStep> calSteps = {
        { "vol_knob_min", "Tournez la molette de volume a fond a GAUCHE (butee MIN), puis appuyez sur [Entree]" },
        { "vol_knob_mid", "Placez la molette de volume au MILIEU (~50 %), puis appuyez sur [Entree]" },
        { "vol_knob_max", "Tournez la molette de volume a fond a DROITE (butee MAX), puis appuyez sur [Entree]" },
    };

    std::vector<uint8_t> minPayload;
    for (const auto& cs : calSteps) {
        flushKeyboard();
        std::cout << "  -> " << cs.prompt << " : " << std::flush;
        std::string dummy;
        std::getline(std::cin, dummy);

        ControlRecord rec;
        rec.id        = cs.id;
        rec.label     = cs.prompt;
        rec.isEncoder = true;
        if (!waitUntilQuiet(dev, rec.rawPayload, err, 250)) {
            std::cerr << "[ERREUR] " << err << "\n";
            return 2;
        }
        if (minPayload.empty()) {
            minPayload = rec.rawPayload;
            rec.diffs = computeDiffs(baseline, rec.rawPayload);
        } else {
            rec.diffs = computeDiffs(minPayload, rec.rawPayload);
        }
        std::cout << "     [CAPTURE] " << formatDiffsShort(rec.diffs) << "\n";
        controls.push_back(std::move(rec));
    }

    // Save separate buttons results
    const auto jsonPath = resultsDir / "buttons_mapping.json";
    const auto mdPath   = resultsDir / "buttons_mapping.md";

    {
        std::ofstream jf(jsonPath, std::ios::binary);
        const auto& info = dev.handshakeInfo();
        jf << "{\n";
        jf << "  \"device\": \"Hercules Stream 200 XLR (VID_06F8&PID_E054)\",\n";
        jf << std::format("  \"protocolVersion\": \"{}.{}\",\n", info.protocolVersionMajor, info.protocolVersionMinor);
        jf << std::format("  \"baselineSize\": {},\n", baseline.size());
        jf << std::format("  \"baselineHex\": \"{}\",\n", bytesToHex(baseline));
        jf << "  \"controls\": [\n";
        for (size_t i = 0; i < controls.size(); ++i) {
            const auto& c = controls[i];
            jf << "    {\n";
            jf << std::format("      \"id\": \"{}\",\n", jsonEscape(c.id));
            jf << std::format("      \"label\": \"{}\",\n", jsonEscape(c.label));
            jf << std::format("      \"isEncoder\": {},\n", c.isEncoder ? "true" : "false");
            jf << std::format("      \"skipped\": {},\n", c.skipped ? "true" : "false");
            jf << std::format("      \"rawHex\": \"{}\",\n", bytesToHex(c.rawPayload));
            jf << "      \"samplesHex\": [";
            for (size_t s = 0; s < c.samplesHex.size(); ++s) {
                if (s > 0) jf << ", ";
                jf << "\"" << c.samplesHex[s] << "\"";
            }
            jf << "],\n";
            jf << "      \"diffs\": [";
            for (size_t d = 0; d < c.diffs.size(); ++d) {
                if (d > 0) jf << ", ";
                jf << std::format("{{\"offset\": {}, \"before\": {}, \"after\": {}, \"xor\": {}}}",
                                  c.diffs[d].offset, c.diffs[d].before, c.diffs[d].after, c.diffs[d].xorMask);
            }
            jf << "]\n";
            jf << "    }" << (i + 1 < controls.size() ? "," : "") << "\n";
        }
        jf << "  ]\n";
        jf << "}\n";
    }

    {
        std::ofstream mf(mdPath, std::ios::binary);
        mf << "# Résultats Scan Boutons & Encodeurs — Hercules Stream 200 XLR\n\n";
        mf << std::format("- **Trame repos (`cmdId=0x01`)** : {} octets (`{}`)\n\n", baseline.size(), bytesToHex(baseline));
        mf << "| ID | Action | Statut | Deltas observés |\n| --- | --- | --- | --- |\n";
        for (const auto& c : controls) {
            mf << std::format("| `{}` | {} | {} | `{}` |\n",
                              c.id, c.label, c.skipped ? "Passé" : "Capturé",
                              c.skipped ? "-" : formatDiffsShort(c.diffs));
        }
    }

    std::cout << "\n[TERMINE] Resultats boutons/encodeurs sauvegardes dans :\n";
    std::cout << "  - " << jsonPath.string() << "\n";
    std::cout << "  - " << mdPath.string() << "\n";
    return 0;
}

int runLedsWizard(osc::hsm::Stream200XlrWinUsb& dev, const std::filesystem::path& resultsDir) {
    std::string err;
    std::error_code ec;
    std::filesystem::create_directories(resultsDir, ec);

    // Clear previous Hercules LCD screen & turn off all 32 LED bits (solid + blink)
    clearLcdToDark(dev);
    const uint32_t maskAll = 0xFFFFFFFFu;
    (void)dev.setLeds(maskAll, 0u, 0u, err);

    std::cout << "\n==================================================================\n";
    std::cout << "  SCAN 2/2 : LES 17 LEDs (bits 0..16) — HERCULES STREAM 200 XLR\n";
    std::cout << "==================================================================\n";
    std::cout << "Ecran LCD nettoye et commande extinction totale LEDs (0xFFFFFFFF) envoyee.\n";
    std::cout << "Note : si la LED 1 de l'anneau clignote encore (volume au min/mute),\n";
    std::cout << "       montez legerement la molette volume avant de commencer.\n";
    std::cout << "Pour chaque LED allumee sur le controleur :\n";
    std::cout << "  -> APPUYEZ sur le bouton eclaire pour l'associer automatiquement\n";
    std::cout << "  -> Ou appuyez sur [C] (ou Entree) pour saisir un nom manuel (ex: LED Creator, Anneau 1/8)\n";
    std::cout << "  -> Ou appuyez sur [S] si aucune nouvelle LED ne s'allume\n\n";

    std::vector<LedRecord> leds;
    leds.reserve(osc::hsm::kMaxLedsCount);

    for (uint32_t bit = 0; bit < osc::hsm::kMaxLedsCount; ++bit) {
        const uint32_t onBit = (1u << bit);
        if (!dev.setLeds(maskAll, onBit, 0u, err)) {
            std::cerr << "[ERREUR setLeds] " << err << "\n";
            return 3;
        }

        std::vector<uint8_t> stepBase;
        if (!waitUntilQuiet(dev, stepBase, err, 250)) {
            std::cerr << "[ERREUR] " << err << "\n";
            return 3;
        }

        std::cout << std::format("[LED bit {:2}/16 | 0x{:05X}] ALLUMEE -> Appuyez/tournez le controle ([C]=manuel, [S]=eteinte) : ",
                                 bit, onBit) << std::flush;

        LedRecord lrec;
        lrec.bitIndex = bit;
        lrec.bitMask  = onBit;
        std::vector<std::string> samples;

        auto outcome = captureHardwareGesture(
            dev, stepBase, 1, true,
            lrec.rawPayload, lrec.diffs, samples, err
        );

        if (outcome == CaptureOutcome::Error) {
            std::cerr << "\n[ERREUR] " << err << "\n";
            return 3;
        }

        if (outcome == CaptureOutcome::Skipped) {
            lrec.lit = false;
            lrec.userNote = "aucune_led_visible";
            std::cout << "[AUCUNE]\n";
        } else if (outcome == CaptureOutcome::ManualComment) {
            std::cout << "\n    Nom / position de la LED (ex: LED Creator, Anneau vol 1/8) : ";
            std::getline(std::cin, lrec.userNote);
        } else {
            std::cout << std::format("[CONTROLE DETECTE : {}]\n", formatDiffsShort(lrec.diffs));
            std::cout << "    Note optionnelle (ex: anneau vol 3/8, ou [Entree] pour passer) : ";
            std::getline(std::cin, lrec.userNote);
        }
        leds.push_back(std::move(lrec));
    }

    (void)dev.setLeds(maskAll, 0u, 0u, err);

    // Save separate LEDs results
    const auto jsonPath = resultsDir / "leds_mapping.json";
    const auto mdPath   = resultsDir / "leds_mapping.md";

    {
        std::ofstream jf(jsonPath, std::ios::binary);
        jf << "{\n";
        jf << "  \"device\": \"Hercules Stream 200 XLR (VID_06F8&PID_E054)\",\n";
        jf << "  \"leds\": [\n";
        for (size_t i = 0; i < leds.size(); ++i) {
            const auto& l = leds[i];
            jf << "    {\n";
            jf << std::format("      \"bit\": {},\n", l.bitIndex);
            jf << std::format("      \"maskHex\": \"0x{:05X}\",\n", l.bitMask);
            jf << std::format("      \"lit\": {},\n", l.lit ? "true" : "false");
            jf << std::format("      \"userNote\": \"{}\",\n", jsonEscape(l.userNote));
            jf << std::format("      \"rawHex\": \"{}\",\n", bytesToHex(l.rawPayload));
            jf << "      \"diffs\": [";
            for (size_t d = 0; d < l.diffs.size(); ++d) {
                if (d > 0) jf << ", ";
                jf << std::format("{{\"offset\": {}, \"before\": {}, \"after\": {}, \"xor\": {}}}",
                                  l.diffs[d].offset, l.diffs[d].before, l.diffs[d].after, l.diffs[d].xorMask);
            }
            jf << "]\n";
            jf << "    }" << (i + 1 < leds.size() ? "," : "") << "\n";
        }
        jf << "  ]\n";
        jf << "}\n";
    }

    {
        std::ofstream mf(mdPath, std::ios::binary);
        mf << "# Résultats Scan des 17 LEDs — Hercules Stream 200 XLR\n\n";
        mf << "| Bit | Masque | Allumée | Note utilisateur | Deltas contrôle associé |\n| --- | --- | --- | --- | --- |\n";
        for (const auto& l : leds) {
            mf << std::format("| {} | `0x{:05X}` | {} | {} | `{}` |\n",
                              l.bitIndex, l.bitMask, l.lit ? "Oui" : "Non",
                              l.userNote.empty() ? "-" : l.userNote,
                              l.diffs.empty() ? "-" : formatDiffsShort(l.diffs));
        }
    }

    std::cout << "\n[TERMINE] Resultats LEDs sauvegardes dans :\n";
    std::cout << "  - " << jsonPath.string() << "\n";
    std::cout << "  - " << mdPath.string() << "\n";
    return 0;
}

int runMixerWizard(osc::hsm::Stream200XlrWinUsb& dev, const std::filesystem::path& resultsDir) {
    std::string err;
    std::error_code ec;
    std::filesystem::create_directories(resultsDir, ec);

    std::cout << "\n==================================================================\n";
    std::cout << "  ETAPE 1.2 : SCAN DU MIXEUR MATERIEL (23 CANAUX, cmdId=0x04)\n";
    std::cout << "==================================================================\n";
    std::cout << "Preparation :\n";
    std::cout << "  1. Lancez une musique/video sur votre PC vers une sortie Hercules (ex: System/Music/Game)\n";
    std::cout << "     avec votre casque branche sur le Stream 200 XLR.\n";
    std::cout << "  2. Pour chaque canal (0 a 22), le script va le MUTER temporairement.\n";
    std::cout << "     - Si le son est coupe : tapez son nom (ex: 'System Creator', 'Master Casque') + Entree.\n";
    std::cout << "     - Si aucun effet      : appuyez simplement sur Entree.\n";
    std::cout << "     - Tapez 'v' + Entree  : teste en plus une variation de volume 30% -> 100% sur ce canal.\n";
    std::cout << "     (Chaque canal est automatiquement DEMUTE avant de passer au suivant.)\n\n";

    struct MixerEntry {
        uint8_t channel = 0;
        std::string group;
        std::string note;
        bool volumeTested = false;
    };

    std::vector<MixerEntry> entries;
    entries.reserve(23);

    for (uint8_t ch = 0; ch <= 22; ++ch) {
        const char* group = (ch < 8)  ? "Bus A (0..7)"
                          : (ch < 16) ? "Bus B (8..15)"
                                      : "Masters / Entrees (16..22)";

        if (!dev.setMixerChannelMute(ch, true, err)) {
            std::cerr << "[ERREUR Mute ch " << static_cast<int>(ch) << "] " << err << "\n";
            return 5;
        }

        std::cout << std::format("  [Canal {:2}/22 | 0x{:06X} | {}] MUTE ACTIF -> Effet ? (nom / 'v'=test vol / [Entree]=aucun) : ",
                                 ch, (1u << ch), group) << std::flush;
        std::string line;
        std::getline(std::cin, line);

        // Immediately unmute so audio always returns cleanly
        if (!dev.setMixerChannelMute(ch, false, err)) {
            std::cerr << "[ERREUR Unmute ch " << static_cast<int>(ch) << "] " << err << "\n";
            return 5;
        }

        bool volTested = false;
        if (line == "v" || line == "V") {
            volTested = true;
            std::cout << "     -> Test volume : 30% (1.5 s)... " << std::flush;
            (void)dev.setMixerChannelVolume(ch, 30.0f, err);
            std::this_thread::sleep_for(std::chrono::milliseconds(1500));
            std::cout << "100% (restaure) ! Nom de ce canal : " << std::flush;
            (void)dev.setMixerChannelVolume(ch, 100.0f, err);
            std::getline(std::cin, line);
        }

        entries.push_back(MixerEntry{ ch, group, line, volTested });
    }

    const auto jsonPath = resultsDir / "mixer_mapping.json";
    const auto mdPath   = resultsDir / "mixer_mapping.md";

    {
        std::ofstream jf(jsonPath, std::ios::binary);
        jf << "{\n";
        jf << "  \"device\": \"Hercules Stream 200 XLR (VID_06F8&PID_E054)\",\n";
        jf << "  \"command\": \"cmdId=0x04 (flags 0x02=volume, 0x04=mute, 0x01=switches)\",\n";
        jf << "  \"channels\": [\n";
        for (size_t i = 0; i < entries.size(); ++i) {
            const auto& e = entries[i];
            jf << "    {\n";
            jf << std::format("      \"channel\": {},\n", e.channel);
            jf << std::format("      \"maskHex\": \"0x{:06X}\",\n", (1u << e.channel));
            jf << std::format("      \"group\": \"{}\",\n", jsonEscape(e.group));
            jf << std::format("      \"volumeTested\": {},\n", e.volumeTested ? "true" : "false");
            jf << std::format("      \"note\": \"{}\"\n", jsonEscape(e.note));
            jf << "    }" << (i + 1 < entries.size() ? "," : "") << "\n";
        }
        jf << "  ]\n";
        jf << "}\n";
    }

    {
        std::ofstream mf(mdPath, std::ios::binary);
        mf << "# Résultats Scan Mixeur Matériel (`cmdId=0x04`) — Stream 200 XLR\n\n";
        mf << "| Canal | Masque | Groupe | Test Volume | Effet / Nom observé |\n| --- | --- | --- | --- | --- |\n";
        for (const auto& e : entries) {
            mf << std::format("| {} | `0x{:06X}` | {} | {} | {} |\n",
                              e.channel, (1u << e.channel), e.group,
                              e.volumeTested ? "Oui (30%→100%)" : "-",
                              e.note.empty() ? "-" : e.note);
        }
    }

    std::cout << "\n[TERMINE] Resultats mixeur sauvegardes dans :\n";
    std::cout << "  - " << jsonPath.string() << "\n";
    std::cout << "  - " << mdPath.string() << "\n";
    return 0;
}

std::vector<uint8_t> buildTestGrid4x3Rgb565() {
    using namespace osc::hsm;
    std::vector<uint8_t> buf(kLcdFrameBytesRgb565, 0);

    constexpr uint16_t palette[12] = {
        packRgb565(251, 146, 60),  packRgb565(99, 102, 241),  packRgb565(56, 189, 248),  packRgb565(52, 211, 153),
        packRgb565(244, 63, 94),   packRgb565(245, 158, 11),  packRgb565(168, 85, 247),  packRgb565(20, 184, 166),
        packRgb565(34, 211, 238),  packRgb565(129, 140, 248), packRgb565(251, 191, 36),  packRgb565(74, 222, 128),
    };
    constexpr uint16_t bgColor = packRgb565(8, 10, 15);

    const uint16_t cellW = kLcdWidth / 4;
    const uint16_t cellH = kLcdHeight / 3;

    for (uint16_t y = 0; y < kLcdHeight; ++y) {
        const uint16_t row = std::min<uint16_t>(y / cellH, 2);
        const uint16_t ly  = y % cellH;
        for (uint16_t x = 0; x < kLcdWidth; ++x) {
            const uint16_t col = std::min<uint16_t>(x / cellW, 3);
            const uint16_t lx  = x % cellW;

            const bool isBorder = (lx < 4 || lx >= cellW - 4 || ly < 4 || ly >= cellH - 4);
            const uint16_t px = isBorder ? bgColor : palette[row * 4 + col];

            const size_t idx = (static_cast<size_t>(y) * kLcdWidth + x) * 2;
            buf[idx]     = static_cast<uint8_t>(px & 0xFFu);
            buf[idx + 1] = static_cast<uint8_t>((px >> 8) & 0xFFu);
        }
    }
    return buf;
}

} // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        printUsage();
        return 0;
    }

    const std::string_view mode = argv[1];

    if (mode == "--service") {
        using namespace osc::hsm;
        std::cout << "==================================================================\n";
        std::cout << "  ETAPE 1.4 : SERVICE ASYNCHRONE Hsm02DeviceService + HOT-PLUG\n";
        std::cout << "==================================================================\n";
        std::cout << "Vous pouvez debrancher/rebrancher le Stream 200 XLR : la reconnexion,\n"
                  << "les LEDs et l'ecran LCD 4x3 se resynchronisent automatiquement.\n"
                  << "Appuyez sur [Entree] pour arreter proprement le service.\n\n";

        Hsm02DeviceService svc;
        svc.setConnectionCallback([&svc](bool ok, const std::string& msg) {
            std::cout << std::format("[USB {}] {}\n", ok ? "CONNECTE" : "DECONNECTE", msg);
            if (ok) {
                svc.postFrameRgb565(buildTestGrid4x3Rgb565());
                svc.postLeds(Hsm02Led::AllMask,
                             Hsm02Led::Creator | Hsm02Led::Bottom1 | Hsm02Led::Bottom2 | Hsm02Led::Bottom3 | Hsm02Led::Bottom4,
                             0u);
            }
        });

        svc.setEventCallback([&svc](const InputEvent& ev, const Hsm02InputState& st) {
            if (ev.type == InputEvent::Type::BottomButtonGesture) {
                const char* g = (ev.gesture == BottomGesture::ShortPress) ? "COURT"
                              : (ev.gesture == BottomGesture::LongPress)  ? "LONG"
                                                                          : "DOUBLE-CLIC";
                std::cout << std::format("  [B{}] {}\n", ev.index + 1, g);
            } else if (ev.type == InputEvent::Type::EncoderRotated) {
                std::cout << std::format("  [E{}] {:+d}\n", ev.index + 1, ev.encoderDelta);
            } else if (ev.type == InputEvent::Type::EncoderClicked) {
                std::cout << std::format("  [E{}] Clic\n", ev.index + 1);
            } else if (ev.type == InputEvent::Type::VolumeChanged || ev.type == InputEvent::Type::ModeOrMuteChanged) {
                uint32_t solid = (st.isCreatorMode ? Hsm02Led::Creator : Hsm02Led::Audience)
                               | Hsm02Led::Bottom1 | Hsm02Led::Bottom2 | Hsm02Led::Bottom3 | Hsm02Led::Bottom4;
                uint32_t blink = 0u;
                if (st.isVolumeMuted) blink |= Hsm02Led::VolRing1;
                else solid |= Hsm02Led::volumeRingForLevel(st.volumeNormalized);
                svc.postLeds(Hsm02Led::AllMask, solid, blink);
                std::cout << std::format("  [SYNC] {} | Vol {:.0f}% | Mute={}\n",
                                         st.isCreatorMode ? "CREATOR" : "AUDIENCE",
                                         st.volumeNormalized * 100.0f,
                                         st.isVolumeMuted ? "ON" : "OFF");
            }
        });

        svc.start();
        std::string dummy;
        std::getline(std::cin, dummy);
        svc.stop();
        const auto s = svc.stats();
        std::cout << std::format("[ARRET] Polls={} | Frames={} (derniere={} ms) | Reconnexions={}\n",
                                 s.pollsOk, s.framesSent, s.lastFrameMs, s.reconnectCount);
        return 0;
    }

    osc::hsm::Stream200XlrWinUsb dev;
    std::string err;

    if (!dev.open(err)) {
        std::cerr << "[ERREUR] " << err << "\n";
        return 1;
    }

    const auto& info = dev.handshakeInfo();
    std::cout << std::format(
        "[OK] Hercules Stream 200 XLR ouvert via WinUSB natif\n"
        "     Proto v{}.{} | MaxTX = {} o | MaxRX = {} o\n",
        info.protocolVersionMajor, info.protocolVersionMinor,
        info.maxTxBufferSize, info.maxRxBufferSize
    );

    if (mode == "--info") {
        std::cout << "     Path: " << info.devicePath << "\n";
        return 0;
    }

    if (mode == "--wizard-buttons") {
        std::filesystem::path outDir = (argc >= 3) ? std::filesystem::path(argv[2])
                                                   : std::filesystem::path("analyse/results");
        return runButtonsWizard(dev, outDir);
    }

    if (mode == "--wizard-leds") {
        std::filesystem::path outDir = (argc >= 3) ? std::filesystem::path(argv[2])
                                                   : std::filesystem::path("analyse/results");
        return runLedsWizard(dev, outDir);
    }

    if (mode == "--test-mixer") {
        std::filesystem::path outDir = (argc >= 3) ? std::filesystem::path(argv[2])
                                                   : std::filesystem::path("analyse/results");
        return runMixerWizard(dev, outDir);
    }

    if (mode == "--live") {
        using namespace osc::hsm;
        std::cout << "Mode LIVE decode actif (Ctrl+C pour quitter) :\n"
                  << "  - 4 boutons bas : Appui court / Appui long / Double-clic\n"
                  << "  - 4 encodeurs   : Rotation (CW/CCW) + Clic simple\n"
                  << "  - Molette vol.  : Calibration 0..100 % + Synchro anneau 8 LEDs + Creator/Audience\n\n";

        Hsm02InputProcessor proc;
        std::vector<uint8_t> raw;
        uint32_t lastLedSolid = 0xFFFFFFFFu;
        uint32_t lastLedBlink = 0xFFFFFFFFu;
        bool linkOn = false, panicOn = false;

        while (true) {
            if (!dev.pollRawInput(raw, err)) {
                std::cerr << "[ERREUR live] " << err << "\n";
                return 2;
            }
            auto stOpt = decodeHsm02Input(raw);
            if (!stOpt) continue;
            const auto& st = *stOpt;

            const auto events = proc.update(st);
            for (const auto& ev : events) {
                switch (ev.type) {
                    case InputEvent::Type::BottomButtonGesture: {
                        const char* g = (ev.gesture == BottomGesture::ShortPress) ? "APPUI COURT"
                                      : (ev.gesture == BottomGesture::LongPress)  ? "APPUI LONG"
                                                                                  : "DOUBLE-CLIC";
                        std::cout << std::format("  [BOUTON BAS {}] {}\n", ev.index + 1, g);
                        break;
                    }
                    case InputEvent::Type::EncoderRotated:
                        std::cout << std::format("  [ENCODEUR {}] Rotation {:+d}\n", ev.index + 1, ev.encoderDelta);
                        break;
                    case InputEvent::Type::EncoderClicked:
                        std::cout << std::format("  [ENCODEUR {}] Clic simple\n", ev.index + 1);
                        break;
                    case InputEvent::Type::SystemButtonPressed: {
                        const char* name = "Systeme";
                        switch (ev.systemButton) {
                            case SystemButton::Panic:           name = "PANIC / MUTE ALL"; panicOn = !panicOn; break;
                            case SystemButton::Page:            name = "SWITCH PAGE";      break;
                            case SystemButton::CreatorAudience: name = "CREATOR/AUDIENCE"; break;
                            case SystemButton::Link:            name = "LINK";             linkOn = !linkOn; break;
                            case SystemButton::VolumeClick:     name = "CLIC VOLUME";      break;
                        }
                        std::cout << std::format("  [BOUTON] {}\n", name);
                        break;
                    }
                    case InputEvent::Type::VolumeChanged:
                        std::cout << std::format("  [VOLUME SORTIE] {:.0f} % (raw={:.0f})\n",
                                                 ev.volumeNormalized * 100.0f, st.volumeRaw);
                        break;
                    case InputEvent::Type::ModeOrMuteChanged:
                        std::cout << std::format("  [ETAT] Mode={} | MuteSortie={}\n",
                                                 ev.isCreatorMode ? "CREATOR" : "AUDIENCE",
                                                 ev.isVolumeMuted ? "ON" : "OFF");
                        break;
                }
            }

            // Real-time LED sync (Creator/Audience + 8-LED Volume Ring + Link/Panic + Bottom buttons)
            uint32_t ledSolid = (st.isCreatorMode ? Hsm02Led::Creator : Hsm02Led::Audience)
                              | Hsm02Led::Bottom1 | Hsm02Led::Bottom2 | Hsm02Led::Bottom3 | Hsm02Led::Bottom4;
            uint32_t ledBlink = 0u;
            if (linkOn)  ledSolid |= Hsm02Led::Link;
            if (panicOn) ledBlink |= Hsm02Led::Panic;
            if (st.isVolumeMuted) {
                ledBlink |= Hsm02Led::VolRing1;
            } else {
                ledSolid |= Hsm02Led::volumeRingForLevel(st.volumeNormalized);
            }

            if (ledSolid != lastLedSolid || ledBlink != lastLedBlink) {
                (void)dev.setLeds(Hsm02Led::AllMask, ledSolid, ledBlink, err);
                lastLedSolid = ledSolid;
                lastLedBlink = ledBlink;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    if (mode == "--poll") {
        std::cout << "Appuyez sur les boutons / tournez les encodeurs (Ctrl+C pour quitter)...\n";
        std::vector<uint8_t> prev;
        std::vector<uint8_t> curr;
        while (true) {
            if (!dev.pollRawInput(curr, err)) {
                std::cerr << "[ERREUR poll] " << err << "\n";
                return 2;
            }
            if (curr != prev) {
                printHexDiff(prev, curr);
                prev = curr;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
    }

    if (mode == "--test-dsp") {
        using namespace osc::hsm;
        std::cout << "\n==================================================================\n";
        std::cout << "  ETAPE 1.3 : TEST DU DSP MICRO XLR (cmdId=0x03 — 6 paquets)\n";
        std::cout << "==================================================================\n";
        std::cout << "Choisissez un profil a envoyer au DSP du Stream 200 XLR :\n";
        std::cout << "  [1] Profil Radio Voice (+24 dB, +48V ON, Gate -47 dB, Comp 4:1, EQ 6 bandes)\n";
        std::cout << "  [2] Profil Neutre / Flat (+18 dB, +48V ON, FX neutres)\n";
        std::cout << "  [3] Profil Neutre SANS +48V (+18 dB, +48V OFF, pour micro dynamique)\n";
        std::cout << "  [q] Quitter\n";

        while (true) {
            std::cout << "\nVotre choix (1 / 2 / 3 / q) : " << std::flush;
            std::string choice;
            std::getline(std::cin, choice);
            if (choice == "q" || choice == "Q" || choice.empty()) break;

            MicDspProfile prof = MicDspProfile::flatDefault();
            if (choice == "1") {
                prof = MicDspProfile::radioVoice();
            } else if (choice == "2") {
                prof.micGainDb = 18;
                prof.phantomPower48V = true;
            } else if (choice == "3") {
                prof.micGainDb = 18;
                prof.phantomPower48V = false;
            } else {
                std::cout << "Choix inconnu.\n";
                continue;
            }

            const auto t0 = std::chrono::steady_clock::now();
            if (!applyMicDspProfile(dev, prof, err)) {
                std::cerr << "[ERREUR DSP] " << err << "\n";
                return 6;
            }
            const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0
            ).count();
            std::cout << std::format("[OK] Profil DSP (6 bandes EQ + dynamique, Gain={} dB, +48V={}) applique en {} ms !\n",
                                     prof.micGainDb, prof.phantomPower48V ? "ON" : "OFF", ms);
        }
        return 0;
    }

    if (mode == "--run") {
        using namespace osc;
        dev.close();

        OpenStreamEngine engine;
        engine.setDebugLogging(true);
        std::cout << "\n==================================================================\n";
        std::cout << "  ETAPE 2.4 : MOTEUR UNIFIE OpenStreamEngine (Phase 2 v0.2.0)\n";
        std::cout << "==================================================================\n";
        std::cout << "  Config : " << engine.paths().configFile.string() << "\n";
        std::cout << "  [Encodeurs 1..4]      Volume reel + Clic Mute/Unmute\n";
        std::cout << "  [Boutons 1..3]        Media Prec. / Play-Pause / Media Suiv.\n";
        std::cout << "  [Bouton 4 / Page]     Navigation multi-pages\n";
        std::cout << "  [touche T]            Changer de theme LCD (sauvegarde %APPDATA%)\n";
        std::cout << "  [touche L]            Changer source Line-Out (Audience/Creator/Micro/Line-In)\n";
        std::cout << "  [touche Q]            Quitter\n\n";

        if (!engine.start(&err)) {
            std::cerr << "[ERREUR ENGINE] " << err << "\n";
            return 8;
        }

        const std::array<std::string_view, 4> lineOutCycle = {"audience", "creator", "microphone", "line_in"};
        size_t loIdx = 0;

        while (true) {
            if (_kbhit()) {
                const int ch = _getch();
                if (ch == 'q' || ch == 'Q') break;
                if (ch == 't' || ch == 'T') {
                    engine.cycleLcdTheme();
                    std::cout << "[THEME] -> " << engine.configCopy().general.lcdTheme << " (enregistre dans config.json)\n";
                } else if (ch == 'l' || ch == 'L') {
                    loIdx = (loIdx + 1) % lineOutCycle.size();
                    engine.setLineOutSource(lineOutCycle[loIdx]);
                    std::cout << "[LINE-OUT] -> " << lineOutCycle[loIdx] << " (applique en materiel + config.json)\n";
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
        }

        engine.stop();
        return 0;
    }

    if (mode == "--test-audio-tiles") {
        using namespace osc;
        using namespace osc::hsm;
        dev.close();

        std::cout << "\n==================================================================\n";
        std::cout << "  ETAPE 2.3 : VU-METRES WASAPI REELS SUR LCD 4x3 + CONTROLE AUDIO\n";
        std::cout << "==================================================================\n";
        std::cout << "  [Encodeurs 1..4]      Volume reel Windows (Micro / Chat / Game / Music)\n";
        std::cout << "  [Clic Encodeur 1..4]  Mute / Unmute reel Windows\n";
        std::cout << "  [Bouton 1 / touche T] Changer de theme LCD\n";
        std::cout << "  [touche Q]            Quitter\n\n";

        WasapiAudioEngine audio;
        if (!audio.initialize(&err)) {
            std::cerr << "[ERREUR WASAPI] " << err << "\n";
            return 7;
        }

        const auto hwInit = audio.pollHardwareMeters();
        std::cout << std::format("[WASAPI] {} endpoints Stream 200 XLR detectes.\n", hwInit.size());
        const auto appsInit = audio.pollAppSessions();
        if (!appsInit.empty()) {
            std::cout << "[WASAPI] Applications audio actives : ";
            for (size_t i = 0; i < appsInit.size(); ++i) {
                if (i > 0) std::cout << ", ";
                std::cout << appsInit[i].id;
            }
            std::cout << "\n";
        }

        TileCompositor compositor;
        auto cfg = makeDefaultConfig(); // Page 1 already has 4 vertical 1x2 VU-meters + SORTIE 2x1 + MEDIA 2x1
        size_t themeIdx = 0;
        std::array<std::string, 4> encSources = {"Microphone", "Chat", "Game", "Music"};
        std::map<std::string, float> targetVol;
        std::map<std::string, std::chrono::steady_clock::time_point> lastUserEdit;
        std::map<std::string, bool> pendingVolWrite;
        for (const auto& m : hwInit) targetVol[m.id] = m.volume;

        Hsm02DeviceService svc;
        std::mutex mtx;
        bool isCreator = true;

        svc.setEventCallback([&](const InputEvent& ev, const Hsm02InputState& st) {
            std::lock_guard lk(mtx);
            isCreator = st.isCreatorMode;
            if (ev.type == InputEvent::Type::BottomButtonGesture && ev.gesture == BottomGesture::ShortPress && ev.index == 0) {
                themeIdx = (themeIdx + 1) % kLcdThemes.size();
                std::cout << "[THEME] " << kLcdThemes[themeIdx].displayName << "\n";
            } else if (ev.type == InputEvent::Type::EncoderRotated && ev.index < 4) {
                const auto& src = encSources[static_cast<size_t>(ev.index)];
                // Fine encoder sensitivity (~1-2% per physical detent)
                float nextVol = std::clamp(targetVol[src] + static_cast<float>(ev.encoderDelta) * 0.0025f, 0.0f, 1.0f);
                targetVol[src] = nextVol;
                lastUserEdit[src] = std::chrono::steady_clock::now();
                pendingVolWrite[src] = true;
            } else if (ev.type == InputEvent::Type::EncoderClicked && ev.index < 4) {
                const auto& src = encSources[static_cast<size_t>(ev.index)];
                bool newMute = false;
                if (audio.toggleSourceMute(src, &newMute)) {
                    std::cout << std::format("[MUTE] {} -> {}\n", src, newMute ? "MUET" : "ACTIF");
                }
            }
        });

        svc.start();

        // Wait briefly for the first hardware input poll so CREATOR/AUDIENCE & volume state
        // are synced BEFORE sending the very first LCD frame.
        for (int attempt = 0; attempt < 30; ++attempt) {
            if (auto st0 = svc.lastInputState(); st0.has_value()) {
                std::lock_guard lk(mtx);
                isCreator = st0->isCreatorMode;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        std::vector<uint8_t> frame;
        while (true) {
            if (_kbhit()) {
                const int ch = _getch();
                if (ch == 'q' || ch == 'Q') break;
                if (ch == 't' || ch == 'T') {
                    std::lock_guard lk(mtx);
                    themeIdx = (themeIdx + 1) % kLcdThemes.size();
                    std::cout << "[THEME] " << kLcdThemes[themeIdx].displayName << "\n";
                }
            }

            // Flush any pending encoder volume writes cleanly outside callback lock
            std::vector<std::pair<std::string, float>> toApply;
            {
                std::lock_guard lk(mtx);
                for (auto& [src, dirtyVol] : pendingVolWrite) {
                    if (dirtyVol) {
                        toApply.emplace_back(src, targetVol[src]);
                        dirtyVol = false;
                    }
                }
            }
            for (const auto& [src, vol] : toApply) {
                (void)audio.setSourceVolume(src, vol);
            }

            LiveTileData live;
            const auto now = std::chrono::steady_clock::now();
            const auto meters = audio.pollHardwareMeters();
            size_t tIdxSnap = 0;
            {
                std::lock_guard lk(mtx);
                for (const auto& m : meters) {
                    live.audioLevels[m.id] = m.peak;
                    live.audioMuted[m.id]  = m.muted;
                    // Only sync volume back from WASAPI when user hasn't turned the encoder in the last 300 ms
                    auto itEdit = lastUserEdit.find(m.id);
                    const bool recentlyEdited = (itEdit != lastUserEdit.end()) &&
                        (std::chrono::duration_cast<std::chrono::milliseconds>(now - itEdit->second).count() < 300);
                    if (!recentlyEdited) {
                        targetVol[m.id] = m.volume;
                    }
                    live.audioVolumes[m.id] = targetVol[m.id];
                }
                live.isCreatorMode = isCreator;
                tIdxSnap = themeIdx;
            }
            live.mediaPlaying = true;
            live.mediaTitle = "WASAPI Live";
            live.mediaArtist = std::format("{} pistes", meters.size());

            if (compositor.renderPage(cfg.pages[0], kLcdThemes[tIdxSnap], live, 0, 1, frame, 100)) {
                svc.postFrameRgb565(frame);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50)); // ~20 FPS
        }

        svc.stop();
        return 0;
    }

    if (mode == "--test-tiles") {
        using namespace osc;
        using namespace osc::hsm;
        dev.close(); // Release WinUSB handle so Hsm02DeviceService owns it exclusively

        std::cout << "\n==================================================================\n";
        std::cout << "  ETAPE 2.2 : COMPOSITEUR BLEND2D 4x3 + MULTI-PAGES + 5 THEMES LCD\n";
        std::cout << "==================================================================\n";
        std::cout << "  [Bouton 1 / touche T] Changer de theme LCD (5 themes)\n";
        std::cout << "  [Bouton 4 / Page / P] Changer de page (Page 1 <-> Page 2)\n";
        std::cout << "  [Encodeurs 1..4]      Ajuster les 4 VU-metres en direct\n";
        std::cout << "  [Clic Encodeur 1..4]  Mute / Unmute la source correspondante\n";
        std::cout << "  [touche Q]            Quitter\n\n";

        TileCompositor compositor;
        auto cfg = makeDefaultConfig();

        // Enrich Page 1 with plugin-style Tiles + 4 vertical 1x2 VU-meters
        cfg.pages[0].tiles = {
            TileConfig{"t_pve",   "disp_pve",     0, 0, 1, 1, {}},
            TileConfig{"t_bus",   "disp_bus",     1, 0, 1, 1, {}},
            TileConfig{"t_media", "disp_media",   2, 0, 2, 1, {{"showArtist", "true"}}},
            TileConfig{"t_mic",   "disp_vu",      0, 1, 1, 2, {{"source", "Microphone"}, {"mode", "both"}}},
            TileConfig{"t_chat",  "disp_vu",      1, 1, 1, 2, {{"source", "Chat"}, {"mode", "both"}}},
            TileConfig{"t_game",  "disp_vu",      2, 1, 1, 2, {{"source", "Game"}, {"mode", "both"}}},
            TileConfig{"t_music", "disp_vu",      3, 1, 1, 2, {{"source", "Music"}, {"mode", "both"}}}
        };

        // Add Page 2 showcasing large 2x2 and 2x1 Tiles
        PageConfig p2;
        p2.name = "Page 2";
        p2.tiles = {
            TileConfig{"p2_mic",  "disp_vu",      0, 0, 2, 2, {{"source", "Microphone"}, {"mode", "both"}}},
            TileConfig{"p2_line", "disp_vu",      2, 0, 2, 1, {{"source", "Line-In"}, {"mode", "both"}}},
            TileConfig{"p2_opt",  "disp_vu",      2, 1, 2, 1, {{"source", "Optique"}, {"mode", "both"}}},
            TileConfig{"p2_bus",  "disp_bus",     0, 2, 2, 1, {}},
            TileConfig{"p2_kuma", "disp_kuma",    2, 2, 2, 1, {}}
        };
        cfg.pages.push_back(std::move(p2));

        LiveTileData live;
        live.audioLevels = {
            {"Microphone", 0.78f}, {"Chat", 0.65f}, {"Game", 0.55f},
            {"Music", 0.48f}, {"Line-In", 0.50f}, {"Optique", 0.70f}
        };
        live.audioVolumes = {
            {"Microphone", 0.84f}, {"Chat", 0.72f}, {"Game", 0.64f},
            {"Music", 0.52f}, {"Line-In", 0.60f}, {"Optique", 0.75f}
        };
        live.audioMuted = {};
        live.isCreatorMode = true;
        live.mediaPlaying = true;
        live.mediaTitle = "Midnight City";
        live.mediaArtist = "M83 - Spotify";
        live.customText = {
            {"t_pve",   {"CPU 24%", "RAM 18 Go"}},
            {"p2_kuma", {"12 / 12", "Homelab UP"}}
        };

        size_t themeIdx = 0;
        int pageIdx = 0;
        bool dirty = true;
        std::array<std::string, 4> encSources = {"Microphone", "Chat", "Game", "Music"};

        Hsm02DeviceService svc;
        std::mutex stateMtx;
        svc.setEventCallback([&](const InputEvent& ev, const Hsm02InputState& st) {
            std::lock_guard lk(stateMtx);
            if (live.isCreatorMode != st.isCreatorMode) {
                live.isCreatorMode = st.isCreatorMode;
                dirty = true;
            }
            if (ev.type == InputEvent::Type::BottomButtonGesture && ev.gesture == BottomGesture::ShortPress) {
                if (ev.index == 0) {
                    themeIdx = (themeIdx + 1) % kLcdThemes.size();
                    std::cout << "[THEME] " << kLcdThemes[themeIdx].displayName << "\n";
                    dirty = true;
                } else if (ev.index == 3) {
                    pageIdx = (pageIdx + 1) % static_cast<int>(cfg.pages.size());
                    std::cout << "[PAGE]  " << (pageIdx + 1) << " / " << cfg.pages.size() << "\n";
                    dirty = true;
                }
            } else if (ev.type == InputEvent::Type::SystemButtonPressed && ev.systemButton == SystemButton::Page) {
                // Physical Page button
                pageIdx = (pageIdx + 1) % static_cast<int>(cfg.pages.size());
                std::cout << "[PAGE]  " << (pageIdx + 1) << " / " << cfg.pages.size() << "\n";
                dirty = true;
            } else if (ev.type == InputEvent::Type::EncoderRotated && ev.index < 4) {
                auto& vol = live.audioVolumes[encSources[static_cast<size_t>(ev.index)]];
                vol = std::clamp(vol + static_cast<float>(ev.encoderDelta) * 0.0025f, 0.0f, 1.0f);
                dirty = true;
            } else if (ev.type == InputEvent::Type::EncoderClicked && ev.index < 4) {
                auto& m = live.audioMuted[encSources[static_cast<size_t>(ev.index)]];
                m = !m;
                dirty = true;
            }
        });

        svc.start();

        // Wait briefly for the first hardware input poll so CREATOR/AUDIENCE & volume state
        // are synced BEFORE sending the very first LCD frame.
        for (int attempt = 0; attempt < 30; ++attempt) {
            if (auto st0 = svc.lastInputState(); st0.has_value()) {
                std::lock_guard lk(stateMtx);
                live.isCreatorMode = st0->isCreatorMode;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }

        std::vector<uint8_t> frame;
        while (true) {
            if (_kbhit()) {
                const int ch = _getch();
                if (ch == 'q' || ch == 'Q') break;
                if (ch == 't' || ch == 'T') {
                    std::lock_guard lk(stateMtx);
                    themeIdx = (themeIdx + 1) % kLcdThemes.size();
                    std::cout << "[THEME] " << kLcdThemes[themeIdx].displayName << "\n";
                    dirty = true;
                } else if (ch == 'p' || ch == 'P') {
                    std::lock_guard lk(stateMtx);
                    pageIdx = (pageIdx + 1) % static_cast<int>(cfg.pages.size());
                    std::cout << "[PAGE]  " << (pageIdx + 1) << " / " << cfg.pages.size() << "\n";
                    dirty = true;
                }
            }

            bool needRender = false;
            size_t tIdxSnap = 0;
            int pIdxSnap = 0;
            LiveTileData liveSnap;
            {
                std::lock_guard lk(stateMtx);
                if (dirty) {
                    needRender = true;
                    dirty = false;
                    tIdxSnap = themeIdx;
                    pIdxSnap = pageIdx;
                    liveSnap = live;
                }
            }

            if (needRender) {
                const auto t0 = std::chrono::steady_clock::now();
                if (compositor.renderPage(cfg.pages[static_cast<size_t>(pIdxSnap)],
                                          kLcdThemes[tIdxSnap],
                                          liveSnap,
                                          pIdxSnap,
                                          static_cast<int>(cfg.pages.size()),
                                          frame,
                                          100)) {
                    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - t0
                    ).count();
                    svc.postFrameRgb565(frame);
                    std::cout << std::format("[LCD] Page {} | Theme '{}' | Blend2D {} ms\n",
                                             pIdxSnap + 1, kLcdThemes[tIdxSnap].displayName, ms);
                }
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(25));
        }

        svc.stop();
        return 0;
    }

    if (mode == "--test-lineout") {
        std::cout << "====================================================================\n";
        std::cout << "  SCAN RAPIDE MUTE LINE-OUT (Stream 200 XLR — prise jack arriere)\n";
        std::cout << "====================================================================\n";
        std::cout << "1. Lance une musique/video qui sort bien sur LINE-OUT.\n";
        std::cout << "2. Pour chaque test, appuie sur [O] si le son sur LINE-OUT est COUPE,\n";
        std::cout << "   ou [N] si tu entends toujours le son (Q pour quitter).\n\n";

        std::filesystem::path outPath = std::filesystem::path("analyse") / "results" / "lineout_scan.md";
        std::filesystem::create_directories(outPath.parent_path());
        std::ofstream log(outPath);
        log << "# Scan rapide LINE-OUT (Stream 200 XLR)\n\n";
        log << "| Test | Action | Son coupe sur LINE-OUT ? |\n";
        log << "|---|---|---|\n";

        auto askCut = [&](const std::string& label, const std::string& detail) -> int {
            std::cout << "  -> " << label << " (" << detail << ") : Son coupe ? [O/N/Q] : " << std::flush;
            flushKeyboard();
            while (true) {
                int c = _getch();
                if (c == 'q' || c == 'Q' || c == 27) { std::cout << "QUIT\n"; return -1; }
                if (c == 'o' || c == 'O' || c == 'y' || c == 'Y') {
                    std::cout << "OUI (COUPE!)\n";
                    log << "| " << label << " | " << detail << " | **OUI (COUPE)** |\n";
                    return 1;
                }
                if (c == 'n' || c == 'N' || c == ' ') {
                    std::cout << "non\n";
                    log << "| " << label << " | " << detail << " | non |\n";
                    return 0;
                }
            }
        };

        // Phase A: Test channels 15..22 with BOTH mute + 0% volume
        std::cout << "--- Phase A : Canaux mixeur 15 a 22 (Mute + Volume 0%) ---\n";
        for (uint8_t ch = 15; ch <= 22; ++ch) {
            (void)dev.setMixerChannelMute(ch, true, err);
            (void)dev.setMixerChannelVolume(ch, 0.0f, err);
            int res = askCut(std::format("Canal {}", ch), "mute=1 + vol=0%");
            (void)dev.setMixerChannelVolume(ch, 100.0f, err);
            (void)dev.setMixerChannelMute(ch, false, err);
            if (res < 0) break;
        }

        // Phase B: Test switches bits 0..7
        std::cout << "\n--- Phase B : Switches materiels (cmdId=0x04 flags=0x01) ---\n";
        struct SwTest { const char* name; uint32_t mask; uint32_t val; };
        const SwTest swTests[] = {
            {"RoutingMask=0x00",       0x78u, 0x00u},
            {"RoutingMask=0x08 (Cre)", 0x78u, 0x08u},
            {"RoutingMask=0x10 (Aud)", 0x78u, 0x10u},
            {"RoutingMask=0x20 (Mic)", 0x78u, 0x20u},
            {"RoutingMask=0x40 (Lin)", 0x78u, 0x40u},
            {"Bit0=1",                 0x01u, 0x01u},
            {"Bit1=1 (BusToggle)",     0x02u, 0x02u},
            {"Bit2=1",                 0x04u, 0x04u},
            {"Bit7=1 (AuxLink)",       0x80u, 0x80u},
        };
        for (const auto& t : swTests) {
            (void)dev.setMixerSwitches(t.mask, t.val, err);
            int res = askCut(t.name, std::format("mask=0x{:02X} val=0x{:02X}", t.mask, t.val));
            // Restore Audience routing (0x10) and clear tested bit
            (void)dev.setMixerSwitches(t.mask, (t.mask == 0x78u) ? 0x10u : 0x00u, err);
            if (res < 0) break;
        }

        log.flush();
        std::cout << "\n[OK] Resultats sauvegardes dans : " << std::filesystem::absolute(outPath).string() << "\n";
        return 0;
    }

    if (mode == "--test-lcd") {
        std::cout << "Generation et envoi de la mire 4x3 (480x272 RGB565 = 261 120 octets)...\n";
        auto frame = buildTestGrid4x3Rgb565();
        const auto t0 = std::chrono::steady_clock::now();
        if (!dev.writeFrameRgb565(frame, err)) {
            std::cerr << "[ERREUR LCD] " << err << "\n";
            return 4;
        }
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0
        ).count();
        std::cout << std::format("[OK] Trame 480x272 envoyee en {} ms !\n", ms);
        return 0;
    }

    printUsage();
    return 1;
}
