// SPDX-License-Identifier: GPL-3.0-or-later
// Core cross-layer data structures for XC2 Native-Style Voice Visualization System.
#pragma once
#include <cstdint>
#include <string>

namespace xc2::voice {

enum class VoicePriority : uint8_t {
    P0_StoryAndBanter = 0,  // Post-battle banter, field chatter, field skills (always shown)
    P1_Tactical       = 1,  // Break/Topple/Launch/Smash, Special ready, Aggro/LowHP, Heal potion
    P2_AmbientCombat  = 2,  // Praise, heal thanks, encouragement (global cooldown)
    P3_Blacklist      = 3,  // Pure art names, attack grunts (dropped immediately)
};

enum class VoiceDensity : uint8_t {
    Minimal  = 0,  // P0 only
    Balanced = 1,  // P0 + P1
    Full     = 2,  // P0 + P1 + P2 (default)
};

enum class VoiceUILang : uint8_t {
    Zh = 0,  // zh_cn / zh_tw
    En = 1,  // en
    Ja = 2,  // ja
};

enum class SemanticTag : uint8_t {
    None = 0,
    Break,
    Topple,
    Launch,
    Smash,
    SpecialReady,
    AggroWarning,
    LowHPHelp,
    HealPotion,
    Banter,
};

enum class UIVisibilityMode : uint8_t {
    Hidden      = 0,  // Menus, cutscenes, special camera, chain attack, loading
    Exploration = 1,  // Field exploration & post-battle banter -> bottom subtitle bar
    Combat      = 2,  // Active combat -> top-left tactical strip below party HP
};

// Lightweight event pushed into the thread-safe queue (safe to construct on any thread).
struct VoiceTriggerEvent {
    char     event_name[64] = {};  // Primary Wwise ASCII event name (e.g. "voice_...")
    uint32_t cue_id         = 0;   // Optional numeric fallback ID / Wwise AkPlayingID
    uint16_t speaker_id     = 0;   // Optional speaker hint (0 = resolve from DB)
    float    duration_sec   = 0.f; // 0.0f = Director estimates from text / DB
    uint64_t timestamp_ms   = 0;
};

// Read-only per-frame snapshot of live game state.
struct GameStateSnapshot {
    bool  in_combat        = false;
    bool  in_cutscene      = false;
    bool  in_menu_or_pause = false;
    bool  in_chain_attack  = false;
    bool  in_special_cam   = false;
    float hud_global_alpha = 1.0f;
    bool  affinity_gold[3]  = {false, false, false};
    bool  nav_bottom_busy   = false;  // True when 3D nav banner occupies bottom area
    bool  rex_master_driver = false;  // True when Scenario >= 7060 (Ch.7 awakening / Ch.8+ Master Driver Rex)
};

struct SpeakerInfo {
    uint16_t    id          = 0;
    std::string name;
    std::string short_glyph;         // 1-char UTF-8 monogram for procedural diamond badge
    bool        is_blade    = false;
    uint16_t    partner_id  = 0;
    uint8_t     element_id  = 0;     // 0=none, 1=fire, 2=water, 3=wind, 4=earth, 5=elec, 6=ice, 7=light, 8=dark
    uint32_t    color_rgba  = 0x38BDF8FFu;
};

struct CueEntry {
    std::string   key;
    uint16_t      speaker_id   = 0;
    VoicePriority priority     = VoicePriority::P2_AmbientCombat;
    SemanticTag   tag          = SemanticTag::None;
    float         duration_sec = 0.f;
    std::string   text_full;
    std::string   text_compact;
};

// Render-ready card consumed by VoiceRenderer.
struct ActiveVoiceCard {
    uint32_t    uid                = 0;
    uint16_t    primary_speaker_id = 0;
    uint16_t    partner_speaker_id = 0;  // Non-zero = Driver + Blade merged card
    uint8_t     element_id         = 0;
    SemanticTag semantic_tag       = SemanticTag::None;
    bool        is_gold_affinity   = false;
    uint32_t    primary_color_rgba = 0x38BDF8FFu;
    uint32_t    partner_color_rgba = 0xEF4444FFu;
    std::string primary_name;
    std::string partner_name;
    std::string primary_glyph;
    std::string partner_glyph;
    std::string text_line1;
    std::string text_line2;
    float       elapsed_sec        = 0.f;
    float       target_duration_sec = 2.0f;
    float       alpha              = 0.f;  // 0..1 eased opacity
    float       y_offset           = 0.f;  // Ease-out vertical slide offset in normalized slot units
    float       slide_from         = 0.f;
    float       slide_t            = 1.f;  // 0..1 over 0.15s
    bool        exiting            = false;
    float       exit_elapsed       = 0.f;
};

struct VoiceLogEntry {
    uint64_t    timestamp_ms = 0;
    uint16_t    speaker_id   = 0;
    uint32_t    color_rgba   = 0xFFFFFFFFu;
    SemanticTag tag          = SemanticTag::None;
    std::string speaker_name;
    std::string text;
};

inline uint32_t with_alpha(uint32_t rgba, float alpha_mul) {
    if (alpha_mul <= 0.f) return rgba & 0xFFFFFF00u;
    if (alpha_mul >= 1.f) return rgba;
    const uint32_t a = static_cast<uint32_t>(static_cast<float>(rgba & 0xFFu) * alpha_mul + 0.5f);
    return (rgba & 0xFFFFFF00u) | (a > 255u ? 255u : a);
}

inline size_t count_utf8_codepoints(const std::string& s) {
    size_t n = 0;
    for (unsigned char c : s) {
        if ((c & 0xC0u) != 0x80u) ++n;
    }
    return n;
}

// Decode the codepoint starting at i and return how many bytes it took (1..4).
inline size_t utf8_decode(const std::string& s, size_t i, uint32_t& cp) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if ((c & 0xE0u) == 0xC0u && i + 1 < s.size()) {
        cp = (static_cast<uint32_t>(c & 0x1Fu) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3Fu);
        return 2;
    }
    if ((c & 0xF0u) == 0xE0u && i + 2 < s.size()) {
        cp = (static_cast<uint32_t>(c & 0x0Fu) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 6)
           | (static_cast<unsigned char>(s[i + 2]) & 0x3Fu);
        return 3;
    }
    if ((c & 0xF8u) == 0xF0u && i + 3 < s.size()) {
        cp = (static_cast<uint32_t>(c & 0x07u) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3Fu) << 12)
           | ((static_cast<unsigned char>(s[i + 2]) & 0x3Fu) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3Fu);
        return 4;
    }
    cp = c;
    return 1;
}

// A subtitle pack may be any <code>.json, so the width class has to come from the text and not from
// the configured language: a CJK ideograph, a kana or a Hangul syllable occupies two half-width
// units, everything else one. Capping at 56 units is therefore 28 ideographs or 56 Latin letters,
// which is exactly what the two hard-coded language branches used to produce - but it now also does
// the right thing for French, German, Spanish, Italian, Korean and any pack a player writes.
inline bool is_wide_codepoint(uint32_t cp) {
    return (cp >= 0x1100u && cp <= 0x115Fu)      // Hangul Jamo
        || (cp >= 0x2E80u && cp <= 0x303Eu)      // CJK radicals, Kangxi, CJK symbols and punctuation
        || (cp >= 0x3041u && cp <= 0x33FFu)      // Hiragana, Katakana, Bopomofo, Hangul compat Jamo, CJK compat
        || (cp >= 0x3400u && cp <= 0x4DBFu)      // CJK Ext A
        || (cp >= 0x4E00u && cp <= 0x9FFFu)      // CJK Unified Ideographs
        || (cp >= 0xA000u && cp <= 0xA4CFu)      // Yi
        || (cp >= 0xAC00u && cp <= 0xD7A3u)      // Hangul syllables
        || (cp >= 0xF900u && cp <= 0xFAFFu)      // CJK compatibility ideographs
        || (cp >= 0xFE30u && cp <= 0xFE4Fu)      // CJK compatibility forms
        || (cp >= 0xFF00u && cp <= 0xFF60u)      // Fullwidth forms
        || (cp >= 0xFFE0u && cp <= 0xFFE6u)      // Fullwidth signs
        || (cp >= 0x20000u && cp <= 0x3FFFDau);  // CJK Ext B and beyond
}

// Right-to-left scripts. A pack may store its text in visual order (the Arabic pack does: the first
// codepoint is the leftmost glyph, so the sentence ENDS at the head of the string), which changes both
// where a truncation belongs and how the line should be aligned.
inline bool is_rtl_codepoint(uint32_t cp) {
    return (cp >= 0x0590u && cp <= 0x05FFu)      // Hebrew
        || (cp >= 0x0600u && cp <= 0x06FFu)      // Arabic
        || (cp >= 0x0700u && cp <= 0x074Fu)      // Syriac
        || (cp >= 0x0750u && cp <= 0x077Fu)      // Arabic Supplement
        || (cp >= 0x0780u && cp <= 0x07BFu)      // Thaana
        || (cp >= 0x08A0u && cp <= 0x08FFu)      // Arabic Extended-A
        || (cp >= 0xFB1Du && cp <= 0xFDFFu)      // Hebrew / Arabic presentation forms A
        || (cp >= 0xFE70u && cp <= 0xFEFFu);     // Arabic presentation forms B
}

// Strong left-to-right letters: enough to stop the direction probe.
inline bool is_strong_ltr_codepoint(uint32_t cp) {
    return (cp >= 0x41u && cp <= 0x5Au)       // A-Z
        || (cp >= 0x61u && cp <= 0x7Au)       // a-z
        || (cp >= 0x00C0u && cp <= 0x02AFu)   // Latin supplement .. IPA
        || (cp >= 0x0370u && cp <= 0x058Fu)   // Greek, Cyrillic, Armenian
        || (cp >= 0x0900u && cp <= 0x1FFFu)   // Indic .. Greek Extended
        || (cp >= 0x2E80u && cp <= 0x9FFFu)   // CJK radicals .. ideographs
        || (cp >= 0xAC00u && cp <= 0xD7A3u)   // Hangul syllables
        || (cp >= 0xF900u && cp <= 0xFAFFu)   // CJK compatibility ideographs
        || (cp >= 0xFF21u && cp <= 0xFF5Au);  // Fullwidth Latin
}

// The paragraph direction is the direction of its first STRONG codepoint. Punctuation, digits and
// whitespace carry no direction and have to be skipped: a right-to-left line stored in visual order
// usually BEGINS with its sentence-final punctuation ("." or "!"), and reading the first codepoint
// literally classified exactly those lines as left-to-right.
inline bool is_rtl_text(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += utf8_decode(s, i, cp);
        if (is_rtl_codepoint(cp)) return true;
        if (is_strong_ltr_codepoint(cp)) return false;
    }
    return false;
}

inline size_t text_width_units(const std::string& s) {
    size_t units = 0;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += utf8_decode(s, i, cp);
        units += is_wide_codepoint(cp) ? 2u : 1u;
    }
    return units;
}

// Reading time: 0.16 s per wide codepoint, 0.075 s per narrow one. Those are the numbers the En and
// non-En branches used, now selected per codepoint instead of per language code.
inline float estimate_read_seconds(const std::string& s) {
    float sec = 0.f;
    for (size_t i = 0; i < s.size();) {
        uint32_t cp = 0;
        i += utf8_decode(s, i, cp);
        sec += is_wide_codepoint(cp) ? 0.16f : 0.075f;
    }
    return sec;
}

}  // namespace xc2::voice
