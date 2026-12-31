// In-game Engine Swap Workshop: pick any disc or mod car, choose an engine from the
// built-in + custom catalog, inspect the 3D engine inside an opening hood / X-Ray engine bay
// or on a 360-degree workshop stand, install the swap live into GT Mode & Quick Race,
// and launch an instant Test Drive.
//
// Scripted runs (tests & automated screenshots):
//   GT4R_SWAP="car=chevette_16s,engine=k20t,hood=1,view=car|stand,yaw=0.65,pitch=0.35,spin=0,install=1"

#include "gt4r/app/app.h"
#include "gt4r/app/car_picker.h"
#include "gt4r/app/page.h"
#include "gt4r/audio/car_sound.h"
#include "gt4r/audio/hd_engine_synth.h"
#include "gt4r/audio/layer_player.h"
#include "gt4r/audio/sound_pack.h"
#include "gt4r/formats/db/mod_cars.h"
#include "gt4r/formats/model/car_model.h"
#include "gt4r/race/mod_car_body.h"
#include "gt4r/swap/engine_model.h"
#include "gt4r/swap/engine_swap.h"

#include "base/config.h"
#include "base/log.h"
#include "formats/model/gltf.h"
#include "render/camera.h"
#include "render/test_models.h"
#include "render/view3d.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace gt4r {

namespace {

namespace render = gt3r::render;
namespace scene = gt3r::scene;

// Formats integer with thousands comma separator for credits.
std::string fmt_credits(u32 cr) {
    std::string s = std::to_string(cr);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return "Cr. " + s;
}

// Applies optional paint tint to untextured light-colored vertices in load_glb_model output
// when the car's .glb has a separate hood mesh (so the car displays in its chosen color).
void tint_glb_paint_meshes(scene::Model& model, const std::array<float, 3>& rgb) {
    for (scene::Mesh& m : model.meshes) {
        const std::string nl = gt3r::to_lower(m.name);
        const bool likely_body = swap::is_hood_mesh_name(m.name) ||
                                 nl.find("body") != std::string::npos ||
                                 nl.find("chassis") != std::string::npos ||
                                 nl.find("door") != std::string::npos ||
                                 nl.find("boot") != std::string::npos ||
                                 nl.find("fender") != std::string::npos ||
                                 nl.find("bumper") != std::string::npos ||
                                 nl.find("trunk") != std::string::npos ||
                                 nl.find("paint") != std::string::npos;
        if (!likely_body) continue;
        for (const scene::Primitive& p : m.primitives) {
            if (p.texture >= 0) continue; // keep textured meshes intact
            if ((p.flags & (scene::kGlass | scene::kAlphaBlend)) != 0) continue;
            for (u32 i = 0; i < p.index_count; ++i) {
                const u32 vi = m.indices[p.first_index + i];
                if (vi >= m.vertices.size()) continue;
                u32& col = m.vertices[vi].color;
                const u8 r = u8(col & 0xFFu);
                const u8 g = u8((col >> 8) & 0xFFu);
                const u8 b = u8((col >> 16) & 0xFFu);
                const u8 a = u8((col >> 24) & 0xFFu);
                // Only tint bright/neutral paint base vertices (avoid darkening black trim).
                if (r > 180 && g > 180 && b > 180) {
                    const u8 nr = u8(std::clamp(int(std::lround(float(r) * rgb[0])), 0, 255));
                    const u8 ng = u8(std::clamp(int(std::lround(float(g) * rgb[1])), 0, 255));
                    const u8 nb = u8(std::clamp(int(std::lround(float(b) * rgb[2])), 0, 255));
                    col = u32(nr) | (u32(ng) << 8) | (u32(nb) << 16) | (u32(a) << 24);
                }
            }
        }
    }
}

class EngineSwapScreen : public Screen {
public:
    explicit EngineSwapScreen(App& app, std::optional<TuneShopSwapContext> tune_shop = std::nullopt)
        : tune_shop_(std::move(tune_shop)) {
        init_catalogs(app);
        if (tune_shop_ && !tune_shop_->car_label.empty()) {
            car_.label = tune_shop_->car_label;
            car_.paint = tune_shop_->paint;
            hood_open_ = true;
            hood_anim_ = 0.0f;
            car_dirty_ = true;
            refresh_car_stock_stats();
        }
        apply_debug_env(app);
        setup_lighting();
    }

    ~EngineSwapScreen() override {
        stop_rev_preview();
        release_gpu_models();
        view_.reset();
    }

    bool landscape_ui() const override { return true; }

    void update(App& app, double dt) override {
        // Reload car catalog automatically if mods were rescanned.
        if (mods_gen_ != app.mods_generation()) {
            refresh_after_rescan(app);
        }

        // Handle confirmation dialog (e.g. deleting an installed swap).
        if (question_.open()) {
            question_.update(app);
            return;
        }

        // Handle top-right viewport buttons via pointer click.
        int action = -1;
        for (const auto& a : app.pointer()) {
            if (a.kind == gt3r::MenuAction::Kind::Click) {
                if (const auto* h = buttons_.at(a.x, a.y)) action = h->id;
            }
        }

        const auto& m = app.menu();
        if (!rows_.choosing() && (m.pressed(PadButton::Triangle) || m.pressed(PadButton::Circle))) {
            if (manage_mode_) {
                manage_mode_ = false;
                rows_.selected = 0;
                return;
            }
            return app.pop();
        }

        if (!rows_.choosing()) {
            if (action == BtnHood || m.pressed(PadButton::Square)) {
                if (stand_mode_) {
                    stand_mode_ = false;
                    hood_open_ = true;
                    frame_active_view();
                } else {
                    hood_open_ = !hood_open_;
                }
            }
            if (action == BtnStand || m.pressed(PadButton::Select)) {
                stand_mode_ = !stand_mode_;
                frame_active_view();
            }
            if (action == BtnSpin || m.pressed(PadButton::L3)) {
                camera_.turntable = !camera_.turntable;
            }
            if (action == BtnRev || m.pressed(PadButton::R3)) {
                if (rev_active_) stop_rev_preview(&app.audio().voices());
                else start_rev_preview(app);
            }
        }

        // Step live engine rev preview (idle -> blip -> full redline pull -> BOV flutter + backfire).
        if (rev_active_) {
            step_rev_preview(app, dt);
        }

        // Rebuild menu rows for current state and handle navigation.
        build_rows(app);
        rows_.update(app);

        // Animate hood opening / closing smoothly (0.0 -> 1.0 in ~0.45s).
        const float target = hood_open_ ? 1.0f : 0.0f;
        const float speed = float(dt) * 2.4f;
        if (hood_anim_ < target) hood_anim_ = std::min(target, hood_anim_ + speed);
        else if (hood_anim_ > target) hood_anim_ = std::max(target, hood_anim_ - speed);

        // Lazy-load 3D GPU assets once GPU context is ready or when car/engine changes.
        if (app.gpu()) {
            if (!view_) view_ = std::make_unique<render::View3D>(*app.gpu());
            if (car_dirty_) load_car_preview(app);
            if (engine_dirty_) load_engine_preview(app);
        }

        // Handle scripted auto-install if requested by GT4R_SWAP="...,install=1".
        if (debug_auto_install_) {
            debug_auto_install_ = false;
            do_install_swap(app);
        }

        // Camera orbit/zoom via right stick + L1/R1 (keep D-pad & LStick free for menu rows).
        gt3r::PadState cam_pad = app.input().pad(0);
        cam_pad.buttons = u16(cam_pad.buttons & ~((1u << unsigned(PadButton::Up)) |
                                                  (1u << unsigned(PadButton::Down)) |
                                                  (1u << unsigned(PadButton::Left)) |
                                                  (1u << unsigned(PadButton::Right))));
        // Map Right Stick to orbit when using controller so left stick navigates menu cleanly.
        const u8 rx = cam_pad.axes[size_t(gt3r::PadAxis::RX)];
        const u8 ry = cam_pad.axes[size_t(gt3r::PadAxis::RY)];
        cam_pad.axes[size_t(gt3r::PadAxis::LX)] = rx;
        cam_pad.axes[size_t(gt3r::PadAxis::LY)] = ry;
        cam_pad.axes[size_t(gt3r::PadAxis::RX)] = 128;
        cam_pad.axes[size_t(gt3r::PadAxis::RY)] = 128;
        camera_.update(cam_pad, dt);
    }

    void on_event(App&, const SDL_Event& e) override {
        if (question_.open() || rows_.choosing()) return;
        if (gt3r::menu_view_event(view_box_, e)) camera_.handle_event(e);
    }

    void render(App& app, Ui& ui) override {
        if (app.gpu() && !view_) view_ = std::make_unique<render::View3D>(*app.gpu());

        const auto s = ui.safe();
        const float bw = std::clamp((s.w - 220.0f) / 4.0f, 66.0f, 102.0f);
        const float bx = s.right() - 4.0f * bw - 4.0f;
        gt3r::UiRect back;
        const std::string header_title = manage_mode_ ? "Installed Swaps"
            : tune_shop_ ? "Tune Shop — Engine Swap" : "Engine Swap Workshop";
        const std::string header_note = tune_shop_
            ? ("Wallet: " + fmt_credits(u32(std::clamp<s64>(tune_shop_->credits, 0, 0x7FFFFFFF))))
            : std::string();
        gt3r::menu_header(ui, header_title, header_note, &back,
                          manage_mode_ ? "Workshop" : (tune_shop_ ? "Tune Shop" : "Back"), bx);
        app.set_back_button(back);

        buttons_.clear();
        auto add_btn = [&](int id, const char* label, bool on) {
            const gt3r::UiRect r{bx + float(id) * bw, s.y, bw - 2.0f, ui.header_height()};
            gt3r::menu_button(ui, r, label, on);
            buttons_.add(r, id);
        };
        const char* hood_label = stand_mode_ ? "Show Car"
                               : hood_split_.has_hood ? (hood_open_ ? "Close Hood" : "Open Hood")
                                                      : (hood_open_ ? "Solid Body" : "X-Ray Bay");
        add_btn(BtnHood, hood_label, !stand_mode_ && hood_open_);
        add_btn(BtnStand, "Engine Stand", stand_mode_);
        add_btn(BtnRev, rev_active_ ? "Stop Rev" : "Rev Engine", rev_active_);
        add_btn(BtnSpin, "Spin", camera_.turntable);

        const gt3r::UiRect body = gt3r::menu_body(ui);
        const float left_w = std::clamp(body.w * 0.42f, 230.0f, 440.0f);
        const gt3r::UiRect left_area{body.x, body.y, left_w, body.h};
        const gt3r::UiRect right_area{body.x + left_w + 6.0f, body.y, std::max(80.0f, body.w - left_w - 6.0f), body.h};
        view_box_ = right_area;

        rows_.render(ui, left_area, !question_.open());
        render_viewport(app, ui, right_area);

        if (manage_mode_) {
            ui.footer("{Up/Down} Select    {Cross} Test Drive    {Square} Remove    {Triangle} Workshop");
        } else {
            ui.footer("{Up/Down} Navigate    {Left/Right} Change    {Cross} Select    {Square} Hood/Bay    {Select} Stand    {R3} Rev    {Triangle} Back");
        }

        rows_.overlay(ui);
        if (question_.open()) question_.render(ui);
    }

private:
    enum { BtnHood = 0, BtnStand = 1, BtnRev = 2, BtnSpin = 3 };

    void setup_lighting() {
        options_.clear[0] = 0.08f;
        options_.clear[1] = 0.09f;
        options_.clear[2] = 0.12f;
        options_.clear[3] = 1.0f;
        options_.gt3_lighting = true;
        options_.light_dir = render::normalize({0.55f, 0.85f, -0.45f});
        options_.light_ambient[0] = 0.42f;
        options_.light_ambient[1] = 0.43f;
        options_.light_ambient[2] = 0.46f;
        options_.light_diffuse[0] = 1.05f;
        options_.light_diffuse[1] = 1.02f;
        options_.light_diffuse[2] = 0.98f;
        options_.light_specular[0] = 0.95f;
        options_.light_specular[1] = 0.95f;
        options_.light_specular[2] = 1.00f;
        // Soft workshop fill light from opposite side so dark engine bays stay readable.
        options_.fill_count = 1;
        options_.fill_dir[0][0] = -0.6f;
        options_.fill_dir[0][1] = 0.5f;
        options_.fill_dir[0][2] = 0.6f;
        options_.fill_diffuse[0][0] = 0.45f;
        options_.fill_diffuse[0][1] = 0.48f;
        options_.fill_diffuse[0][2] = 0.55f;
        options_.fill_specular[0][0] = 0.35f;
        options_.fill_specular[0][1] = 0.38f;
        options_.fill_specular[0][2] = 0.42f;
        options_.sort_blended = true;
        camera_.turntable = true;
        camera_.turntable_speed = 0.28f;
    }

    void init_catalogs(App& app) {
        mods_gen_ = app.mods_generation();
        engines_ = swap::load_engine_catalog(app.data_dir());
        installed_ = swap::list_installed_swaps(app.data_dir());
        try {
            cars_ = CarCatalog::of(app);
        } catch (const std::exception& e) {
            error_ = e.what();
        }
        // Pick a great default car (prefer installed Brazilian/mod cars with openable hoods first!).
        if (cars_ && !cars_->cars().empty()) {
            const char* preferred[] = {
                "chevette_raizao_92_wheeler", "chevette_16s", "chevette_k20_turbo_92",
                "gol_gti_g2", "gol_cl16_1992", "civic_type_r_ep_01", "supra_rz_97"
            };
            bool picked = false;
            for (const char* lbl : preferred) {
                if (cars_->find(lbl)) {
                    car_.label = lbl;
                    car_.paint = 0;
                    picked = true;
                    break;
                }
            }
            if (!picked) {
                car_.label = cars_->cars().front().label;
                car_.paint = 0;
            }
        }
        refresh_car_stock_stats();
        car_dirty_ = true;
        engine_dirty_ = true;
    }

    void refresh_after_rescan(App& app) {
        mods_gen_ = app.mods_generation();
        engines_ = swap::load_engine_catalog(app.data_dir());
        if (engine_idx_ >= engines_.size()) engine_idx_ = 0;
        installed_ = swap::list_installed_swaps(app.data_dir());
        try {
            cars_ = CarCatalog::of(app);
        } catch (const std::exception& e) {
            error_ = e.what();
        }
        refresh_car_stock_stats();
    }

    void apply_debug_env(App& app) {
        const char* env = SDL_getenv("GT4R_SWAP");
        if (!env || !*env) return;
        const std::string s = env;
        for (size_t pos = 0; pos < s.size();) {
            size_t end = s.find(',', pos);
            if (end == std::string::npos) end = s.size();
            const std::string kv = s.substr(pos, end - pos);
            pos = end + 1;
            const size_t eq = kv.find('=');
            if (eq == std::string::npos) continue;
            const std::string k = gt3r::to_lower(kv.substr(0, eq));
            const std::string v = kv.substr(eq + 1);
            if (k == "car" && cars_ && cars_->find(v)) {
                car_.label = v;
                car_.paint = 0;
                car_dirty_ = true;
                refresh_car_stock_stats();
            } else if (k == "engine") {
                for (size_t i = 0; i < engines_.size(); ++i) {
                    if (engines_[i].id == v) {
                        engine_idx_ = i;
                        engine_dirty_ = true;
                        break;
                    }
                }
            } else if (k == "hood") {
                hood_open_ = (v != "0" && gt3r::to_lower(v) != "false");
                hood_anim_ = hood_open_ ? 1.0f : 0.0f;
            } else if (k == "view") {
                stand_mode_ = (gt3r::to_lower(v) == "stand");
            } else if (k == "spin") {
                camera_.turntable = (v != "0");
            } else if (k == "yaw") {
                debug_yaw_ = std::strtof(v.c_str(), nullptr);
            } else if (k == "pitch") {
                debug_pitch_ = std::strtof(v.c_str(), nullptr);
            } else if (k == "zoom") {
                debug_zoom_ = std::strtof(v.c_str(), nullptr);
            } else if (k == "install") {
                debug_auto_install_ = (v != "0");
            }
        }
        (void)app;
    }

    void refresh_car_stock_stats() {
        base_weight_kg_ = 0;
        base_power_text_.clear();
        if (!cars_ || car_.label.empty()) return;
        const gt3r::PickerStats st = cars_->stock(car_.label);
        base_weight_kg_ = st.weight;
        if (st.power > 0) base_power_text_ = std::to_string(st.power) + " " + st.unit;
    }

    const swap::EngineSpec& active_engine() const {
        static const swap::EngineSpec kFallback = swap::builtin_engines().front();
        return engine_idx_ < engines_.size() ? engines_[engine_idx_] : kFallback;
    }

    std::string active_swap_label() const {
        return swap::make_swap_label(car_.label, active_engine().id);
    }

    bool active_swap_installed() const {
        const std::string lbl = active_swap_label();
        return std::any_of(installed_.begin(), installed_.end(),
                           [&](const swap::InstalledSwap& s) { return s.label == lbl; });
    }

    void build_rows(App& app) {
        rows_.rows.clear();

        if (manage_mode_) {
            rows_.heading("INSTALLED ENGINE SWAPS");
            if (installed_.empty()) {
                rows_.info("Status", "No swaps installed yet.");
                return;
            }
            for (size_t i = 0; i < installed_.size(); ++i) {
                const swap::InstalledSwap& sw = installed_[i];
                PageRow& r = rows_.action(sw.name, sw.engine_text.empty() ? sw.label : sw.engine_text,
                                          "Test Drive", [this, &app, lbl = sw.label]() {
                                              launch_test_drive(app, lbl, 0);
                                          });
                r.other_hint = "Remove";
                r.other = [this, &app, lbl = sw.label, nm = sw.name]() {
                    question_.ask("Remove Engine Swap?",
                                  {"Remove '" + nm + "' from mods/engine_swaps/?",
                                   "The original base car is untouched."},
                                  "Remove", "Cancel",
                                  [this, &app, lbl]() {
                                      std::string err;
                                      if (swap::remove_engine_swap(app.data_dir(), lbl, &err)) {
                                          app.rescan_mods();
                                          refresh_after_rescan(app);
                                          status_ok_ = true;
                                          status_msg_ = "Removed swap: " + lbl;
                                      } else {
                                          status_ok_ = false;
                                          status_msg_ = err.empty() ? "Could not remove swap." : err;
                                      }
                                  });
                };
            }
            return;
        }

        const swap::EngineSpec& eng = active_engine();
        const std::string car_name = cars_ ? cars_->name(car_.label) : car_.label;

        rows_.heading(tune_shop_ ? "TUNE SHOP — ENGINE SWAP" : "BUILD");
        if (tune_shop_) {
            rows_.info("Current car", car_name.empty() ? car_.label : car_name);
        } else {
            rows_.action("Base car", car_name.empty() ? "(None)" : car_name, "Choose car", [this, &app]() {
                if (!cars_) return;
                CarPickerOptions opt;
                opt.title = "Choose Base Car for Swap";
                opt.now = car_;
                opt.colors = true;
                app.push(make_car_picker(app, cars_, std::move(opt), [this](const PickedCar& picked) {
                    if (picked.label != car_.label || picked.paint != car_.paint) {
                        car_ = picked;
                        car_dirty_ = true;
                        refresh_car_stock_stats();
                        status_msg_.clear();
                    }
                }));
            });
        }

        std::vector<std::string> eng_names;
        eng_names.reserve(engines_.size());
        for (const swap::EngineSpec& e : engines_) {
            eng_names.push_back(e.short_name + (e.custom ? " [Custom]" : ""));
        }
        rows_.choice("Engine", eng_names, engine_idx_, [this, &app](size_t idx) {
            if (idx < engines_.size() && idx != engine_idx_) {
                stop_rev_preview(&app.audio().voices());
                engine_idx_ = idx;
                engine_dirty_ = true;
                status_msg_.clear();
            }
        });

        const std::vector<std::string> drives = {
            swap::drive_choice_label(swap::DriveChoice::Original),
            swap::drive_choice_label(swap::DriveChoice::FR),
            swap::drive_choice_label(swap::DriveChoice::FF),
            swap::drive_choice_label(swap::DriveChoice::AWD),
        };
        rows_.choice("Drivetrain", drives, size_t(drive_), [this](size_t idx) {
            drive_ = swap::DriveChoice(std::min<size_t>(idx, 3));
        });

        const std::vector<std::string> boxes = {
            swap::gearbox_choice_label(swap::GearboxChoice::EngineDefault),
            swap::gearbox_choice_label(swap::GearboxChoice::Original),
            swap::gearbox_choice_label(swap::GearboxChoice::SixSpeedClose),
        };
        rows_.choice("Gearbox", boxes, size_t(gearbox_), [this](size_t idx) {
            gearbox_ = swap::GearboxChoice(std::min<size_t>(idx, 2));
        });

        rows_.heading("ENGINE SPECS");
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%.0f HP  /  %.0f Nm", double(eng.power_hp), double(eng.torque_nm));
        rows_.info("Output", buf);

        if (eng.aspiration == "turbo" && eng.boost_bar >= 0.1f) {
            std::snprintf(buf, sizeof(buf), "%.0f RPM  (%.2f bar Turbo)", double(eng.max_rpm), double(eng.boost_bar));
        } else {
            std::snprintf(buf, sizeof(buf), "%.0f RPM  (Naturally Aspirated)", double(eng.max_rpm));
        }
        rows_.info("Redline", buf);

        rows_.info("Layout", eng.layout_text + (eng.displacement_text.empty() ? "" : "  (" + eng.displacement_text + ")"));

        if (base_weight_kg_ > 0) {
            const int new_w = std::max(450, base_weight_kg_ + eng.weight_delta_kg);
            std::snprintf(buf, sizeof(buf), "%d kg  (%+d kg)", new_w, eng.weight_delta_kg);
        } else {
            std::snprintf(buf, sizeof(buf), "%+d kg vs stock", eng.weight_delta_kg);
        }
        rows_.info("Est. weight", buf);
        rows_.info("Est. cost", fmt_credits(eng.price_cr));

        rows_.heading("WORKSHOP ACTIONS");
        rows_.action(rev_active_ ? "Stop rev preview" : "Rev engine sound",
                     rev_active_ ? (std::to_string(int(rev_rpm_)) + " RPM") : "Hear full exhaust",
                     "Play live engine + BOV/pops",
                     [this, &app]() {
                         if (rev_active_) stop_rev_preview(&app.audio().voices());
                         else start_rev_preview(app);
                     });

        const bool already = active_swap_installed();
        if (tune_shop_) {
            const bool can_afford = tune_shop_->credits >= s64(eng.price_cr);
            PageRow& buy = rows_.action("Buy & Install Engine Swap",
                                        fmt_credits(eng.price_cr),
                                        can_afford ? "Swap engine on your current GT Mode car" : "Not enough credits",
                                        [this, &app]() { do_install_swap(app); });
            buy.enabled = can_afford;
        } else {
            rows_.action(already ? "Update engine swap" : "Install engine swap",
                         eng.short_name, "Build & hot-reload mod",
                         [this, &app]() { do_install_swap(app); });

            PageRow& td = rows_.action("Test drive swap",
                                       already ? "Tsukuba Circuit" : "Install swap first",
                                       "Launch solo track test",
                                       [this, &app]() { launch_test_drive(app, active_swap_label(), car_.paint); });
            td.enabled = already;

            if (!installed_.empty()) {
                rows_.action("Manage installed swaps", std::to_string(installed_.size()) + " built",
                             "Test drive or remove",
                             [this]() {
                                 manage_mode_ = true;
                                 rows_.selected = 0;
                             });
            }
        }
    }

    void do_install_swap(App& app) {
        if (car_.label.empty()) {
            status_ok_ = false;
            status_msg_ = "Choose a base car first.";
            return;
        }
        db::SpecDb* sdb = app.db();
        if (!sdb) {
            status_ok_ = false;
            status_msg_ = "Car database is not loaded.";
            return;
        }
        const db::ModCarDef* base_mod = sdb->mod_cars().def(car_.label);
        const CarCatalog::Car* car_info = cars_ ? cars_->find(car_.label) : nullptr;

        swap::SwapRequest req;
        req.base_label = car_.label;
        req.base_name = car_info ? car_info->name : car_.label;
        req.base_maker = car_info ? car_info->maker_key : std::string();
        req.base_weight_kg = base_weight_kg_;
        req.engine = active_engine();
        req.drive = drive_;
        req.gearbox = gearbox_;

        if (tune_shop_ && tune_shop_->credits < s64(active_engine().price_cr)) {
            status_ok_ = false;
            status_msg_ = "Not enough credits (need " + fmt_credits(active_engine().price_cr) + ").";
            return;
        }

        const swap::SwapInstallResult res = swap::install_engine_swap(app.data_dir(), req, base_mod);
        if (!res.ok) {
            status_ok_ = false;
            status_msg_ = res.error;
            LOG_WARN("Engine Swap install failed: %s", res.error.c_str());
            return;
        }

        // Hot-reload mods so the swapped car is immediately playable in GT Mode, Quick Race & Test Drive!
        app.rescan_mods();
        refresh_after_rescan(app);
        status_ok_ = true;
        status_msg_ = "Installed '" + req.base_name + " (" + req.engine.short_name + ")' — Live now!";

        if (tune_shop_ && tune_shop_->on_installed) {
            stop_rev_preview(&app.audio().voices());
            const u32 ps_x100 = u32(std::clamp(int(std::lround(req.engine.power_hp * 101.4f)), 1000, 260000));
            const u32 new_w = u32(std::clamp((base_weight_kg_ > 0 ? base_weight_kg_ : 1100) + req.engine.weight_delta_kg, 450, 3500));
            tune_shop_->on_installed(res.swap_label, req.engine.price_cr, ps_x100, new_w);
            if (audio::AppSound* snd = app.sound()) snd->menu().play("ok");
            app.pop();
            return;
        }
    }

    void launch_test_drive(App& app, const std::string& swap_label, int paint) {
        try {
            db::SpecDb* sdb = app.db();
            if (!sdb) return;
            // Pick Interlagos if user installed it, else Tsukuba Circuit, else first available course.
            std::string course = "tsukuba";
            bool has_tsukuba = false;
            std::string fallback;
            for (const db::CourseEntry& c : sdb->courses()) {
                if (!app.vfs()->exists("crs/" + c.label)) continue;
                if (fallback.empty()) fallback = c.label;
                if (c.label == "tsukuba") has_tsukuba = true;
            }
            if (!has_tsukuba && !fallback.empty()) course = fallback;

            RaceStart start;
            start.course = course;
            start.car = swap_label;
            start.paint = std::max(0, paint);
            start.cars = 1;
            start.laps = 3;
            start.quick_race = true;
            LOG_INFO("Engine Swap: launching test drive of '%s' at '%s'", swap_label.c_str(), course.c_str());
            app.push(make_race_screen(app, start));
        } catch (const std::exception& e) {
            status_ok_ = false;
            status_msg_ = std::string("Test drive failed: ") + e.what();
            LOG_WARN("Engine Swap test drive error: %s", e.what());
        }
    }

    void release_gpu_models() {
        car_body_gpu_.reset();
        car_hood_gpu_.reset();
        engine_bay_gpu_.reset();
        engine_stand_gpu_.reset();
        grid_car_gpu_.reset();
        grid_stand_gpu_.reset();
    }

    void load_car_preview(App& app) {
        car_dirty_ = false;
        car_body_gpu_.reset();
        car_hood_gpu_.reset();
        grid_car_gpu_.reset();
        hood_split_ = {};
        car_error_.clear();

        if (!app.gpu() || !app.db() || !app.vfs() || car_.label.empty()) return;

        try {
            db::SpecDb* sdb = app.db();
            scene::Model loaded;
            bool loaded_ok = false;
            float lower_y = 0.0f;

            // 1. Check if this is a mod car with its own .glb model.
            if (std::optional<race::ModCarBody> mb = race::mod_car_body(*sdb, car_.label, true, 0, car_.paint); mb && mb->glb) {
                lower_y = mb->lower;
                // First try node-preserving load_glb_model to detect separate openable hoods (e.g. bonnettop01!).
                bool split_worked = false;
                try {
                    scene::Model raw = gt3r::load_glb_model(*mb->glb);
                    swap::HoodSplitResult probe = swap::split_car_hood(raw);
                    if (probe.has_hood) {
                        if (mb->paint) {
                            tint_glb_paint_meshes(probe.body, *mb->paint);
                            tint_glb_paint_meshes(probe.hood, *mb->paint);
                        }
                        hood_split_ = std::move(probe);
                        loaded = hood_split_.body;
                        split_worked = true;
                        loaded_ok = true;
                        LOG_INFO("Engine Swap: detected openable hood on '%s' (%zu hood meshes)",
                                 car_.label.c_str(), hood_split_.hood.meshes.size());
                    }
                } catch (const std::exception& e) {
                    LOG_WARN("Engine Swap: load_glb_model probe failed for '%s': %s", car_.label.c_str(), e.what());
                }

                // Otherwise load with standard load_glb (preserves all [material.*] clearcoats & paint tint).
                if (!split_worked) {
                    gt3r::GlbOptions gopt;
                    gopt.car_body = true;
                    gopt.paint = mb->paint;
                    gopt.materials = mb->materials;
                    gopt.reflections = true;
                    loaded = gt3r::load_glb(*mb->glb, gopt, car_.label);
                    hood_split_.body = loaded;
                    hood_split_.has_hood = false;
                    loaded_ok = true;
                }
            }

            // 2. Disc car (or mod car borrowing a disc car body).
            if (!loaded_ok) {
                std::string model_name;
                for (const db::CarEntry& e : sdb->cars()) {
                    if (e.label == car_.label) {
                        model_name = e.model;
                        break;
                    }
                }
                if (model_name.empty()) {
                    if (const db::ModCarDef* mdef = sdb->mod_cars().def(car_.label)) {
                        const std::string body_lbl = mdef->body.empty() ? mdef->donor : mdef->body;
                        for (const db::CarEntry& e : sdb->cars()) {
                            if (e.label == body_lbl) {
                                model_name = e.model;
                                break;
                            }
                        }
                    }
                }
                for (const char* folder : {"car/menu/", "car/lod/"}) {
                    if (model_name.empty()) break;
                    const std::optional<Bytes> data = app.vfs()->read(folder + model_name);
                    if (!data || !car::CarFile::is_car(*data)) continue;
                    const std::optional<Bytes> pat = app.vfs()->read(folder + model_name + ".pat");
                    db::SpecDb::WheelLayout wl;
                    car::Wheels w;
                    if (sdb->car_wheels(car_.label, wl)) {
                        w.wheelbase = wl.wheelbase;
                        for (int k = 0; k < 2; ++k) {
                            w.outer_width[k] = wl.outer_width[k];
                            w.tire_diameter[k] = wl.tire_diameter[k];
                            w.tire_width[k] = wl.tire_width[k];
                        }
                    }
                    car::Options copt;
                    copt.paint = u32(std::max(0, car_.paint));
                    loaded = car::build_car(*data, pat ? ByteSpan(*pat) : ByteSpan{}, &w, copt, car_.label);
                    hood_split_.body = loaded;
                    hood_split_.has_hood = false;
                    loaded_ok = true;
                    break;
                }
            }

            if (!loaded_ok || hood_split_.body.meshes.empty()) {
                car_error_ = "3D model unavailable for " + car_.label;
                return;
            }

            // Apply model_lower_mm offset if any.
            if (std::fabs(lower_y) > 1e-4f) {
                for (scene::Mesh& m : hood_split_.body.meshes)
                    for (scene::Vertex& v : m.vertices) v.pos[1] -= lower_y;
                for (scene::Mesh& m : hood_split_.hood.meshes)
                    for (scene::Vertex& v : m.vertices) v.pos[1] -= lower_y;
                hood_split_.hinge.y -= lower_y;
                hood_split_.hood_min[1] -= lower_y;
                hood_split_.hood_max[1] -= lower_y;
            }

            hood_split_.body.compute_bounds();
            if (hood_split_.has_hood) hood_split_.hood.compute_bounds();

            car_body_gpu_ = std::make_unique<render::GpuModel>(*app.gpu(), hood_split_.body, false, true);
            if (hood_split_.has_hood) {
                car_hood_gpu_ = std::make_unique<render::GpuModel>(*app.gpu(), hood_split_.hood, false, true);
            }
            const scene::Model grid = render::make_ground_grid(hood_split_.body.bounds_min, hood_split_.body.bounds_max);
            grid_car_gpu_ = std::make_unique<render::GpuModel>(*app.gpu(), grid);

            update_bay_transform();
            if (!stand_mode_) frame_active_view();
        } catch (const std::exception& e) {
            car_error_ = e.what();
            LOG_WARN("Engine Swap: car preview failed for '%s': %s", car_.label.c_str(), e.what());
        }
    }

    void load_engine_preview(App& app) {
        engine_dirty_ = false;
        engine_bay_gpu_.reset();
        engine_stand_gpu_.reset();
        grid_stand_gpu_.reset();
        if (!app.gpu()) return;

        const swap::EngineSpec& eng = active_engine();
        engine_bay_model_ = swap::build_engine_model(eng, false);
        engine_stand_model_ = swap::build_engine_model(eng, true);

        engine_bay_gpu_ = std::make_unique<render::GpuModel>(*app.gpu(), engine_bay_model_, false, true);
        engine_stand_gpu_ = std::make_unique<render::GpuModel>(*app.gpu(), engine_stand_model_, false, true);
        const scene::Model grid = render::make_ground_grid(engine_stand_model_.bounds_min, engine_stand_model_.bounds_max);
        grid_stand_gpu_ = std::make_unique<render::GpuModel>(*app.gpu(), grid);

        update_bay_transform();
        if (stand_mode_) frame_active_view();
    }

    void update_bay_transform() {
        if (!hood_split_.body.meshes.empty() && !engine_bay_model_.meshes.empty()) {
            bay_xform_ = swap::engine_bay_transform(hood_split_.body, hood_split_, engine_bay_model_);
        }
    }

    void play_oneshot_wav(gt3r::VoiceMixer& voices, const std::string& abs_path, float gain = 0.85f) {
        if (abs_path.empty()) return;
        try {
            const std::vector<s16> pcm = audio::read_recording(abs_path, 44100);
            const audio::EffectBank bank = audio::make_car_effect(pcm, false);
            if (!bank || !bank->adpcm || bank->adpcm->empty()) return;
            gt3r::VoiceParams vp;
            vp.data = bank->adpcm;
            vp.start = 0;
            vp.pitch = 0x1000;
            const s16 v = s16(std::clamp(int(std::lround(gain * 0x3FFF)), 0, 0x3FFF));
            vp.vol_l = v;
            vp.vol_r = v;
            vp.adsr1 = 0x0003;
            vp.adsr2 = 0x000A;
            vp.priority = 2;
            voices.key_on(vp);
        } catch (const std::exception& e) {
            LOG_WARN("Engine Swap rev effect %s: %s", abs_path.c_str(), e.what());
        }
    }

    void start_rev_preview(App& app) {
        stop_rev_preview(&app.audio().voices());
        const swap::EngineSpec& eng = active_engine();
        rev_sounds_ = swap::resolve_engine_sounds(app.data_dir(), eng);

        std::shared_ptr<const gt3r::sound::EngineBank> eng_bank;
        std::shared_ptr<const gt3r::sound::EngineBank> exh_bank;
        std::shared_ptr<const gt3r::sound::EngineBank> off_bank;
        if (!rev_sounds_.engine_abs.empty()) eng_bank = audio::read_mod_bank(rev_sounds_.engine_abs);
        if (!rev_sounds_.exhaust_abs.empty()) exh_bank = audio::read_mod_bank(rev_sounds_.exhaust_abs);
        if (!rev_sounds_.offload_abs.empty()) off_bank = audio::read_mod_bank(rev_sounds_.offload_abs);

        // Prefer 48 kHz uncompressed Assetto Corsa .hdeng bank when present!
        if (const std::string hd_path = audio::hd_bank_path_for(rev_sounds_.engine_abs, rev_sounds_.exhaust_abs); !hd_path.empty()) {
            if (auto hd_bank = audio::HdEngineBank::load_file(hd_path)) {
                if (!rev_hd_synth_) rev_hd_synth_ = std::make_shared<audio::HdEngineSynth>();
                rev_hd_synth_->set_bank(std::move(hd_bank));
                audio::HdAudioBus::instance().set_master_gain(
                    app.audio().voices().master_volume() * app.audio().voices().bus_gain(gt3r::VoiceBus::Effects) * 1.25f);
                rev_hd_aux_id_ = audio::HdAudioBus::instance().add(rev_hd_synth_);
            }
        }

        // Fall back to disc banks for this engine's sound_id if custom .engn hasn't been generated yet.
        if ((!eng_bank || !exh_bank) && app.vfs() && eng.sound_id > 0) {
            char sid[16];
            std::snprintf(sid, sizeof(sid), "%05d", int(eng.sound_id));
            if (!eng_bank) {
                if (auto d = app.vfs()->read(std::string("sound/engine/") + sid)) {
                    try { eng_bank = std::make_shared<gt3r::sound::EngineBank>(audio::parse_engine_bank(*d)); } catch (...) {}
                }
            }
            if (!exh_bank) {
                const char* var = eng.aspiration == "turbo" ? "sound/turbo0/" : "sound/normal0/";
                if (auto d = app.vfs()->read(std::string(var) + sid)) {
                    try { exh_bank = std::make_shared<gt3r::sound::EngineBank>(audio::parse_engine_bank(*d)); } catch (...) {}
                }
            }
        }

        if (!(rev_hd_synth_ && rev_hd_synth_->loaded()) && !eng_bank && !exh_bank) {
            status_ok_ = false;
            status_msg_ = "No sound bank available for " + eng.short_name;
            return;
        }
        if (!(rev_hd_synth_ && rev_hd_synth_->loaded())) {
            if (eng_bank) rev_eng_player_.set_bank(std::move(eng_bank));
            if (exh_bank) rev_exh_player_.set_bank(std::move(exh_bank));
            if (off_bank) rev_off_player_.set_bank(std::move(off_bank));
            else rev_off_player_.set_bank({});
        }

        // Start turbo spool loop only if not already baked into the .hdeng Assetto Corsa bank.
        const bool hd_baked_turbo = rev_hd_synth_ && rev_hd_synth_->loaded() && rev_hd_synth_->has_baked_turbo();
        if (!hd_baked_turbo && eng.aspiration == "turbo" && !rev_sounds_.turbo_abs.empty()) {
            try {
                const std::vector<s16> pcm = audio::read_recording(rev_sounds_.turbo_abs, 44100);
                rev_turbo_bank_ = audio::make_car_effect(pcm, true);
                if (rev_turbo_bank_ && rev_turbo_bank_->adpcm) {
                    gt3r::VoiceParams vp;
                    vp.data = rev_turbo_bank_->adpcm;
                    vp.pitch = 0x0C00;
                    vp.vol_l = vp.vol_r = 0;
                    vp.priority = 3;
                    rev_turbo_voice_ = app.audio().voices().key_on(vp);
                }
            } catch (...) {}
        }

        rev_active_ = true;
        rev_time_ = 0.0;
        rev_step_acc_ = 0.0;
        rev_rpm_ = eng.idle_rpm;
        rev_bov_fired_ = false;
        rev_pop_fired_ = false;
        rev_last_lim_pop_ = -1;
        rev_mixer_ = &app.audio().voices();
    }

    void step_rev_preview(App& app, double dt) {
        const swap::EngineSpec& eng = active_engine();
        const float idle = std::max(750.0f, eng.idle_rpm);
        const float redline = std::max(idle + 2500.0f, eng.max_rpm);
        rev_time_ += dt;

        // Realistic 4.6s workshop rev showcase:
        //   0.0 - 0.35s: settle at idle
        //   0.35 - 0.90s: quick throttle blip to 60% RPM
        //   0.90 - 1.35s: drop back to 30% RPM (mini pop)
        //   1.35 - 2.95s: full WOT scream straight to 100% redline!
        //   2.95 - 3.35s: rev-limiter bounce (97% <-> 100%)
        //   3.35 - 4.60s: throttle lift-off -> BOV STUTUTU + exhaust backfire crack -> drop to idle
        const double t = rev_time_;
        float target_rpm = idle;
        float load = 0.25f;
        if (t < 0.35) {
            target_rpm = idle;
            load = 0.28f;
        } else if (t < 0.90) {
            const float u = float((t - 0.35) / 0.55);
            target_rpm = idle + (redline - idle) * 0.58f * u;
            load = 0.85f;
        } else if (t < 1.35) {
            const float u = float((t - 0.90) / 0.45);
            target_rpm = idle + (redline - idle) * (0.58f - 0.34f * u);
            load = 0.35f;
        } else if (t < 2.95) {
            const float u = float((t - 1.35) / 1.60);
            target_rpm = idle + (redline - idle) * (0.24f + 0.76f * std::pow(u, 0.88f));
            load = 1.0f;
        } else if (t < 3.45) {
            // Architecture-adaptive ignition-cut corte de giro (12/15/20 Hz + realistic RPM bounce!)
            const int cut_step = int((t - 2.95) * 60.0);
            const int period = redline <= 7050.0f ? 5 : redline > 8350.0f ? 3 : 4;
            const int on_f = period >= 5 ? 3 : 2;
            const bool cut_off = (cut_step % period) >= on_f;
            target_rpm = redline * (cut_off ? 0.976f : 1.008f);
            load = cut_off ? 0.14f : 1.06f;
            if (eng.aspiration == "turbo" && (cut_step % (period * 3)) == on_f && cut_step != rev_last_lim_pop_) {
                rev_last_lim_pop_ = cut_step;
                play_oneshot_wav(app.audio().voices(), rev_sounds_.backfire_abs, 0.38f);
            }
        } else if (t < 4.75) {
            const float u = float((t - 3.45) / 1.30);
            target_rpm = redline - (redline - idle) * std::pow(u, 0.72f);
            load = 0.04f;
            if (!rev_bov_fired_) {
                rev_bov_fired_ = true;
                if (eng.aspiration == "turbo") play_oneshot_wav(app.audio().voices(), rev_sounds_.blow_off_abs, 0.58f);
            }
            if (!rev_pop_fired_ && t > 3.60 && eng.aspiration == "turbo") {
                rev_pop_fired_ = true;
                play_oneshot_wav(app.audio().voices(), rev_sounds_.backfire2_abs.empty() ? rev_sounds_.backfire_abs : rev_sounds_.backfire2_abs, 0.34f);
            }
        } else {
            stop_rev_preview(&app.audio().voices());
            return;
        }

        rev_rpm_ = target_rpm;
        rev_step_acc_ += dt;
        constexpr double kStep = 1.0 / 60.0;
        while (rev_step_acc_ >= kStep) {
            rev_step_acc_ -= kStep;
            const float L = std::clamp(load, 0.0f, 1.0f);
            constexpr float kHalfPi = 1.5707963267948966f;
            const float g_on = std::sin(kHalfPi * L);
            const float g_off = std::cos(kHalfPi * L);
            const float rpm_frac = std::clamp((rev_rpm_ - idle) / std::max(1000.0f, redline - idle), 0.0f, 1.0f);
            const float off_gate = std::clamp((rpm_frac - 0.12f) / 0.28f, 0.0f, 1.0f);
            const float idle_hold = (1.0f - off_gate) * 0.46f;
            const s16 eng_vol = s16(std::clamp(int(std::lround((0.40f + 0.55f * g_on) * 0x2600)), 0, 0x3FFF));
            const s16 exh_vol = s16(std::clamp(int(std::lround((idle_hold * g_off + 1.02f * g_on + 0.06f * g_off * off_gate) * 0x3400)), 0, 0x3FFF));
            const s16 off_vol = s16(std::clamp(int(std::lround((0.76f * g_off * off_gate) * 0x3400)), 0, 0x3FFF));
            if (rev_hd_synth_ && rev_hd_synth_->loaded()) {
                const bool in_lim = (t >= 2.95 && t < 3.45);
                audio::HdEngineState hs;
                hs.live = true;
                // Feed steady redline + full throttle during rev-limiter so HdEngineSynth runs its clean
                // sample-exact ignition cut without colliding with the legacy 60 Hz load toggle.
                hs.rpm = in_lim ? redline : rev_rpm_;
                hs.throttle = in_lim ? 1.0f : std::clamp(load, 0.0f, 1.0f);
                hs.redline_rpm = redline;
                hs.rev_limiter = in_lim;
                hs.in_car = false;
                hs.doppler = 1.0f;
                hs.gain_l = hs.gain_r = 0.72f;
                rev_hd_synth_->set_state(hs);
            } else {
                if (rev_eng_player_.loaded()) {
                    rev_eng_player_.input().rpm = int(rev_rpm_);
                    rev_eng_player_.input().left = rev_eng_player_.input().right = eng_vol;
                    rev_eng_player_.input().dry = false;
                    rev_eng_player_.step(&app.audio().voices());
                }
                if (rev_exh_player_.loaded()) {
                    rev_exh_player_.input().rpm = int(rev_rpm_);
                    rev_exh_player_.input().left = rev_exh_player_.input().right = exh_vol;
                    rev_exh_player_.input().dry = false;
                    rev_exh_player_.step(&app.audio().voices());
                }
                if (rev_off_player_.loaded()) {
                    rev_off_player_.input().rpm = int(rev_rpm_);
                    rev_off_player_.input().left = rev_off_player_.input().right = off_vol;
                    rev_off_player_.input().dry = false;
                    rev_off_player_.step(&app.audio().voices());
                }
            }
            if (rev_turbo_voice_.valid()) {
                const float boost_frac = std::clamp((rev_rpm_ - idle) / std::max(1000.0f, redline - idle), 0.0f, 1.0f) * load;
                const u16 pitch = u16(std::clamp(int(0x0B00 + boost_frac * 0x1600), 0x0800, 0x2800));
                const s16 tvol = s16(std::clamp(int(boost_frac * boost_frac * 0x2000), 0, 0x2800));
                app.audio().voices().set_pitch(rev_turbo_voice_, pitch);
                app.audio().voices().set_volume(rev_turbo_voice_, tvol, tvol);
            }
        }
    }

    void stop_rev_preview(gt3r::VoiceMixer* voices = nullptr) {
        if (rev_hd_aux_id_ != 0) {
            audio::HdAudioBus::instance().remove(rev_hd_aux_id_);
            rev_hd_aux_id_ = 0;
        }
        gt3r::VoiceMixer* m = voices ? voices : rev_mixer_;
        if (m) {
            rev_eng_player_.stop(*m);
            rev_exh_player_.stop(*m);
            rev_off_player_.stop(*m);
            if (rev_turbo_voice_.valid()) m->stop(rev_turbo_voice_);
        }
        if (rev_hd_synth_) {
            rev_hd_synth_->silence();
            rev_hd_synth_->set_bank({});
        }
        rev_turbo_voice_ = {};
        rev_turbo_bank_.reset();
        rev_active_ = false;
        rev_time_ = 0.0;
        rev_step_acc_ = 0.0;
    }

    void frame_active_view() {
        if (stand_mode_ && !engine_stand_model_.meshes.empty()) {
            camera_.frame(engine_stand_model_.bounds_min, engine_stand_model_.bounds_max);
            camera_.yaw = debug_yaw_.value_or(0.62f);
            camera_.pitch = debug_pitch_.value_or(0.32f);
            camera_.distance *= debug_zoom_.value_or(0.95f);
        } else if (!hood_split_.body.meshes.empty()) {
            camera_.frame(hood_split_.body.bounds_min, hood_split_.body.bounds_max);
            // Front-three-quarter angle facing the nose (-Z) so the open hood & engine bay shine!
            camera_.yaw = debug_yaw_.value_or(2.55f);
            camera_.pitch = debug_pitch_.value_or(0.34f);
            camera_.distance *= debug_zoom_.value_or(0.92f);
        }
    }

    void render_viewport(App& app, Ui& ui, const gt3r::UiRect& area) {
        const SDL_FRect vr{area.x, area.y, area.w, area.h};
        if (!view_ || !app.gpu()) {
            ui.fill(vr.x, vr.y, vr.w, vr.h, ui.palette().panel);
            ui.label(gt3r::inset(area, 12), "3D rendering unavailable", 16, ui.palette().muted, 0.5f);
            return;
        }

        std::vector<render::DrawItem> draw;
        if (stand_mode_) {
            if (engine_stand_gpu_) {
                render::DrawItem eng_item;
                eng_item.model = engine_stand_gpu_.get();
                eng_item.lod = -1;
                draw.push_back(eng_item);
            }
            if (grid_stand_gpu_) {
                render::DrawItem g;
                g.model = grid_stand_gpu_.get();
                g.lod = -1;
                g.helper = true;
                draw.push_back(g);
            }
        } else {
            if (grid_car_gpu_) {
                render::DrawItem g;
                g.model = grid_car_gpu_.get();
                g.lod = -1;
                g.helper = true;
                draw.push_back(g);
            }
            // Draw the swapped 3D engine inside the bay whenever hood is opening/open!
            if (engine_bay_gpu_ && hood_anim_ > 0.02f) {
                render::DrawItem eng_item;
                eng_item.model = engine_bay_gpu_.get();
                eng_item.transform = bay_xform_;
                eng_item.lod = -1;
                draw.push_back(eng_item);
            }
            // Draw the car body (solid when closed or when car has a real openable hood;
            // smoothly fades to translucent X-Ray cutaway when inspecting a welded-hood bay!).
            if (car_body_gpu_) {
                render::DrawItem body_item;
                body_item.model = car_body_gpu_.get();
                body_item.lod = 0;
                if (!hood_split_.has_hood && hood_anim_ > 0.01f) {
                    body_item.alpha = 1.0f - 0.70f * hood_anim_; // 1.0 -> 0.30 X-Ray cutaway
                }
                draw.push_back(body_item);
            }
            // Draw separated animated hood rotating smoothly around its rear cowl hinge!
            if (car_hood_gpu_) {
                render::DrawItem hood_item;
                hood_item.model = car_hood_gpu_.get();
                hood_item.transform = swap::hood_open_transform(hood_split_.hinge, hood_anim_);
                hood_item.lod = 0;
                draw.push_back(hood_item);
            }
        }

        if (!draw.empty()) {
            view_->draw(ui.renderer(), vr, camera_, draw, options_);
        } else {
            ui.fill(vr.x, vr.y, vr.w, vr.h, ui.palette().panel);
            ui.label(gt3r::inset(area, 12), car_error_.empty() ? "Loading 3D preview..." : car_error_,
                     15, car_error_.empty() ? ui.palette().muted : colors::kBad, 0.5f);
        }

        // Top-left engine badge inside the 3D viewport (+ live RPM Tachometer bar when revving!).
        const swap::EngineSpec& eng = active_engine();
        const float top_h = rev_active_ ? 56.0f : 44.0f;
        ui.fill(vr.x, vr.y, vr.w, top_h, Color{10, 12, 16, 178});
        char title_line[160];
        std::snprintf(title_line, sizeof(title_line), "%s  —  %.0f HP  |  %.0f Nm  |  %.0f RPM",
                      eng.name.c_str(), double(eng.power_hp), double(eng.torque_nm), double(eng.max_rpm));
        ui.label({vr.x + 10.0f, vr.y + 2.0f, vr.w - 20.0f, 20.0f}, title_line, 14, ui.palette().ink);
        ui.label({vr.x + 10.0f, vr.y + 21.0f, vr.w - 20.0f, 20.0f}, eng.origin, 12, ui.palette().muted);
        if (rev_active_) {
            const float frac = std::clamp(rev_rpm_ / std::max(1000.0f, eng.max_rpm), 0.0f, 1.0f);
            const float bar_x = vr.x + 10.0f, bar_y = vr.y + 42.0f, bar_w = vr.w - 92.0f, bar_h = 8.0f;
            ui.fill(bar_x, bar_y, bar_w, bar_h, Color{36, 40, 48, 220});
            const Color fill_col = frac > 0.88f ? Color{235, 54, 48, 255}
                                 : frac > 0.65f ? Color{242, 168, 42, 255}
                                                : Color{64, 212, 132, 255};
            ui.fill(bar_x, bar_y, bar_w * frac, bar_h, fill_col);
            char rpm_txt[32];
            std::snprintf(rpm_txt, sizeof(rpm_txt), "%4d RPM", int(rev_rpm_));
            ui.label({bar_x + bar_w + 6.0f, vr.y + 38.0f, 76.0f, 16.0f}, rpm_txt, 12, ui.palette().ink);
        }

        // Bottom status strip inside the 3D viewport.
        const float bar_h = status_msg_.empty() ? 24.0f : 44.0f;
        const float by = vr.y + vr.h - bar_h;
        ui.fill(vr.x, by, vr.w, bar_h, Color{10, 12, 16, 188});

        if (!status_msg_.empty()) {
            ui.label({vr.x + 10.0f, by + 2.0f, vr.w - 20.0f, 20.0f}, status_msg_, 13,
                     status_ok_ ? Color{108, 232, 138, 255} : colors::kBad);
        }
        const std::string mode_info = stand_mode_
            ? "360 Engine Stand  |  Drag or Right Stick to inspect"
            : hood_split_.has_hood
                ? (hood_open_ ? "Hood: OPEN (Real Animated Mesh)  |  Swapped 3D engine installed"
                              : "Hood: CLOSED  |  Press [Square] or 'Open Hood' to pop the hood")
                : (hood_open_ ? "Engine Bay: X-RAY CUTAWAY  |  Press [Select] for 360 Engine Stand"
                              : "Press [Square] for X-Ray Engine Bay  |  [Select] for 360 Engine Stand");
        ui.label({vr.x + 10.0f, by + (status_msg_.empty() ? 2.0f : 22.0f), vr.w - 20.0f, 20.0f},
                 mode_info, 12, ui.palette().muted);
    }

    std::shared_ptr<CarCatalog> cars_;
    std::vector<swap::EngineSpec> engines_;
    std::vector<swap::InstalledSwap> installed_;
    u32 mods_gen_ = 0;

    PickedCar car_{};
    int base_weight_kg_ = 0;
    std::string base_power_text_;
    size_t engine_idx_ = 0;
    swap::DriveChoice drive_ = swap::DriveChoice::Original;
    swap::GearboxChoice gearbox_ = swap::GearboxChoice::EngineDefault;

    bool manage_mode_ = false;
    bool stand_mode_ = false;
    bool hood_open_ = false;
    float hood_anim_ = 0.0f;
    bool car_dirty_ = true;
    bool engine_dirty_ = true;

    bool status_ok_ = true;
    std::string status_msg_;
    std::string error_;
    std::string car_error_;

    bool debug_auto_install_ = false;
    std::optional<float> debug_yaw_, debug_pitch_, debug_zoom_;

    PageRows rows_;
    PageQuestion question_;
    gt3r::HitList buttons_;
    gt3r::UiRect view_box_{};

    swap::HoodSplitResult hood_split_;
    scene::Model engine_bay_model_, engine_stand_model_;
    render::Mat4 bay_xform_;

    render::OrbitCamera camera_;
    render::DrawOptions options_;
    std::unique_ptr<render::View3D> view_;
    std::unique_ptr<render::GpuModel> car_body_gpu_, car_hood_gpu_;
    std::unique_ptr<render::GpuModel> engine_bay_gpu_, engine_stand_gpu_;
    std::unique_ptr<render::GpuModel> grid_car_gpu_, grid_stand_gpu_;

    // Live workshop Rev Engine audio preview state.
    std::optional<TuneShopSwapContext> tune_shop_;
    bool rev_active_ = false;
    bool rev_bov_fired_ = false;
    bool rev_pop_fired_ = false;
    int rev_last_lim_pop_ = -1;
    double rev_time_ = 0.0;
    double rev_step_acc_ = 0.0;
    float rev_rpm_ = 900.0f;
    swap::EngineSoundPaths rev_sounds_;
    audio::LayerPlayer rev_eng_player_;
    audio::LayerPlayer rev_exh_player_;
    audio::LayerPlayer rev_off_player_;
    std::shared_ptr<audio::HdEngineSynth> rev_hd_synth_;
    u32 rev_hd_aux_id_ = 0;
    audio::EffectBank rev_turbo_bank_;
    gt3r::VoiceId rev_turbo_voice_;
    gt3r::VoiceMixer* rev_mixer_ = nullptr;
};

} // namespace

std::unique_ptr<Screen> make_engine_swap_screen(App& app, std::optional<TuneShopSwapContext> tune_shop) {
    return std::make_unique<EngineSwapScreen>(app, std::move(tune_shop));
}

} // namespace gt4r
