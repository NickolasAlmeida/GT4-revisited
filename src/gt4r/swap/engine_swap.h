#pragma once

// In-game Engine Swap catalog and mod generator.
//
// Keeps a built-in library of 12 authentic motorsport & street engines (plus any
// user-defined <data_dir>/engines/*.ini files) and installs swaps as standard
// GT4 Revisited mod cars under <data_dir>/mods/engine_swaps/ so they work across
// GT Mode dealerships, Quick Race, Custom Race, and saves after App::rescan_mods().

#include "gt4r/base/types.h"
#include "gt4r/formats/db/mod_cars.h"

#include <array>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gt4r::swap {

enum class EngineLayout : u8 {
    Inline4Turbo = 0,
    Inline4NA,
    Inline5Turbo,
    Inline6TwinTurbo,
    V8,
    Boxer4Turbo,
};

const char* layout_label(EngineLayout layout);

struct EngineSpec {
    std::string id;                // [a-z0-9_], e.g. "k20t"
    std::string name;              // "Honda K20A 2.0 16v Turbo"
    std::string short_name;        // "K20 Turbo"
    std::string origin;            // "Civic Type R (Forged Turbo)"
    std::string description;
    EngineLayout layout = EngineLayout::Inline4Turbo;
    std::string layout_text;       // "Inline-4 DOHC 16v"
    std::string displacement_text; // "1998 cc"
    std::string aspiration;        // "turbo", "na", "supercharger"
    float power_hp = 0.0f;
    float torque_nm = 0.0f;
    float max_rpm = 8000.0f;
    float idle_rpm = 950.0f;
    float boost_bar = 0.0f;
    float boost_rpm = 0.0f;
    u16 sound_id = 61087;
    int weight_delta_kg = 0;
    u32 price_cr = 25000;
    std::vector<std::pair<float, float>> curve; // (rpm, Nm), ascending RPM, max 24 points
    std::vector<float> gears;
    float final_drive = 3.9f;
    float reverse = 3.2f;
    std::array<u8, 3> cover_color{200, 32, 32};
    std::array<u8, 3> accent_color{220, 220, 228};
    bool custom = false;
};

enum class DriveChoice : u8 {
    Original = 0,
    FR,
    FF,
    AWD,
};

enum class GearboxChoice : u8 {
    EngineDefault = 0,
    Original,
    SixSpeedClose,
};

const char* drive_choice_label(DriveChoice d);
const char* gearbox_choice_label(GearboxChoice g);

struct SwapRequest {
    std::string base_label;
    std::string base_name;
    std::string base_maker; // optional maker key (e.g. "chevrolet", "volkswagen")
    int base_weight_kg = 0; // 0 when unknown (keeps donor weight)
    EngineSpec engine;
    DriveChoice drive = DriveChoice::Original;
    GearboxChoice gearbox = GearboxChoice::EngineDefault;
};

struct SwapInstallResult {
    bool ok = false;
    std::string swap_label;
    std::string ini_path;
    std::string error;
};

struct InstalledSwap {
    std::string label;
    std::string name;
    std::string file;
    std::string donor;
    std::string engine_text;
};

// Resolved relative/absolute sound bank paths under <data_dir>/mods/engine_swaps/sounds/
// for a given engine (empty fields fall back to the disc's sound_id).
struct EngineSoundPaths {
    std::string engine_rel, exhaust_rel, offload_rel;
    std::string turbo_rel, blow_off_rel, gear_whine_rel, backfire_rel, backfire2_rel;
    std::string engine_abs, exhaust_abs, offload_abs;
    std::string turbo_abs, blow_off_abs, gear_whine_abs, backfire_abs, backfire2_abs;
    bool any() const {
        return !engine_rel.empty() || !exhaust_rel.empty() || !offload_rel.empty() || !turbo_rel.empty() ||
               !blow_off_rel.empty() || !gear_whine_rel.empty() || !backfire_rel.empty() || !backfire2_rel.empty();
    }
};

EngineSoundPaths resolve_engine_sounds(const std::string& data_dir, const EngineSpec& engine);

// The 12 built-in authentic engines.
std::vector<EngineSpec> builtin_engines();

// Parses a custom engine definition from <data_dir>/engines/<id>.ini.
std::optional<EngineSpec> parse_engine_ini(std::string_view text, std::string_view fallback_id, std::string* error = nullptr);

// Built-in engines merged with any valid <data_dir>/engines/*.ini files (custom IDs override built-ins).
std::vector<EngineSpec> load_engine_catalog(const std::string& data_dir);

// Deterministic, valid GT4 mod-car label (1..40 chars of [a-z0-9_]) for (base_label, engine_id).
std::string make_swap_label(std::string_view base_label, std::string_view engine_id);

// Mechanical peak horsepower derived from the torque curve: max(rpm * Nm / 7127).
float estimate_curve_peak_hp(const EngineSpec& e);

// Serializes the generated mod-car .ini (pure UTF-8, no BOM).
// When `base_mod` is non-null, preserves its geometry, GLB model, paints, lamps, materials and wheels.
// When `sounds` is non-null and has files, writes a [sounds] section pointing to them.
std::string format_swap_ini(const SwapRequest& req, const db::ModCarDef* base_mod = nullptr,
                            std::string_view original_mod_ini = {},
                            const std::map<std::string, std::string>& remapped_assets = {},
                            const EngineSoundPaths* sounds = nullptr);

// Writes <data_dir>/mods/engine_swaps/cars/<swap_label>.ini (and mod.ini / copied assets),
// validating the output with db::parse_mod_car before succeeding.
SwapInstallResult install_engine_swap(const std::string& data_dir, const SwapRequest& req,
                                      const db::ModCarDef* base_mod = nullptr);

// Lists swaps currently installed in <data_dir>/mods/engine_swaps/cars/.
std::vector<InstalledSwap> list_installed_swaps(const std::string& data_dir);

// Removes an installed swap .ini and its copied assets folder.
bool remove_engine_swap(const std::string& data_dir, const std::string& swap_label, std::string* error = nullptr);

} // namespace gt4r::swap
