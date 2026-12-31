#include "test_framework.h"

#include "gt4r/audio/car_sound.h"
#include "gt4r/audio/sound_pack.h"
#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/swap/engine_model.h"
#include "gt4r/swap/engine_swap.h"
#include "vfs/vfs.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>

using namespace gt4r;
using namespace gt4r::swap;

TEST(engine_swap_builtin_catalog_valid) {
    const auto engines = builtin_engines();
    CHECK(engines.size() == 12);

    std::set<std::string> ids;
    for (const EngineSpec& e : engines) {
        CHECK(!e.id.empty());
        CHECK(ids.insert(e.id).second); // unique IDs
        CHECK(!e.name.empty());
        CHECK(!e.short_name.empty());
        CHECK(e.power_hp >= 200.0f && e.power_hp <= 1200.0f);
        CHECK(e.torque_nm >= 180.0f && e.torque_nm <= 1200.0f);
        CHECK(e.max_rpm >= 6000.0f && e.max_rpm <= 12000.0f);
        CHECK(e.curve.size() >= 6 && e.curve.size() <= 24);
        CHECK(!e.gears.empty() && e.gears.size() <= 8);

        // Strictly ascending RPM points and sensible mechanical peak HP.
        for (size_t i = 1; i < e.curve.size(); ++i) {
            CHECK(e.curve[i].first > e.curve[i - 1].first);
            CHECK(e.curve[i].second > 50.0f);
        }
        const float peak = estimate_curve_peak_hp(e);
        CHECK(peak >= e.power_hp * 0.80f && peak <= e.power_hp * 1.25f);
    }
}

TEST(engine_swap_label_generation) {
    const std::string l1 = make_swap_label("chevette_16s", "k20t");
    CHECK(l1 == "sw_chevette_16s_k20t");
    CHECK(l1.size() <= 40);

    // Long car labels are deterministically truncated with a hash and stay <= 40 chars.
    const std::string l2 = make_swap_label("very_long_mod_car_label_that_exceeds_forty_characters_easily", "rb26dett");
    CHECK(l2.size() <= 40);
    CHECK(l2 == make_swap_label("very_long_mod_car_label_that_exceeds_forty_characters_easily", "rb26dett"));
    for (char c : l2) {
        CHECK((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_');
    }

    // Swapping an already-swapped car avoids stacking "sw_sw_".
    const std::string l3 = make_swap_label("sw_gol_gti_ap20t", "audi5t");
    CHECK(l3.rfind("sw_sw_", 0) == std::string::npos);
}

TEST(engine_swap_parse_custom_engine_ini) {
    const char* sample = R"(
[engine]
id = vr6_turbo
name = VW VR6 2.8 24v Turbo
short_name = VR6 Turbo
origin = Golf R32 / Corrado VR6
model_layout = i6_tt
cover_color = #2266CC
accent_color = #E0E4EC
weight_delta_kg = 48
price = 34000

[powertrain]
power_hp = 460
torque_nm = 540
max_rpm = 7600
idle_rpm = 900
layout = VR6 DOHC 24v
displacement = 2792 cc
aspiration = turbo
boost_bar = 1.5
boost_rpm = 3600
sound_id = 61087
curve = 1000:190 2500:340 4000:520 5500:540 6800:480 7600:415

[drivetrain]
gears = 3.36 2.09 1.47 1.10 0.87 0.72
final_drive = 3.85
reverse = 3.20
)";
    std::string err;
    const auto eng = parse_engine_ini(sample, "fallback", &err);
    CHECK(eng.has_value());
    if (!eng) return;
    CHECK(eng->id == "vr6_turbo");
    CHECK(eng->name == "VW VR6 2.8 24v Turbo");
    CHECK(eng->layout == EngineLayout::Inline6TwinTurbo);
    CHECK(eng->cover_color[0] == 0x22 && eng->cover_color[1] == 0x66 && eng->cover_color[2] == 0xCC);
    CHECK(eng->curve.size() == 6);
    CHECK(eng->gears.size() == 6);
    CHECK(eng->custom);
}

TEST(engine_swap_format_and_install_roundtrip) {
    const auto dir = gt4r::test::fresh("engine_swap_roundtrip");
    const auto engines = builtin_engines();

    // Create a dummy custom sound bank file to verify [sounds] wiring.
    const auto sounds_dir = dir / "mods" / "engine_swaps" / "sounds";
    std::filesystem::create_directories(sounds_dir);
    {
        std::ofstream f(sounds_dir / "k20t_exhaust.engn", std::ios::binary);
        f << "ENGN";
    }
    {
        std::ofstream f(sounds_dir / "k20t_offload.engn", std::ios::binary);
        f << "ENGN";
    }
    {
        std::ofstream f(sounds_dir / "bov_flutter.wav", std::ios::binary);
        f << "RIFF";
    }

    SwapRequest req;
    req.base_label = "corolla_levin_gt_apex_83";
    req.base_name = "Toyota AE86 Levin";
    req.base_maker = "toyota";
    req.base_weight_kg = 940;
    req.engine = engines[0]; // k20t
    req.drive = DriveChoice::FR;
    req.gearbox = GearboxChoice::SixSpeedClose;

    const SwapInstallResult res = install_engine_swap(dir.string(), req, nullptr);
    CHECK(res.ok);
    CHECK(res.swap_label == "sw_corolla_levin_gt_apex_83_k20t");
    CHECK(std::filesystem::exists(res.ini_path));
    CHECK(std::filesystem::exists(dir / "mods" / "engine_swaps" / "mod.ini"));

    // Verify generated INI parses cleanly through GT4 Revisited's real mod car parser.
    std::string text;
    {
        std::ifstream in(res.ini_path, std::ios::binary);
        text.assign((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }
    std::string perr;
    std::vector<std::string> warns;
    const auto parsed = db::parse_mod_car(text, &perr, &warns);
    CHECK(parsed.has_value());
    if (parsed) {
        CHECK(parsed->label == res.swap_label);
        CHECK(parsed->donor == "corolla_levin_gt_apex_83");
        CHECK(parsed->weight_kg && *parsed->weight_kg == 958);
        CHECK(parsed->drive && *parsed->drive == 0); // FR
        CHECK(parsed->exhaust_banks[0] == "sounds/k20t_exhaust.engn");
        CHECK(parsed->offload_bank == "sounds/k20t_offload.engn");
        CHECK(parsed->effects[size_t(audio::CarEffect::BlowOff)] == "sounds/bov_flutter.wav");
    }

    const auto listed = list_installed_swaps(dir.string());
    CHECK(listed.size() == 1);
    CHECK(listed[0].label == res.swap_label);

    std::string rem_err;
    CHECK(remove_engine_swap(dir.string(), res.swap_label, &rem_err));
    CHECK(list_installed_swaps(dir.string()).empty());
}

TEST(engine_swap_procedural_3d_models_and_hood_split) {
    // Every built-in engine layout builds valid, non-empty shaded 3D geometry.
    for (const EngineSpec& e : builtin_engines()) {
        const gt3r::scene::Model bay = build_engine_model(e, false);
        const gt3r::scene::Model stand = build_engine_model(e, true);
        CHECK(!bay.meshes.empty());
        CHECK(bay.meshes[0].vertices.size() > 100);
        CHECK(bay.meshes[0].indices.size() >= 300);
        CHECK(bay.meshes[0].indices.size() % 3 == 0);
        CHECK(stand.meshes[0].vertices.size() > bay.meshes[0].vertices.size());
    }

    // Hood name detection and split_car_hood (matching Chevette's bonnettop01!).
    CHECK(is_hood_mesh_name("bonnettop01"));
    CHECK(is_hood_mesh_name("Hood_Main"));
    CHECK(is_hood_mesh_name("capo_frente"));
    CHECK(!is_hood_mesh_name("bonnet_dummy"));
    CHECK(!is_hood_mesh_name("chassis_body"));

    gt3r::scene::Model fake_car;
    gt3r::scene::Mesh chassis;
    chassis.name = "chassis_body";
    chassis.vertices.push_back({{-0.8f, 0.2f, -2.0f}, {0, 1, 0}, {0, 0}, 0xFFFFFFFFu});
    chassis.vertices.push_back({{0.8f, 1.3f, 2.0f}, {0, 1, 0}, {0, 0}, 0xFFFFFFFFu});
    fake_car.meshes.push_back(chassis);

    gt3r::scene::Mesh bonnet;
    bonnet.name = "bonnettop01";
    bonnet.vertices.push_back({{-0.6f, 0.72f, -1.8f}, {0, 1, 0}, {0, 0}, 0xFFFFFFFFu});
    bonnet.vertices.push_back({{0.6f, 0.84f, -0.7f}, {0, 1, 0}, {0, 0}, 0xFFFFFFFFu});
    fake_car.meshes.push_back(bonnet);

    const HoodSplitResult split = split_car_hood(fake_car);
    CHECK(split.has_hood);
    CHECK(split.body.meshes.size() == 1);
    CHECK(split.hood.meshes.size() == 1);
    CHECK(std::fabs(split.hinge.z - (-0.7f)) < 1e-3f);

    // Opening the hood must lift the front latch (-1.8) upward (+Y).
    const gt3r::render::Mat4 open_xf = hood_open_transform(split.hinge, 1.0f);
    const gt3r::render::Vec3 front_open = open_xf.transform_point({0.0f, 0.72f, -1.8f});
    CHECK(front_open.y > 1.3f);

    // Engine bay transform places the engine cleanly under the hood.
    const auto k20 = build_engine_model(builtin_engines()[0], false);
    const gt3r::render::Mat4 bay_xf = engine_bay_transform(split.body, split, k20);
    const gt3r::render::Vec3 placed = bay_xf.transform_point({0.0f, 0.0f, 0.0f});
    CHECK(placed.z < -0.5f && placed.z > -2.0f);
    CHECK(placed.y > 0.2f && placed.y < 0.9f);
}

TEST(car_sound_custom_automotive_dsp) {
    const auto dir = gt4r::test::fresh("car_sound_dsp");
    // Build a tiny valid 2-layer ENGN bank via make_sound_bank() to exercise real CarSound loading & DSP.
    std::vector<audio::SoundLayer> layers;
    for (int rpm : {1200, 6000}) {
        audio::SoundLayer l;
        l.name = "test_" + std::to_string(rpm);
        l.rpm = rpm;
        l.adpcm.assign(64, 0);
        l.adpcm[1] = 4;
        l.adpcm[49] = 3;
        layers.push_back(std::move(l));
    }
    const Bytes bank = audio::make_sound_bank(layers);
    const auto write_bank = [&](const char* name) {
        const auto p = dir / name;
        std::ofstream f(p, std::ios::binary);
        f.write(reinterpret_cast<const char*>(bank.data()), std::streamsize(bank.size()));
        return p.string();
    };

    gt3r::Vfs vfs(nullptr);
    gt3r::VoiceMixer mixer;
    audio::CarSound car(vfs, mixer);
    audio::CarSoundFiles files;
    files.engine = "sound/engine/00001";
    files.exhaust = "sound/normal0/00001";
    files.mod_engine = write_bank("eng.engn");
    files.mod_exhaust = write_bank("exh.engn");
    files.mod_offload = write_bank("off.engn");
    CHECK(car.load(files));
    CHECK(car.offload().loaded());

    audio::SoundListener chase;
    chase.kind = audio::SoundListener::Kind::Chase;
    chase.position = {0, 1.5f, -6.0f};
    audio::SoundListener incar = chase;
    incar.kind = audio::SoundListener::Kind::InCar;

    audio::CarSoundState s;
    s.rpm = 5500.0f;
    s.redline_rpm = 8000.0f;
    s.throttle = 1.0f;
    s.raw_throttle = 1.0f;
    s.engine_level = 32;
    s.exhaust_level = 40;

    // 1. Under WOT, On-Load exhaust dominates and Off-Load approaches zero.
    for (int i = 0; i < 20; ++i) car.update(s, chase, true);
    const float wot_exh = car.report().exhaust_gain;
    const float wot_off = car.report().offload_gain;
    const float wot_eng_chase = car.report().engine_gain;
    CHECK(wot_exh > 0.3f);
    CHECK(wot_off < 0.05f);

    // 2. Camera balance: InCar emphasises front engine bay and warms rear exhaust.
    car.update(s, incar, true);
    CHECK(car.report().engine_gain > wot_eng_chase * 1.05f);
    CHECK(car.report().exhaust_gain < wot_exh * 0.90f);

    // 3. Lifting off throttle smoothly crossfades into Off-Load freio-motor even as GT4 drops exhaust_level to 40%.
    s.throttle = 0.0f;
    s.raw_throttle = 0.0f;
    s.exhaust_level = 16;
    for (int i = 0; i < 45; ++i) car.update(s, chase, true);
    CHECK(car.report().offload_gain > 0.25f);
    CHECK(car.report().exhaust_gain < wot_exh * 0.25f);

    // 4. Regression: GT4's 500 RPM rev_limiter hysteresis with foot OFF throttle must NEVER chop the sound!
    s.rpm = 7800.0f;
    s.rev_limiter = true;
    float min_off_lim = 10.0f, max_off_lim = 0.0f;
    for (int i = 0; i < 12; ++i) {
        car.update(s, chase, true);
        min_off_lim = std::min(min_off_lim, car.report().offload_gain);
        max_off_lim = std::max(max_off_lim, car.report().offload_gain);
    }
    CHECK(min_off_lim > 0.25f);
    CHECK(max_off_lim < min_off_lim * 1.15f);

    // 5. Adaptive ignition-cut rev limiter chops exhaust gain sharply ONLY when on throttle.
    s.rpm = 8000.0f;
    s.throttle = 1.0f;
    s.raw_throttle = 1.0f;
    s.exhaust_level = 40;
    s.rev_limiter = true;
    float min_lim = 10.0f, max_lim = 0.0f;
    for (int i = 0; i < 12; ++i) {
        car.update(s, chase, true);
        min_lim = std::min(min_lim, car.report().exhaust_gain);
        max_lim = std::max(max_lim, car.report().exhaust_gain);
    }
    CHECK(max_lim > min_lim * 3.0f);

    // 6. Soft-knee bus headroom limiter prevents extreme gain clipping.
    s.rev_limiter = false;
    s.exhaust_level = 127;
    car.update(s, chase, true);
    CHECK(car.report().exhaust_gain < 1.20f);
}

TEST(hd_engine_synth_48khz_fmod_playback) {
    // Build a synthetic 2-track 48 kHz .hdeng bank (ExtOn + ExtOff) and verify parsing + VoiceMixer aux rendering.
    std::vector<u8> raw;
    auto push_u32 = [&](u32 v) {
        const size_t o = raw.size();
        raw.resize(o + 4);
        std::memcpy(raw.data() + o, &v, 4);
    };
    auto push_f32 = [&](float v) {
        const size_t o = raw.size();
        raw.resize(o + 4);
        std::memcpy(raw.data() + o, &v, 4);
    };
    raw.insert(raw.end(), {'H', 'D', 'E', 'N'});
    push_u32(1);     // version
    push_u32(48000); // sample rate
    push_u32(2);     // 2 tracks
    push_f32(950.0f);
    push_f32(8000.0f);
    push_f32(1.0f);
    push_u32(2); // has_ext_off

    constexpr u32 kFrames = 480;
    for (u32 t = 0; t < 2; ++t) {
        push_u32(t);                       // 0=ExtOn, 1=ExtOff
        push_u32(1);                       // mono
        push_u32(t * kFrames * 2u);        // byte offset into PCM
        push_u32(kFrames);                 // frames
        push_f32(4000.0f);                 // root_rpm
        push_f32(500.0f);                  // min_rpm
        push_f32(9000.0f);                 // max_rpm
        push_f32(0.8f);                    // base_gain
        for (int k = 0; k < 32; ++k) push_f32(1.0f);
    }
    for (u32 t = 0; t < 2; ++t) {
        for (u32 i = 0; i < kFrames; ++i) {
            const float ph = float(i) * 2.0f * 3.14159265f * (t == 0 ? 4.0f : 2.0f) / float(kFrames);
            const s16 smp = s16(std::lround(std::sin(ph) * 20000.0f));
            raw.push_back(u8(smp & 0xFF));
            raw.push_back(u8((smp >> 8) & 0xFF));
        }
    }

    auto bank = audio::HdEngineBank::parse(raw);
    CHECK(bank != nullptr);
    CHECK(bank->tracks.size() == 2);
    CHECK(bank->has_bank(audio::HdTrackBank::ExtOn));
    CHECK(bank->has_bank(audio::HdTrackBank::ExtOff));

    auto synth = std::make_shared<audio::HdEngineSynth>();
    synth->set_bank(bank);
    audio::HdEngineState hs;
    hs.live = true;
    hs.rpm = 4500.0f;
    hs.throttle = 1.0f;
    hs.redline_rpm = 8000.0f;
    hs.gain_l = hs.gain_r = 0.8f;
    synth->set_state(hs);

    std::vector<float> out(2048 * 2, 0.0f);
    synth->render(out.data(), 2048, 1.0f);
    float peak = 0.0f;
    for (float v : out) peak = std::max(peak, std::fabs(v));
    CHECK(peak > 0.05f);

    synth->silence();
    for (int i = 0; i < 6; ++i) {
        std::fill(out.begin(), out.end(), 0.0f);
        synth->render(out.data(), 2048, 1.0f);
    }
    float peak_after = 0.0f;
    for (float v : out) peak_after = std::max(peak_after, std::fabs(v));
    CHECK(peak_after < 0.01f);
}
