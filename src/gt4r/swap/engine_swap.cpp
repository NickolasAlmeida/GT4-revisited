#include "gt4r/swap/engine_swap.h"

#include "base/config.h"
#include "base/file.h"
#include "base/log.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace gt4r::swap {

namespace fs = std::filesystem;

namespace {

std::string sanitize_slug(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    bool prev_us = false;
    for (unsigned char ch : in) {
        if (ch >= 'A' && ch <= 'Z') {
            out.push_back(char(ch - 'A' + 'a'));
            prev_us = false;
        } else if ((ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9')) {
            out.push_back(char(ch));
            prev_us = false;
        } else if (!prev_us && !out.empty()) {
            out.push_back('_');
            prev_us = true;
        }
    }
    while (!out.empty() && out.back() == '_') out.pop_back();
    return out;
}

std::string fmt_float(float v, int decimals = 2) {
    char buf[48];
    if (decimals <= 0) std::snprintf(buf, sizeof(buf), "%.0f", double(v));
    else if (decimals == 1) std::snprintf(buf, sizeof(buf), "%.1f", double(v));
    else if (decimals == 2) std::snprintf(buf, sizeof(buf), "%.2f", double(v));
    else std::snprintf(buf, sizeof(buf), "%.3f", double(v));
    return buf;
}

std::string fmt_gears(const std::vector<float>& gears) {
    std::string s;
    for (size_t i = 0; i < gears.size(); ++i) {
        if (i > 0) s += ' ';
        s += fmt_float(gears[i], 3);
    }
    return s;
}

std::string fmt_curve(const std::vector<std::pair<float, float>>& curve) {
    std::string s;
    for (size_t i = 0; i < curve.size(); ++i) {
        if (i > 0) s += ' ';
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.0f:%.0f", double(curve[i].first), double(curve[i].second));
        s += buf;
    }
    return s;
}

std::optional<std::array<u8, 3>> parse_hex_rgb(std::string_view v) {
    std::string hex(gt3r::trim(v));
    if (!hex.empty() && hex[0] == '#') hex.erase(0, 1);
    if (hex.size() != 6) return std::nullopt;
    char* end = nullptr;
    const unsigned long rgb = std::strtoul(hex.c_str(), &end, 16);
    if (!end || *end != '\0') return std::nullopt;
    return std::array<u8, 3>{u8((rgb >> 16) & 0xFFu), u8((rgb >> 8) & 0xFFu), u8(rgb & 0xFFu)};
}

std::optional<EngineLayout> parse_layout_kind(std::string_view v) {
    const std::string l = gt3r::to_lower(gt3r::trim(v));
    if (l == "i4_turbo" || l == "inline4_turbo" || l == "inline4turbo") return EngineLayout::Inline4Turbo;
    if (l == "i4_na" || l == "inline4_na" || l == "inline4na") return EngineLayout::Inline4NA;
    if (l == "i5_turbo" || l == "inline5_turbo" || l == "inline5turbo") return EngineLayout::Inline5Turbo;
    if (l == "i6_tt" || l == "i6_twinturbo" || l == "inline6_twinturbo" || l == "inline6twinturbo") return EngineLayout::Inline6TwinTurbo;
    if (l == "v8") return EngineLayout::V8;
    if (l == "boxer4_turbo" || l == "f4_turbo" || l == "boxer4turbo") return EngineLayout::Boxer4Turbo;
    return std::nullopt;
}

bool is_model_file_key(std::string_view k) {
    return k == "file" || k == "menu" || k == "race" || k == "day" || k == "eve" || k == "night" ||
           k == "tire" || k == "tire_blur" || k == "tire_front" || k == "tire_rear" ||
           k == "tire_blur_front" || k == "tire_blur_rear";
}

std::string swap_mod_dir(const std::string& data_dir) {
    std::string base = data_dir;
    if (!base.empty() && base.back() != '/' && base.back() != '\\') base.push_back('/');
    return base + "mods/engine_swaps";
}

bool write_utf8_file(const fs::path& path, const std::string& content, std::string* error) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    if (ec) {
        if (error) *error = "Could not create folder: " + ec.message();
        return false;
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        if (error) *error = "Could not write file: " + path.string();
        return false;
    }
    out.write(content.data(), std::streamsize(content.size()));
    if (!out.good()) {
        if (error) *error = "Failed writing file: " + path.string();
        return false;
    }
    return true;
}

std::string read_text_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return {};
    std::ostringstream ss;
    ss << in.rdbuf();
    std::string s = ss.str();
    // Strip UTF-8 BOM if present on a third-party mod car .ini.
    if (s.size() >= 3 && u8(s[0]) == 0xEF && u8(s[1]) == 0xBB && u8(s[2]) == 0xBF) s.erase(0, 3);
    return s;
}

const std::vector<float>& six_speed_close_gears() {
    static const std::vector<float> kGears{3.266f, 2.130f, 1.517f, 1.147f, 0.921f, 0.738f};
    return kGears;
}

std::string layout_sound_slug(EngineLayout layout) {
    switch (layout) {
    case EngineLayout::Inline4Turbo: return "i4_turbo";
    case EngineLayout::Inline4NA: return "i4_na";
    case EngineLayout::Inline5Turbo: return "i5_turbo";
    case EngineLayout::Inline6TwinTurbo: return "i6_tt";
    case EngineLayout::V8: return "v8";
    case EngineLayout::Boxer4Turbo: return "boxer4_turbo";
    }
    return "i4_turbo";
}

} // namespace

EngineSoundPaths resolve_engine_sounds(const std::string& data_dir, const EngineSpec& engine) {
    EngineSoundPaths sp;
    if (data_dir.empty()) return sp;
    const fs::path mod_root = fs::path(swap_mod_dir(data_dir));
    const fs::path sounds_dir = mod_root / "sounds";
    std::error_code ec;
    if (!fs::exists(sounds_dir, ec) || !fs::is_directory(sounds_dir, ec)) return sp;

    auto pick = [&](const std::vector<std::string>& candidates, std::string& rel_out, std::string& abs_out) {
        for (const std::string& name : candidates) {
            const fs::path p = sounds_dir / name;
            if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
                rel_out = "sounds/" + name;
                abs_out = p.string();
                return;
            }
        }
    };

    const std::string slug = layout_sound_slug(engine.layout);
    pick({engine.id + "_engine.engn", slug + "_engine.engn"}, sp.engine_rel, sp.engine_abs);
    pick({engine.id + "_exhaust.engn", slug + "_exhaust.engn"}, sp.exhaust_rel, sp.exhaust_abs);

    if (engine.aspiration == "turbo") {
        pick({engine.id + "_turbo.wav", slug + "_turbo.wav", "turbo_spool.wav"}, sp.turbo_rel, sp.turbo_abs);
        pick({engine.id + "_bov.wav", slug + "_bov.wav", "bov_flutter.wav"}, sp.blow_off_rel, sp.blow_off_abs);
    }
    if (engine.id == "p60b40") {
        pick({"p60b40_whine.wav", "gear_whine.wav"}, sp.gear_whine_rel, sp.gear_whine_abs);
    }
    pick({engine.id + "_backfire.wav", "backfire_crack.wav"}, sp.backfire_rel, sp.backfire_abs);
    pick({engine.id + "_backfire2.wav", "backfire_pop.wav"}, sp.backfire2_rel, sp.backfire2_abs);
    return sp;
}

const char* layout_label(EngineLayout layout) {
    switch (layout) {
    case EngineLayout::Inline4Turbo: return "Inline-4 Turbo";
    case EngineLayout::Inline4NA: return "Inline-4 NA";
    case EngineLayout::Inline5Turbo: return "Inline-5 Turbo";
    case EngineLayout::Inline6TwinTurbo: return "Inline-6 Twin-Turbo";
    case EngineLayout::V8: return "90-deg V8";
    case EngineLayout::Boxer4Turbo: return "Boxer-4 Turbo";
    }
    return "Engine";
}

const char* drive_choice_label(DriveChoice d) {
    switch (d) {
    case DriveChoice::Original: return "Original";
    case DriveChoice::FR: return "FR (Rear-Wheel)";
    case DriveChoice::FF: return "FF (Front-Wheel)";
    case DriveChoice::AWD: return "AWD (All-Wheel)";
    }
    return "Original";
}

const char* gearbox_choice_label(GearboxChoice g) {
    switch (g) {
    case GearboxChoice::EngineDefault: return "Engine Match";
    case GearboxChoice::Original: return "Keep Original";
    case GearboxChoice::SixSpeedClose: return "6-Speed Close";
    }
    return "Engine Match";
}

float estimate_curve_peak_hp(const EngineSpec& e) {
    float best = 0.0f;
    for (const auto& [rpm, nm] : e.curve) {
        const float hp = (rpm * nm) / 7127.0f;
        if (hp > best) best = hp;
    }
    return best > 0.0f ? best : e.power_hp;
}

std::string make_swap_label(std::string_view base_label, std::string_view engine_id) {
    std::string base = sanitize_slug(base_label);
    std::string eng = sanitize_slug(engine_id);
    if (base.empty()) base = "car";
    if (eng.empty()) eng = "eng";
    // Strip leading "sw_" so swapping an already-swapped car stays concise.
    if (base.rfind("sw_", 0) == 0 && base.size() > 3) base.erase(0, 3);
    if (eng.size() > 14) eng.resize(14);
    while (!eng.empty() && eng.back() == '_') eng.pop_back();
    const size_t max_base = 40 - 3 - 1 - eng.size(); // "sw_" + base + "_" + eng <= 40
    if (base.size() > max_base) {
        // Keep a short deterministic hash suffix when truncating so labels never collide.
        u32 h = 2166136261u;
        for (unsigned char c : base_label) h = (h ^ c) * 16777619u;
        char suf[6];
        std::snprintf(suf, sizeof(suf), "_%04x", unsigned(h & 0xFFFFu));
        const size_t keep = max_base > 5 ? max_base - 5 : 1;
        base = base.substr(0, keep);
        while (!base.empty() && base.back() == '_') base.pop_back();
        base += suf;
    }
    std::string label = "sw_" + base + "_" + eng;
    if (label.size() > 40) label.resize(40);
    while (!label.empty() && label.back() == '_') label.pop_back();
    return label;
}

std::vector<EngineSpec> builtin_engines() {
    std::vector<EngineSpec> list;
    list.reserve(12);

    // 1. Honda K20A 2.0 16v Turbo (9,000 RPM)
    list.push_back({
        "k20t", "Honda K20A 2.0 16v Turbo", "K20 Turbo", "Civic Type R (Forged Turbo)",
        "High-revving DOHC i-VTEC 4-cylinder with forged internals and GTX3071R turbocharger. Screams to 9,000 RPM.",
        EngineLayout::Inline4Turbo, "Inline-4 DOHC 16v", "1998 cc", "turbo",
        380.0f, 385.0f, 9000.0f, 1000.0f, 1.25f, 4400.0f, 61087, +18, 28000,
        {{1000, 125}, {2000, 165}, {3000, 235}, {4000, 325}, {5000, 375},
         {6000, 385}, {7000, 378}, {8000, 342}, {8500, 318}, {9000, 285}},
        {3.266f, 2.130f, 1.517f, 1.147f, 0.921f, 0.738f}, 4.10f, 3.583f,
        {210, 28, 32}, {225, 228, 235}, false
    });

    // 2. VW AP 2.0 8v Forjado Turbo (Brazil street icon)
    list.push_back({
        "ap20t", "VW AP 2.0 8v Forjado Turbo", "AP 2.0 Turbo", "VW Gol / Santana (Street Drag)",
        "Classic Brazilian AP 2.0 forged block, billet rods, FuelTech EFI and .50/63 turbo at 1.6 bar. Brutal mid-range punch.",
        EngineLayout::Inline4Turbo, "Inline-4 SOHC 8v", "1984 cc", "turbo",
        340.0f, 410.0f, 7500.0f, 1050.0f, 1.60f, 3800.0f, 61087, +12, 19500,
        {{1000, 135}, {2000, 190}, {3000, 285}, {3800, 385}, {4500, 410},
         {5500, 402}, {6200, 375}, {6800, 342}, {7500, 295}},
        {3.455f, 2.118f, 1.444f, 1.129f, 0.894f}, 3.89f, 3.167f,
        {192, 196, 204}, {215, 36, 36}, false
    });

    // 3. GM C20LET 2.0 16v Turbo (Calibra / Kadett / Chevette swap icon)
    list.push_back({
        "c20let", "GM C20LET 2.0 16v Turbo", "C20LET Turbo", "Opel Calibra / GM Family II",
        "Coscast 16v head with KKK K16 turbocharger and Phase 3 calibration. Legendary swap for Chevettes, Kadetts and Corsas.",
        EngineLayout::Inline4Turbo, "Inline-4 DOHC 16v", "1998 cc", "turbo",
        310.0f, 390.0f, 7400.0f, 950.0f, 1.30f, 3400.0f, 61087, +15, 21000,
        {{1000, 130}, {2000, 205}, {3000, 325}, {3800, 390}, {4800, 386},
         {5800, 362}, {6500, 330}, {7400, 278}},
        {3.571f, 2.158f, 1.478f, 1.129f, 0.886f, 0.744f}, 3.72f, 3.310f,
        {188, 32, 36}, {205, 210, 218}, false
    });

    // 4. Fiat Fivetech 2.0 20v Turbo (Marea Turbo)
    list.push_back({
        "fivetech", "Fiat Fivetech 2.0 20v Turbo", "Fivetech 5cc", "Fiat Marea Turbo / Coupe 20vT",
        "Unmistakable 5-cylinder Italian soundtrack with upgraded Garrett GT28RS turbo and front-mount intercooler.",
        EngineLayout::Inline5Turbo, "Inline-5 DOHC 20v", "1998 cc", "turbo",
        325.0f, 405.0f, 7500.0f, 950.0f, 1.40f, 3500.0f, 22505, +28, 24000,
        {{1000, 135}, {2000, 200}, {3000, 315}, {4000, 405}, {5000, 398},
         {6000, 372}, {6800, 335}, {7500, 288}},
        {3.545f, 2.238f, 1.520f, 1.156f, 0.919f}, 3.76f, 3.455f,
        {58, 62, 68}, {205, 36, 36}, false
    });

    // 5. Audi 2.2 20v 5cc Turbo (RS2 / Porsche-tuned)
    list.push_back({
        "audi5t", "Audi 2.2 20v 5cc Turbo (RS2)", "Audi 5cc Turbo", "Audi RS2 Avant / Sport Quattro",
        "Group-B heritage inline-5 developed with Porsche. Huge top-end pull and intoxicating five-cylinder warble.",
        EngineLayout::Inline5Turbo, "Inline-5 DOHC 20v", "2226 cc", "turbo",
        420.0f, 510.0f, 7800.0f, 950.0f, 1.70f, 3800.0f, 22505, +35, 36000,
        {{1000, 160}, {2000, 235}, {3000, 360}, {4000, 495}, {5000, 510},
         {6000, 488}, {7000, 430}, {7800, 365}},
        {3.500f, 1.889f, 1.320f, 1.034f, 0.857f, 0.711f}, 4.11f, 3.455f,
        {198, 202, 210}, {210, 32, 36}, false
    });

    // 6. Toyota 2JZ-GTE 3.0 Biturbo
    list.push_back({
        "2jzgte", "Toyota 2JZ-GTE 3.0 Biturbo", "2JZ-GTE", "Toyota Supra RZ (JZA80)",
        "Iron-block 3.0L twin-turbo legend built for relentless boost. Massive 560 HP street/track tune with Getrag V160 6-speed.",
        EngineLayout::Inline6TwinTurbo, "Inline-6 DOHC 24v", "2997 cc", "turbo",
        560.0f, 660.0f, 8000.0f, 900.0f, 1.60f, 4000.0f, 10028, +75, 52000,
        {{1000, 220}, {2000, 320}, {3000, 470}, {4000, 625}, {5000, 660},
         {6000, 640}, {7000, 570}, {7600, 518}, {8000, 472}},
        {3.827f, 2.360f, 1.685f, 1.312f, 1.000f, 0.793f}, 3.27f, 3.280f,
        {42, 46, 52}, {222, 226, 234}, false
    });

    // 7. Nissan RB26DETT 2.6 Biturbo
    list.push_back({
        "rb26dett", "Nissan RB26DETT 2.6 Biturbo", "RB26DETT", "Skyline GT-R R34 N1 Spec",
        "Individual throttle bodies, twin ball-bearing turbos and 8,800 RPM redline. Pure Japanese Group-A engineering.",
        EngineLayout::Inline6TwinTurbo, "Inline-6 DOHC 24v", "2568 cc", "turbo",
        520.0f, 590.0f, 8800.0f, 950.0f, 1.50f, 4200.0f, 21609, +70, 50000,
        {{1000, 185}, {2000, 265}, {3000, 390}, {4000, 535}, {5000, 585},
         {6000, 590}, {7000, 550}, {8000, 475}, {8800, 405}},
        {3.827f, 2.360f, 1.685f, 1.312f, 1.000f, 0.793f}, 3.55f, 3.280f,
        {86, 92, 102}, {212, 174, 62}, false
    });

    // 8. Omega Lotus 3.6 24v Biturbo (C36GET)
    list.push_back({
        "omega36t", "Omega Lotus 3.6 24v Biturbo", "Omega Lotus", "Lotus Carlton / Omega 3.6TT",
        "Twin Garrett T25 turbocharged 3.6L straight-six built by Lotus. Effortless autobahn torque from 2,500 RPM.",
        EngineLayout::Inline6TwinTurbo, "Inline-6 DOHC 24v", "3615 cc", "turbo",
        435.0f, 590.0f, 7000.0f, 850.0f, 1.15f, 3200.0f, 44807, +82, 44000,
        {{1000, 240}, {2000, 385}, {3000, 530}, {4000, 590}, {5000, 575},
         {5800, 530}, {6500, 465}, {7000, 410}},
        {2.680f, 1.800f, 1.290f, 1.000f, 0.750f, 0.500f}, 3.45f, 2.500f,
        {32, 92, 64}, {218, 222, 228}, false
    });

    // 9. BMW P60B40 4.0 V8 (M3 GTR)
    list.push_back({
        "p60b40", "BMW P60B40 4.0 V8 (M3 GTR)", "P60B40 V8", "BMW M3 GTR ALMS Race Car",
        "Dry-sump flat-plane race V8 with carbon airbox and razor-sharp throttle response up to 8,500 RPM.",
        EngineLayout::V8, "V8 DOHC 32v", "3997 cc", "na",
        493.0f, 500.0f, 8500.0f, 1100.0f, 0.0f, 0.0f, 60126, +58, 65000,
        {{1000, 225}, {2000, 305}, {3000, 375}, {4000, 435}, {5000, 478},
         {6000, 500}, {7000, 492}, {7800, 458}, {8500, 410}},
        {3.210f, 2.180f, 1.620f, 1.270f, 1.040f, 0.860f}, 3.62f, 3.100f,
        {48, 52, 58}, {40, 120, 215}, false
    });

    // 10. Chevy LS3 6.2 V8
    list.push_back({
        "ls3", "Chevy LS3 6.2 V8", "LS3 6.2 V8", "Chevrolet Corvette / Camaro SS",
        "Compact all-aluminum pushrod V8. Fits almost any engine bay and delivers instant naturally-aspirated thunder.",
        EngineLayout::V8, "V8 OHV 16v", "6162 cc", "na",
        480.0f, 610.0f, 6800.0f, 800.0f, 0.0f, 0.0f, 49, +68, 42000,
        {{1000, 330}, {2000, 465}, {3000, 555}, {4000, 600}, {4800, 610},
         {5600, 585}, {6200, 545}, {6800, 488}},
        {2.660f, 1.780f, 1.300f, 1.000f, 0.740f, 0.500f}, 3.42f, 2.900f,
        {178, 182, 190}, {210, 34, 34}, false
    });

    // 11. Subaru EJ20 Boxer Turbo (STi Spec C)
    list.push_back({
        "ej20t", "Subaru EJ20 Boxer Turbo (STi)", "EJ20 Boxer", "Impreza WRX STi Spec C",
        "Low center-of-gravity flat-four turbo with unequal-length rumble and twin-scroll punch to 8,200 RPM.",
        EngineLayout::Boxer4Turbo, "Flat-4 DOHC 16v", "1994 cc", "turbo",
        355.0f, 460.0f, 8200.0f, 950.0f, 1.50f, 3600.0f, 48512, +22, 31000,
        {{1000, 140}, {2000, 215}, {3000, 355}, {4000, 455}, {5000, 460},
         {6000, 425}, {7000, 365}, {8200, 295}},
        {3.636f, 2.375f, 1.761f, 1.346f, 0.971f, 0.756f}, 3.90f, 3.545f,
        {205, 42, 74}, {216, 220, 228}, false
    });

    // 12. Honda K20A i-VTEC Aspirado (9,200 RPM NA)
    list.push_back({
        "k20na", "Honda K20A i-VTEC Aspirado", "K20A NA", "Civic Type R / Spoon Spec",
        "Pure naturally-aspirated 9,200 RPM screamer with ITBs and aggressive VTEC crossover at 5,800 RPM. Featherweight.",
        EngineLayout::Inline4NA, "Inline-4 DOHC 16v", "1998 cc", "na",
        255.0f, 232.0f, 9200.0f, 1000.0f, 0.0f, 0.0f, 47405, -8, 22000,
        {{1000, 118}, {2000, 148}, {3000, 172}, {4000, 192}, {5000, 208},
         {6000, 230}, {7000, 232}, {8000, 222}, {8600, 210}, {9200, 192}},
        {3.266f, 2.130f, 1.517f, 1.147f, 0.921f, 0.738f}, 4.76f, 3.583f,
        {215, 28, 32}, {226, 228, 232}, false
    });

    return list;
}

std::optional<EngineSpec> parse_engine_ini(std::string_view text, std::string_view fallback_id, std::string* error) {
    const gt3r::IniDocument ini = gt3r::IniDocument::parse(text);
    EngineSpec e;
    e.id = sanitize_slug(fallback_id);
    e.aspiration = "turbo";
    e.custom = true;

    auto fail = [&](const std::string& msg) -> std::optional<EngineSpec> {
        if (error) *error = msg;
        return std::nullopt;
    };

    for (const auto& sec : ini.sections()) {
        const std::string sn = gt3r::to_lower(sec.name);
        if (sn != "engine" && sn != "powertrain" && sn != "drivetrain") continue;
        for (const auto& [k_raw, v_raw] : sec.entries) {
            const std::string k = gt3r::to_lower(k_raw);
            const std::string v = db::value_text(v_raw);
            if (k == "id") e.id = sanitize_slug(v);
            else if (k == "name") e.name = v;
            else if (k == "short_name") e.short_name = v;
            else if (k == "origin") e.origin = v;
            else if (k == "description") e.description = v;
            else if (k == "model_layout") {
                if (auto l = parse_layout_kind(v)) e.layout = *l;
            } else if (k == "layout") e.layout_text = v;
            else if (k == "displacement") e.displacement_text = v;
            else if (k == "aspiration") e.aspiration = gt3r::to_lower(v);
            else if (k == "power_hp") e.power_hp = std::strtof(v.c_str(), nullptr);
            else if (k == "torque_nm") e.torque_nm = std::strtof(v.c_str(), nullptr);
            else if (k == "max_rpm") e.max_rpm = std::strtof(v.c_str(), nullptr);
            else if (k == "idle_rpm") e.idle_rpm = std::strtof(v.c_str(), nullptr);
            else if (k == "boost_bar") e.boost_bar = std::strtof(v.c_str(), nullptr);
            else if (k == "boost_rpm") e.boost_rpm = std::strtof(v.c_str(), nullptr);
            else if (k == "sound_id") e.sound_id = u16(std::clamp(std::atoi(v.c_str()), 0, 65535));
            else if (k == "weight_delta_kg") e.weight_delta_kg = std::clamp(std::atoi(v.c_str()), -300, 600);
            else if (k == "price") e.price_cr = u32(std::max(0L, std::atol(v.c_str())));
            else if (k == "final_drive") e.final_drive = std::strtof(v.c_str(), nullptr);
            else if (k == "reverse") e.reverse = std::strtof(v.c_str(), nullptr);
            else if (k == "cover_color") {
                if (auto rgb = parse_hex_rgb(v)) e.cover_color = *rgb;
            } else if (k == "accent_color") {
                if (auto rgb = parse_hex_rgb(v)) e.accent_color = *rgb;
            } else if (k == "gears") {
                e.gears.clear();
                std::istringstream iss(v);
                std::string tok;
                while (iss >> tok) {
                    const float g = std::strtof(tok.c_str(), nullptr);
                    if (g > 0.1f && g < 30.0f) e.gears.push_back(g);
                }
            } else if (k == "curve") {
                e.curve.clear();
                std::istringstream iss(v);
                std::string tok;
                while (iss >> tok) {
                    const size_t colon = tok.find(':');
                    if (colon == std::string::npos) continue;
                    const float rpm = std::strtof(tok.substr(0, colon).c_str(), nullptr);
                    const float nm = std::strtof(tok.substr(colon + 1).c_str(), nullptr);
                    if (rpm >= 0.0f && nm > 0.0f && e.curve.size() < 24) e.curve.push_back({rpm, nm});
                }
            }
        }
    }

    if (e.id.empty()) return fail("Engine needs an id");
    if (e.name.empty()) return fail("Engine needs a name");
    if (e.short_name.empty()) e.short_name = e.name.size() > 16 ? e.name.substr(0, 16) : e.name;
    if (e.curve.size() < 2) return fail("Engine needs a [powertrain] curve with at least 2 rpm:Nm points");
    std::sort(e.curve.begin(), e.curve.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (e.power_hp <= 0.0f) e.power_hp = estimate_curve_peak_hp(e);
    if (e.torque_nm <= 0.0f) {
        for (const auto& [r, t] : e.curve) e.torque_nm = std::max(e.torque_nm, t);
    }
    if (e.max_rpm <= 1000.0f) e.max_rpm = e.curve.back().first;
    if (e.layout_text.empty()) e.layout_text = layout_label(e.layout);
    if (e.gears.empty()) e.gears = six_speed_close_gears();
    return e;
}

std::vector<EngineSpec> load_engine_catalog(const std::string& data_dir) {
    std::vector<EngineSpec> out = builtin_engines();
    if (data_dir.empty()) return out;
    fs::path dir = fs::path(data_dir) / "engines";
    std::error_code ec;
    if (!fs::exists(dir, ec) || !fs::is_directory(dir, ec)) return out;

    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (gt3r::to_lower(entry.path().extension().string()) == ".ini") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());

    for (const fs::path& p : files) {
        const std::string text = read_text_file(p);
        if (text.empty()) continue;
        std::string err;
        auto parsed = parse_engine_ini(text, p.stem().string(), &err);
        if (!parsed) {
            LOG_WARN("Engine Swap: skipping %s: %s", p.string().c_str(), err.c_str());
            continue;
        }
        auto it = std::find_if(out.begin(), out.end(), [&](const EngineSpec& ex) { return ex.id == parsed->id; });
        if (it != out.end()) *it = std::move(*parsed);
        else out.push_back(std::move(*parsed));
    }
    return out;
}

std::string format_swap_ini(const SwapRequest& req, const db::ModCarDef* base_mod,
                            std::string_view original_mod_ini,
                            const std::map<std::string, std::string>& remapped_assets,
                            const EngineSoundPaths* sounds) {
    const std::string label = make_swap_label(req.base_label, req.engine.id);
    const std::string base_name = req.base_name.empty() ? req.base_label : req.base_name;
    const std::string full_name = base_name + " (" + req.engine.short_name + ")";
    const std::string donor = (base_mod && !base_mod->donor.empty()) ? base_mod->donor : req.base_label;
    const std::string maker = (base_mod && !base_mod->maker.empty()) ? base_mod->maker : req.base_maker;

    const float peak_hp = std::max(req.engine.power_hp, estimate_curve_peak_hp(req.engine));
    const u32 swap_price = std::max<u32>(req.engine.price_cr, 15000u) +
                           (base_mod && base_mod->price ? *base_mod->price : 12000u);

    std::ostringstream out;
    out << "; Generated by GT4 Revisited In-Game Engine Swap Workshop\n";
    out << "; Base: " << req.base_label << " | Engine: " << req.engine.name << "\n\n";

    // [car]
    out << "[car]\n";
    out << "label = " << label << "\n";
    out << "name = " << full_name << "\n";
    out << "donor = " << donor << "\n";
    if (!maker.empty()) out << "maker = " << maker << "\n";
    if (base_mod && !base_mod->body.empty()) out << "model = " << base_mod->body << "\n";
    if (base_mod && base_mod->year) out << "year = " << *base_mod->year << "\n";
    out << "price = " << swap_price << "\n";
    out << "category = tuning\n";
    if (base_mod && base_mod->allow_wing) out << "allow_wing = " << (*base_mod->allow_wing ? "yes" : "no") << "\n";
    if (base_mod && !base_mod->fit_body) out << "fit_body = no\n";
    if (base_mod && base_mod->car_driver_left) out << "driver_side = " << (*base_mod->car_driver_left ? "left" : "right") << "\n";

    // Parse original mod INI (when swapping a mod car) so every visual/chassis detail survives verbatim.
    std::optional<gt3r::IniDocument> orig;
    if (base_mod && !original_mod_ini.empty()) orig = gt3r::IniDocument::parse(original_mod_ini);

    // [body]
    int weight_kg = req.base_weight_kg;
    if (base_mod && base_mod->weight_kg) weight_kg = int(*base_mod->weight_kg);
    const int new_weight = weight_kg > 0 ? std::max(450, weight_kg + req.engine.weight_delta_kg) : 0;

    bool wrote_body = false;
    if (orig) {
        for (const auto& sec : orig->sections()) {
            if (gt3r::to_lower(sec.name) != "body") continue;
            out << "\n[body]\n";
            wrote_body = true;
            bool had_weight = false;
            for (const auto& [k, v] : sec.entries) {
                if (gt3r::to_lower(k) == "weight_kg" && new_weight > 0) {
                    out << "weight_kg = " << new_weight << "\n";
                    had_weight = true;
                } else {
                    out << k << " = " << db::value_text(v) << "\n";
                }
            }
            if (!had_weight && new_weight > 0) out << "weight_kg = " << new_weight << "\n";
        }
    }
    if (!wrote_body && new_weight > 0) {
        out << "\n[body]\n";
        out << "weight_kg = " << new_weight << "\n";
    }

    // [powertrain]
    out << "\n[powertrain]\n";
    out << "power_hp = " << fmt_float(req.engine.power_hp, 0) << "\n";
    out << "torque_nm = " << fmt_float(req.engine.torque_nm, 0) << "\n";
    out << "max_rpm = " << fmt_float(req.engine.max_rpm, 0) << "\n";
    out << "idle_rpm = " << fmt_float(req.engine.idle_rpm, 0) << "\n";
    if (!req.engine.layout_text.empty()) out << "layout = " << req.engine.layout_text << "\n";
    if (!req.engine.displacement_text.empty()) out << "displacement = " << req.engine.displacement_text << "\n";
    out << "aspiration = " << (req.engine.aspiration.empty() ? "turbo" : req.engine.aspiration) << "\n";
    if (req.engine.aspiration == "turbo" && req.engine.boost_bar >= 0.1f) {
        out << "boost_bar = " << fmt_float(std::clamp(req.engine.boost_bar, 0.1f, 5.0f), 2) << "\n";
        if (req.engine.boost_rpm >= 500.0f) {
            out << "boost_rpm = " << fmt_float(std::clamp(req.engine.boost_rpm, 500.0f, 20000.0f), 0) << "\n";
        }
    }
    if (req.engine.sound_id > 0) out << "sound_id = " << req.engine.sound_id << "\n";
    if (!req.engine.curve.empty()) out << "curve = " << fmt_curve(req.engine.curve) << "\n";

    // [drivetrain]
    out << "\n[drivetrain]\n";
    if (req.drive == DriveChoice::FR) {
        out << "drive = FR\n";
    } else if (req.drive == DriveChoice::FF) {
        out << "drive = FF\n";
    } else if (req.drive == DriveChoice::AWD) {
        out << "drive = AWD\n";
        out << "front_torque_pct = 35\n";
    } else if (base_mod && base_mod->drive) {
        const char* names[] = {"FR", "FF", "AWD", "MR", "RR"};
        if (*base_mod->drive < 5) out << "drive = " << names[*base_mod->drive] << "\n";
        if (base_mod->front_torque_pct) out << "front_torque_pct = " << int(*base_mod->front_torque_pct) << "\n";
    }

    if (req.gearbox == GearboxChoice::EngineDefault && !req.engine.gears.empty()) {
        out << "gears = " << fmt_gears(req.engine.gears) << "\n";
        out << "final_drive = " << fmt_float(req.engine.final_drive, 2) << "\n";
        out << "reverse = " << fmt_float(req.engine.reverse, 3) << "\n";
    } else if (req.gearbox == GearboxChoice::SixSpeedClose) {
        out << "gears = " << fmt_gears(six_speed_close_gears()) << "\n";
        out << "final_drive = " << fmt_float(req.engine.final_drive > 0.5f ? req.engine.final_drive : 4.05f, 2) << "\n";
        out << "reverse = 3.455\n";
    } else if (base_mod && !base_mod->gears.empty()) {
        out << "gears = " << fmt_gears(base_mod->gears) << "\n";
        if (base_mod->final_drive) out << "final_drive = " << fmt_float(*base_mod->final_drive, 2) << "\n";
        if (base_mod->reverse) out << "reverse = " << fmt_float(*base_mod->reverse, 3) << "\n";
    }

    // [tires] — preserve mod car tires and add sensible grip boost for high-HP swaps.
    const float min_grip = peak_hp >= 450.0f ? 125.0f : peak_hp >= 260.0f ? 115.0f : 0.0f;
    bool wrote_tires = false;
    if (orig) {
        for (const auto& sec : orig->sections()) {
            if (gt3r::to_lower(sec.name) != "tires") continue;
            out << "\n[tires]\n";
            wrote_tires = true;
            bool had_grip = false;
            for (const auto& [k, v] : sec.entries) {
                const std::string kl = gt3r::to_lower(k);
                const std::string val = db::value_text(v);
                if (kl == "grip_pct") {
                    const float cur = std::strtof(val.c_str(), nullptr);
                    out << "grip_pct = " << fmt_float(std::max(cur, min_grip), 0) << "\n";
                    had_grip = true;
                } else {
                    out << k << " = " << val << "\n";
                }
            }
            if (!had_grip && min_grip > 0.0f) out << "grip_pct = " << fmt_float(min_grip, 0) << "\n";
        }
    }
    if (!wrote_tires && min_grip > 0.0f) {
        out << "\n[tires]\n";
        out << "grip_pct = " << fmt_float(min_grip, 0) << "\n";
    }

    // Preserve visual sections from mod cars: [model], [material.*], [lamps], [paints], [chips].
    if (orig) {
        for (const auto& sec : orig->sections()) {
            const std::string sn = gt3r::to_lower(sec.name);
            const bool is_visual = sn == "model" || sn == "lamps" || sn == "paints" || sn == "chips" || sn.rfind("material.", 0) == 0;
            if (!is_visual) continue;
            out << "\n[" << sec.name << "]\n";
            for (const auto& [k, v] : sec.entries) {
                const std::string kl = gt3r::to_lower(k);
                const std::string val = db::value_text(v);
                if (sn == "model" && is_model_file_key(kl)) {
                    const auto it = remapped_assets.find(val);
                    out << k << " = " << (it != remapped_assets.end() ? it->second : val) << "\n";
                } else {
                    out << k << " = " << val << "\n";
                }
            }
        }
    }

    // [sounds] — attach high-fidelity custom engine/exhaust banks and turbo/BOV/backfire WAVs when present.
    if (sounds && sounds->any()) {
        out << "\n[sounds]\n";
        if (!sounds->engine_rel.empty()) out << "engine = " << sounds->engine_rel << "\n";
        if (!sounds->exhaust_rel.empty()) out << "exhaust = " << sounds->exhaust_rel << "\n";
        if (!sounds->turbo_rel.empty()) out << "turbo = " << sounds->turbo_rel << "\n";
        if (!sounds->blow_off_rel.empty()) out << "blow_off = " << sounds->blow_off_rel << "\n";
        if (!sounds->gear_whine_rel.empty()) out << "gear_whine = " << sounds->gear_whine_rel << "\n";
        if (!sounds->backfire_rel.empty()) out << "backfire = " << sounds->backfire_rel << "\n";
        if (!sounds->backfire2_rel.empty()) out << "backfire_2 = " << sounds->backfire2_rel << "\n";
    }

    // [dealer]
    out << "\n[dealer]\n";
    out << "for_sale = yes\n";
    out << "list = new\n";
    out << "description = Engine swap built in GT4 Revisited Workshop: " << base_name
        << " powered by " << req.engine.name << " (" << fmt_float(req.engine.power_hp, 0)
        << " HP, " << fmt_float(req.engine.max_rpm, 0) << " RPM).\n";
    if (base_mod) {
        auto emit_img = [&](const char* key, const std::string& rel) {
            if (rel.empty()) return;
            const auto it = remapped_assets.find(rel);
            out << key << " = " << (it != remapped_assets.end() ? it->second : rel) << "\n";
        };
        emit_img("picture", base_mod->picture);
        emit_img("thumb", base_mod->thumb);
        emit_img("logo", base_mod->logo);
    }

    return out.str();
}

SwapInstallResult install_engine_swap(const std::string& data_dir, const SwapRequest& req,
                                      const db::ModCarDef* base_mod) {
    SwapInstallResult res;
    if (data_dir.empty()) {
        res.error = "Data directory is not set.";
        return res;
    }
    res.swap_label = make_swap_label(req.base_label, req.engine.id);

    const fs::path mod_root = fs::path(swap_mod_dir(data_dir));
    const fs::path mod_ini = mod_root / "mod.ini";
    std::error_code ec;
    if (!fs::exists(mod_ini, ec)) {
        const std::string meta =
            "[mod]\n"
            "name = Engine Swaps (In-Game Workshop)\n"
            "author = GT4 Revisited Engine Swap\n"
            "version = 1.0\n"
            "description = Custom engine swaps built inside GT4 Revisited.\n";
        if (!write_utf8_file(mod_ini, meta, &res.error)) return res;
    }

    // If swapping an existing mod car, read its .ini and copy any referenced GLB/image assets
    // into mods/engine_swaps/assets/<swap_label>/ so every relative path stays self-contained.
    std::string orig_ini_text;
    std::map<std::string, std::string> remapped;
    if (base_mod) {
        orig_ini_text = read_text_file(fs::path(base_mod->file));
        const fs::path asset_dir = mod_root / "assets" / res.swap_label;
        auto copy_rel = [&](const std::string& rel) {
            if (rel.empty() || remapped.count(rel)) return;
            const std::string src_str = base_mod->file_path(rel);
            if (src_str.empty()) return;
            const fs::path src(src_str);
            if (!fs::exists(src, ec) || !fs::is_regular_file(src, ec)) return;
            fs::create_directories(asset_dir, ec);
            const std::string fname = src.filename().string();
            const fs::path dst = asset_dir / fname;
            if (!fs::exists(dst, ec) || fs::file_size(dst, ec) != fs::file_size(src, ec)) {
                fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
            }
            if (!ec) remapped[rel] = "assets/" + res.swap_label + "/" + fname;
        };
        copy_rel(base_mod->model_file);
        copy_rel(base_mod->model_menu);
        copy_rel(base_mod->model_race);
        for (const std::string& t : base_mod->model_time) copy_rel(t);
        copy_rel(base_mod->tire);
        copy_rel(base_mod->tire_blur);
        copy_rel(base_mod->tire_front);
        copy_rel(base_mod->tire_rear);
        copy_rel(base_mod->tire_blur_front);
        copy_rel(base_mod->tire_blur_rear);
        copy_rel(base_mod->picture);
        copy_rel(base_mod->thumb);
        copy_rel(base_mod->logo);
    }

    const EngineSoundPaths sounds = resolve_engine_sounds(data_dir, req.engine);
    const std::string ini_text = format_swap_ini(req, base_mod, orig_ini_text, remapped, &sounds);

    // Self-validate with GT4 Revisited's real parser before saving.
    std::string parse_err;
    std::vector<std::string> warnings;
    if (!db::parse_mod_car(ini_text, &parse_err, &warnings)) {
        res.error = "Generated swap INI invalid: " + parse_err;
        return res;
    }

    const fs::path car_ini = mod_root / "cars" / (res.swap_label + ".ini");
    if (!write_utf8_file(car_ini, ini_text, &res.error)) return res;

    res.ok = true;
    res.ini_path = car_ini.string();
    LOG_INFO("Engine Swap: installed '%s' -> %s (%zu warnings)", res.swap_label.c_str(), res.ini_path.c_str(), warnings.size());
    return res;
}

std::vector<InstalledSwap> list_installed_swaps(const std::string& data_dir) {
    std::vector<InstalledSwap> out;
    if (data_dir.empty()) return out;
    const fs::path cars_dir = fs::path(swap_mod_dir(data_dir)) / "cars";
    std::error_code ec;
    if (!fs::exists(cars_dir, ec) || !fs::is_directory(cars_dir, ec)) return out;

    for (const auto& entry : fs::directory_iterator(cars_dir, ec)) {
        if (!entry.is_regular_file()) continue;
        if (gt3r::to_lower(entry.path().extension().string()) != ".ini") continue;
        const std::string text = read_text_file(entry.path());
        std::string err;
        auto def = db::parse_mod_car(text, &err);
        if (!def) continue;
        InstalledSwap s;
        s.label = def->label;
        s.name = def->name;
        s.file = entry.path().string();
        s.donor = def->donor;
        if (def->power_kw) {
            char buf[64];
            std::snprintf(buf, sizeof(buf), "%.0f HP  %s", double(*def->power_kw / 0.7457f), def->aspiration_text.c_str());
            s.engine_text = buf;
        }
        out.push_back(std::move(s));
    }
    std::sort(out.begin(), out.end(), [](const InstalledSwap& a, const InstalledSwap& b) { return a.name < b.name; });
    return out;
}

bool remove_engine_swap(const std::string& data_dir, const std::string& swap_label, std::string* error) {
    if (data_dir.empty() || swap_label.empty()) return false;
    const fs::path mod_root = fs::path(swap_mod_dir(data_dir));
    const fs::path car_ini = mod_root / "cars" / (swap_label + ".ini");
    std::error_code ec;
    if (!fs::exists(car_ini, ec)) {
        if (error) *error = "Swap file not found.";
        return false;
    }
    fs::remove(car_ini, ec);
    if (ec) {
        if (error) *error = "Could not delete swap: " + ec.message();
        return false;
    }
    const fs::path asset_dir = mod_root / "assets" / swap_label;
    if (fs::exists(asset_dir, ec)) fs::remove_all(asset_dir, ec);
    LOG_INFO("Engine Swap: removed '%s'", swap_label.c_str());
    return true;
}

std::string layout_sound_slug(EngineLayout layout) {
    switch (layout) {
    case EngineLayout::Inline4Turbo: return "i4_turbo";
    case EngineLayout::Inline4NA: return "i4_na";
    case EngineLayout::Inline5Turbo: return "i5_turbo";
    case EngineLayout::Inline6TwinTurbo: return "i6_tt";
    case EngineLayout::V8: return "v8";
    case EngineLayout::Boxer4Turbo: return "boxer4_turbo";
    }
    return "i4_turbo";
}

} // namespace

EngineSoundPaths resolve_engine_sounds(const std::string& data_dir, const EngineSpec& engine) {
    EngineSoundPaths sp;
    if (data_dir.empty()) return sp;
    const fs::path mod_root = fs::path(swap_mod_dir(data_dir));
    const fs::path sounds_dir = mod_root / "sounds";
    std::error_code ec;
    if (!fs::exists(sounds_dir, ec) || !fs::is_directory(sounds_dir, ec)) return sp;

    auto pick = [&](const std::vector<std::string>& candidates, std::string& rel_out, std::string& abs_out) {
        for (const std::string& name : candidates) {
            const fs::path p = sounds_dir / name;
            if (fs::exists(p, ec) && fs::is_regular_file(p, ec)) {
                rel_out = "sounds/" + name;
                abs_out = p.string();
                return;
            }
        }
    };

    const std::string slug = layout_sound_slug(engine.layout);
    pick({engine.id + "_engine.engn", slug + "_engine.engn"}, sp.engine_rel, sp.engine_abs);
    pick({engine.id + "_exhaust.engn", slug + "_exhaust.engn"}, sp.exhaust_rel, sp.exhaust_abs);

    if (engine.aspiration == "turbo") {
        pick({engine.id + "_turbo.wav", slug + "_turbo.wav", "turbo_spool.wav"}, sp.turbo_rel, sp.turbo_abs);
        pick({engine.id + "_bov.wav", slug + "_bov.wav", "bov_flutter.wav"}, sp.blow_off_rel, sp.blow_off_abs);
    }
    if (engine.id == "p60b40") {
        pick({"p60b40_whine.wav", "gear_whine.wav"}, sp.gear_whine_rel, sp.gear_whine_abs);
    }
    pick({engine.id + "_backfire.wav", "backfire_crack.wav"}, sp.backfire_rel, sp.backfire_abs);
    pick({engine.id + "_backfire2.wav", "backfire_pop.wav"}, sp.backfire2_rel, sp.backfire2_abs);
    return sp;
} gt4r::swap
