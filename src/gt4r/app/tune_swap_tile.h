#pragma once
// Native GT4 Tune Shop Engine Swap tile inside GTmodeProject::TuningApplyRoot (Engine category).
//
// Injects a native SelectBox item directly after Nitrous in the Engine tuning list, matching
// Polyphony Digital's 61x61 dark beveled tile + copper-orange technical silhouette icon and
// 270x127 silver technical PartsPict blueprint. Hover, D-pad/cursor navigation, Name, Price,
// ToolTip, and Accept/click all work natively inside GT4's own Tune Shop.

#include "formats/tex1.h"
#include "gt4r/base/types.h"
#include "gt4r/menu/runtime.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

namespace gt4r {

namespace tune_swap_art {

inline constexpr std::string_view kIconPath = "image/gtmode/tuneshop/icon/engine_swap.png";
inline constexpr std::string_view kPartsPath = "image/gtmode/tuneshop/parts/engine_swap.png";

struct Color4f {
    float r = 0, g = 0, b = 0, a = 0;
};

inline float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

inline float smoothstep(float e0, float e1, float x) {
    const float t = clamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

inline float sd_box(float px, float py, float cx, float cy, float hx, float hy, float r = 0.0f) {
    const float dx = std::fabs(px - cx) - (hx - r);
    const float dy = std::fabs(py - cy) - (hy - r);
    const float ox = std::max(dx, 0.0f), oy = std::max(dy, 0.0f);
    return std::sqrt(ox * ox + oy * oy) + std::min(std::max(dx, dy), 0.0f) - r;
}

inline float sd_circle(float px, float py, float cx, float cy, float r) {
    const float dx = px - cx, dy = py - cy;
    return std::sqrt(dx * dx + dy * dy) - r;
}

inline float sd_segment(float px, float py, float ax, float ay, float bx, float by, float r) {
    const float pax = px - ax, pay = py - ay;
    const float bax = bx - ax, bay = by - ay;
    const float denom = bax * bax + bay * bay;
    const float h = denom > 1e-6f ? clamp01((pax * bax + pay * bay) / denom) : 0.0f;
    const float dx = pax - bax * h, dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy) - r;
}

inline float sd_triangle(float px, float py, float ax, float ay, float bx, float by, float cx, float cy) {
    auto edge = [](float x, float y, float x0, float y0, float x1, float y1) {
        return (x - x0) * (y1 - y0) - (y - y0) * (x1 - x0);
    };
    const float e0 = edge(px, py, ax, ay, bx, by);
    const float e1 = edge(px, py, bx, by, cx, cy);
    const float e2 = edge(px, py, cx, cy, ax, ay);
    const bool inside = (e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0);
    const float d0 = sd_segment(px, py, ax, ay, bx, by, 0.0f);
    const float d1 = sd_segment(px, py, bx, by, cx, cy, 0.0f);
    const float d2 = sd_segment(px, py, cx, cy, ax, ay, 0.0f);
    const float d = std::min({d0, d1, d2});
    return inside ? -d : d;
}

// Signed distance to a circular arc centered at (cx, cy), radius R, half-thickness th,
// spanning angles [a0, a1] radians (a0 < a1, with standard atan2 range wrapped cleanly).
inline float sd_arc(float px, float py, float cx, float cy, float R, float a0, float a1, float th) {
    const float dx = px - cx, dy = py - cy;
    float ang = std::atan2(dy, dx);
    const float mid = 0.5f * (a0 + a1);
    const float half = 0.5f * (a1 - a0);
    constexpr float kPi = 3.14159265358979f;
    float diff = ang - mid;
    while (diff > kPi) diff -= 2.0f * kPi;
    while (diff < -kPi) diff += 2.0f * kPi;
    if (std::fabs(diff) <= half) {
        return std::fabs(std::sqrt(dx * dx + dy * dy) - R) - th;
    }
    const float ea = diff > 0 ? a1 : a0;
    const float ex = cx + R * std::cos(ea), ey = cy + R * std::sin(ea);
    return sd_circle(px, py, ex, ey, th);
}

// Engine block silhouette (normalized coords: x in [-1, 1], y in [-1, 1], y down).
// Crisp racing crate-engine side profile: DOHC valve cover, intake cap, main block,
// stepped oil pan, front pulley + timing belt cover, rear bellhousing/exhaust flange.
inline float sd_engine_silhouette(float x, float y) {
    // Top DOHC valve cover + oil cap
    float d = sd_box(x, y, -0.02f, -0.29f, 0.34f, 0.09f, 0.03f);
    d = std::min(d, sd_box(x, y, -0.14f, -0.39f, 0.14f, 0.045f, 0.015f)); // intake/cap boss
    d = std::min(d, sd_box(x, y, 0.17f, -0.38f, 0.10f, 0.04f, 0.015f));   // cam gear cover
    // Cylinder head & main block body
    d = std::min(d, sd_box(x, y, 0.00f, -0.03f, 0.39f, 0.21f, 0.04f));
    // Lower crankcase & stepped oil pan
    d = std::min(d, sd_box(x, y, 0.03f, 0.24f, 0.32f, 0.10f, 0.03f));
    d = std::min(d, sd_box(x, y, 0.10f, 0.34f, 0.20f, 0.06f, 0.025f));
    // Front crank pulley / belt drive nose (left)
    d = std::min(d, sd_box(x, y, -0.45f, 0.02f, 0.08f, 0.17f, 0.025f));
    d = std::min(d, sd_circle(x, y, -0.50f, 0.07f, 0.10f));
    // Rear flywheel / exhaust collector stub (right)
    d = std::min(d, sd_box(x, y, 0.44f, -0.02f, 0.09f, 0.15f, 0.025f));
    d = std::min(d, sd_box(x, y, 0.52f, -0.08f, 0.05f, 0.11f, 0.02f));
    return d;
}

// Dark cutout grooves inside the engine silhouette (gives authentic GT4 technical detail!).
inline float sd_engine_cutouts(float x, float y) {
    // Valve cover parting line
    float d = sd_box(x, y, -0.02f, -0.20f, 0.36f, 0.020f, 0.005f);
    // Oil pan parting seam
    d = std::min(d, sd_box(x, y, 0.02f, 0.17f, 0.34f, 0.020f, 0.005f));
    // 3 vertical cylinder/intake rib slots on block
    for (int i = -1; i <= 1; ++i) {
        d = std::min(d, sd_box(x, y, float(i) * 0.15f, -0.02f, 0.028f, 0.11f, 0.012f));
    }
    // Crank pulley hub hole
    d = std::min(d, sd_circle(x, y, -0.50f, 0.07f, 0.042f));
    return d;
}

// Twin curved swap arrows wrapping top-right and bottom-left of the engine — bold GT4 technical weight.
inline float sd_swap_arrows(float x, float y) {
    // Upper-left -> Upper-right curved arrow
    const float R = 0.78f;
    float d = sd_arc(x, y, 0.0f, 0.01f, R, -2.38f, -0.76f, 0.078f);
    const float a1 = -0.76f;
    const float tip1x = R * std::cos(a1 + 0.30f), tip1y = 0.01f + R * std::sin(a1 + 0.30f);
    const float b1ax = (R + 0.16f) * std::cos(a1 - 0.06f), b1ay = 0.01f + (R + 0.16f) * std::sin(a1 - 0.06f);
    const float b1bx = (R - 0.16f) * std::cos(a1 - 0.06f), b1by = 0.01f + (R - 0.16f) * std::sin(a1 - 0.06f);
    d = std::min(d, sd_triangle(x, y, tip1x, tip1y, b1ax, b1ay, b1bx, b1by));

    // Lower-right -> Lower-left curved arrow
    d = std::min(d, sd_arc(x, y, 0.0f, 0.01f, R, 0.76f, 2.38f, 0.078f));
    const float a2 = 2.38f;
    const float tip2x = R * std::cos(a2 + 0.30f), tip2y = 0.01f + R * std::sin(a2 + 0.30f);
    const float b2ax = (R + 0.16f) * std::cos(a2 - 0.06f), b2ay = 0.01f + (R + 0.16f) * std::sin(a2 - 0.06f);
    const float b2bx = (R - 0.16f) * std::cos(a2 - 0.06f), b2by = 0.01f + (R - 0.16f) * std::sin(a2 - 0.06f);
    d = std::min(d, sd_triangle(x, y, tip2x, tip2y, b2ax, b2ay, b2bx, b2by));
    return d;
}

inline u32 pack_rgba(float r, float g, float b, float a) {
    const u32 R = u32(std::lround(clamp01(r) * 255.0f));
    const u32 G = u32(std::lround(clamp01(g) * 255.0f));
    const u32 B = u32(std::lround(clamp01(b) * 255.0f));
    const u32 A = u32(std::lround(clamp01(a) * 255.0f));
    return R | (G << 8) | (B << 16) | (A << 24);
}

// 122x122 RGBA Tune Shop 61x61 icon — exact Polyphony Digital dark glossy tile + copper-orange icon.
inline const gt3r::Tex1::Image& icon_image() {
    static const gt3r::Tex1::Image img = [] {
        gt3r::Tex1::Image out;
        out.width = 122;
        out.height = 122;
        out.rgba.resize(size_t(out.width) * size_t(out.height), 0);

        constexpr int kSS = 3; // 3x3 supersampling for razor-clean edges
        for (u32 py = 0; py < out.height; ++py) {
            for (u32 px = 0; px < out.width; ++px) {
                float accR = 0, accG = 0, accB = 0, accA = 0;
                for (int sy = 0; sy < kSS; ++sy) {
                    for (int sx = 0; sx < kSS; ++sx) {
                        const float u = (float(px) + (float(sx) + 0.5f) / float(kSS)) / float(out.width);
                        const float v = (float(py) + (float(sy) + 0.5f) / float(kSS)) / float(out.height);

                        // Sharp 90-degree square GT4 Tune Shop tile + soft bottom drop shadow (exact match to Nitrous/Chip/NA tiles)
                        const float tx = u * 2.0f - 1.0f;
                        const float ty = v * 2.0f - 1.0f;
                        const float dTile = sd_box(tx, ty, 0.0f, -0.01f, 0.93f, 0.93f, 0.0f);
                        const float dShadow = sd_box(tx, ty, 0.02f, 0.04f, 0.93f, 0.93f, 0.02f);

                        float r = 0, g = 0, b = 0, a = 0;
                        if (dShadow < 0.08f) {
                            const float sh = (1.0f - smoothstep(-0.02f, 0.08f, dShadow)) * 0.62f;
                            a = sh;
                        }
                        if (dTile < 0.02f) {
                            const float mask = 1.0f - smoothstep(-0.012f, 0.012f, dTile);
                            // Authentic GT4 Tune Shop diagonal dark-to-slate gloss (pure black #050506 bottom-left -> #3C3C3F top-right!)
                            const float diag = clamp01(0.55f * u + 0.72f * (1.0f - v) - 0.12f);
                            const float gloss = diag * diag;
                            float br = (6.0f + 56.0f * gloss) / 255.0f;
                            float bg = (6.0f + 55.0f * gloss) / 255.0f;
                            float bb = (8.0f + 57.0f * gloss) / 255.0f;

                            r = br * mask + r * (1.0f - mask);
                            g = bg * mask + g * (1.0f - mask);
                            b = bb * mask + b * (1.0f - mask);
                            a = mask + a * (1.0f - mask);

                            // Bold foreground copper-orange icon filling ~84% of the tile (matching NA Tune / Chip / Nitrous density!)
                            const float ix = tx / 0.87f;
                            const float iy = (ty + 0.01f) / 0.87f;
                            const float dEng = sd_engine_silhouette(ix * 0.94f, iy * 0.94f);
                            const float dCut = sd_engine_cutouts(ix * 0.94f, iy * 0.94f);
                            const float dArr = sd_swap_arrows(ix, iy);
                            const float dEngFinal = std::max(dEng, -dCut);
                            const float dIcon = std::min(dEngFinal, dArr);

                            if (dIcon < 0.025f) {
                                const float imask = (1.0f - smoothstep(-0.016f, 0.016f, dIcon)) * mask;
                                // Exact GT4 Engine copper-orange #D87236 with subtle Polyphony top-right lift
                                const float shade = clamp01(0.45f + 0.30f * ix - 0.35f * iy);
                                const float orR = (198.0f + 30.0f * shade) / 255.0f;
                                const float orG = (98.0f + 24.0f * shade) / 255.0f;
                                const float orB = (46.0f + 16.0f * shade) / 255.0f;
                                const float edge = smoothstep(-0.042f, -0.004f, dIcon);
                                const float k = 1.0f - 0.18f * edge;
                                r = (orR * k) * imask + r * (1.0f - imask);
                                g = (orG * k) * imask + g * (1.0f - imask);
                                b = (orB * k) * imask + b * (1.0f - imask);
                            }
                        }

                        accR += r * a;
                        accG += g * a;
                        accB += b * a;
                        accA += a;
                    }
                }
                const float inv = 1.0f / float(kSS * kSS);
                const float fa = accA * inv;
                const float fr = fa > 1e-5f ? (accR * inv) / fa : 0.0f;
                const float fg = fa > 1e-5f ? (accG * inv) / fa : 0.0f;
                const float fb = fa > 1e-5f ? (accB * inv) / fa : 0.0f;
                out.rgba[size_t(py) * size_t(out.width) + size_t(px)] = pack_rgba(fr, fg, fb, fa);
            }
        }
        return out;
    }();
    return img;
}

// 540x254 RGBA PartsPict technical silver line-art illustration (270x127 in page units),
// matching the exact Polyphony Digital CAD silver-grey + crisp black ink style of GT4's Tune Shop.
inline const gt3r::Tex1::Image& parts_image() {
    static const gt3r::Tex1::Image img = [] {
        gt3r::Tex1::Image out;
        out.width = 540;
        out.height = 254;
        out.rgba.resize(size_t(out.width) * size_t(out.height), 0);

        constexpr int kSS = 2;
        const float aspect = float(out.width) / float(out.height); // ~2.126
        for (u32 py = 0; py < out.height; ++py) {
            for (u32 px = 0; px < out.width; ++px) {
                float accR = 0, accG = 0, accB = 0, accA = 0;
                for (int sy = 0; sy < kSS; ++sy) {
                    for (int sx = 0; sx < kSS; ++sx) {
                        const float u = (float(px) + (float(sx) + 0.5f) / float(kSS)) / float(out.width);
                        const float v = (float(py) + (float(sy) + 0.5f) / float(kSS)) / float(out.height);
                        // Center in aspect-corrected coords: y in [-1, 1], x in [-aspect, aspect]
                        const float x = (u * 2.0f - 1.0f) * aspect;
                        const float y = v * 2.0f - 1.0f;

                        // Engine silhouette centered nicely with swap arrows around it
                        const float ex = x * 1.15f;
                        const float ey = y * 1.15f;
                        const float dEng = sd_engine_silhouette(ex, ey);
                        const float dCut = sd_engine_cutouts(ex, ey);
                        const float dArr = sd_swap_arrows(x * 0.96f, y * 0.96f);

                        // Subtle 4-cylinder intake runner / turbo detail on right side of PartsPict
                        const float dShape = std::min(dEng, dArr);
                        float r = 0, g = 0, b = 0, a = 0;

                        // Crisp black ink outline + silver metallic CAD shading (matching GT4's pistons/rods!)
                        if (dShape < 0.045f) {
                            const float outer = 1.0f - smoothstep(0.022f, 0.042f, dShape);
                            const float fill = 1.0f - smoothstep(-0.012f, 0.008f, dShape);
                            const float cutInk = (dEng < 0.0f) ? (1.0f - smoothstep(-0.005f, 0.020f, dCut)) : 0.0f;

                            // Metallic silver gradient (bright top #E6E6EC -> mid #BEBEC6 -> lower #8E8E96)
                            const float shade = clamp01(0.55f - y * 0.42f - x * 0.08f);
                            float sr = (146.0f + 86.0f * shade) / 255.0f;
                            float sg = (146.0f + 86.0f * shade) / 255.0f;
                            float sb = (152.0f + 88.0f * shade) / 255.0f;
                            // Give the swap arrows a subtle warm brushed-silver contrast
                            if (dArr < dEng) {
                                sr = (182.0f + 56.0f * shade) / 255.0f;
                                sg = (150.0f + 44.0f * shade) / 255.0f;
                                sb = (128.0f + 36.0f * shade) / 255.0f;
                            }
                            const float ink = 18.0f / 255.0f;
                            const float fillMix = fill * (1.0f - cutInk);
                            r = sr * fillMix + ink * (1.0f - fillMix);
                            g = sg * fillMix + ink * (1.0f - fillMix);
                            b = sb * fillMix + ink * (1.0f - fillMix);
                            a = outer;
                        }

                        accR += r * a;
                        accG += g * a;
                        accB += b * a;
                        accA += a;
                    }
                }
                const float inv = 1.0f / float(kSS * kSS);
                const float fa = accA * inv;
                const float fr = fa > 1e-5f ? (accR * inv) / fa : 0.0f;
                const float fg = fa > 1e-5f ? (accG * inv) / fa : 0.0f;
                const float fb = fa > 1e-5f ? (accB * inv) / fa : 0.0f;
                out.rgba[size_t(py) * size_t(out.width) + size_t(px)] = pack_rgba(fr, fg, fb, fa);
            }
        }
        return out;
    }();
    return img;
}

} // namespace tune_swap_art

// Injects and manages the native Engine Swap icon tile inside GTmodeProject::TuningApplyRoot
// whenever the player is inside the Engine tuning category.
class TuneSwapTile {
public:
    static constexpr const char* kItemName = "EngineSwapItem";

    // Called every frame before input and before rendering (mirroring OptionsTiles::tidy).
    void tidy(menu::Runtime& rt) {
        menu::LiveWidget* page = engine_tuning_page(rt);
        if (!page) {
            last_page_ = nullptr;
            return;
        }
        const auto scroll = page->child("ScrollBox");
        const auto box = scroll ? scroll->child("SelectBox") : nullptr;
        if (!box || box->children.empty()) return;

        // Inject our EngineSwapItem once after TuningApplyRoot::onInitialize has populated SelectBox.
        std::shared_ptr<menu::LiveWidget> item = find_swap_item(*box);
        if (!item) {
            const auto hidden = page->child("hidden");
            const auto tmpl = hidden ? hidden->child("Item") : nullptr;
            if (!tmpl) return;

            int pict_idx = -1;
            if (const auto pict_tmpl = hidden->child("pict")) {
                if (const auto pp = page->child("PartsPict")) {
                    if (const auto frame = pp->child("frame")) {
                        auto pict = pict_tmpl->copy();
                        pict->rename("EngineSwapPict");
                        pict->set_property("image_path", script::Value::string(std::string(tune_swap_art::kPartsPath)));
                        pict->set_property("visible", script::Value::integer(0));
                        pict_idx = int(frame->children.size());
                        frame->append(pict);
                    }
                }
            }

            item = tmpl->copy();
            item->rename(kItemName);
            if (const auto bg = item->child("bg")) {
                bg->set_property("image_path", script::Value::string(std::string(tune_swap_art::kIconPath)));
                bg->set_property("visible", script::Value::integer(1));
            }
            hide_overlays(*item);
            if (const auto spec = item->child("Spec")) spec->set_property("visible", script::Value::integer(0));

            // Populate the exact attributes TuningApplyRoot's scripts read on focus & visiblity_refresh.
            set_extra(*item, "parts_type", script::Value::integer(12));
            set_extra(*item, "parts_category", script::Value::integer(1));
            set_extra(*item, "parts_name", script::Value::string("Engine Swap"));
            set_extra(*item, "price", script::Value::integer(18000));
            set_extra(*item, "index", script::Value::integer(pict_idx >= 0 ? pict_idx : 0));
            set_extra(*item, "exist", script::Value::integer(1));
            set_extra(*item, "have", script::Value::integer(0));
            set_extra(*item, "allowed", script::Value::integer(1));

            box->append(item);
            box->arrange();
            last_page_ = page;
        }

        // Always keep done/none/yet badges hidden even after GT4's visiblity_refresh runs.
        hide_overlays(*item);

        // When our Engine Swap tile is focused, keep Name, Price, PartsPict and ToolTip crisp.
        if (is_focused(rt, *box, *item)) {
            if (const auto name_c = page->child("Name"))
                if (const auto lbl = name_c->child("label"); lbl && lbl->data.text("text") != "Engine Swap")
                    lbl->set_property("text", script::Value::string("Engine Swap"));
            if (const auto price_c = page->child("Price"))
                if (const auto lbl = price_c->child("label"); lbl && lbl->data.text("text") != "Cr. 18,000+")
                    lbl->set_property("text", script::Value::string("Cr. 18,000+"));
            if (const auto pp = page->child("PartsPict")) {
                if (const auto frame = pp->child("frame")) {
                    for (const auto& c : frame->children) {
                        const bool is_ours = (c->name == "EngineSwapPict");
                        if (c->visible() != is_ours) c->set_property("visible", script::Value::integer(is_ours ? 1 : 0));
                    }
                }
            }
            // Update GT4's bottom scrolling ToolTip bar.
            const script::Value common = rt.vm().lookup("GTmodeProject::Common");
            if (common.kind == script::Kind::Module && common.p) {
                if (auto* cm = dynamic_cast<menu::LiveWidget*>(common.p.get())) {
                    if (const auto tt = cm->child("ToolTip")) {
                        if (const auto tip = tt->child("tip")) {
                            static const std::string kHelp =
                                "Engine Swap: Replace the factory powerplant with a complete custom swapped engine (12 engines available).";
                            if (tip->data.text("value") != kHelp) tip->set_property("value", script::Value::string(kHelp));
                        }
                    }
                }
            }
        }
    }

    // Intercepts Accept (Cross/Enter press or mouse click) on our Engine Swap tile before
    // TuningApplyRoot::ScrollBox::SelectBox::onActivate runs.
    bool take_accept(menu::Runtime& rt) const {
        menu::LiveWidget* page = engine_tuning_page(rt);
        if (!page) return false;
        const auto scroll = page->child("ScrollBox");
        const auto box = scroll ? scroll->child("SelectBox") : nullptr;
        if (!box) return false;
        const auto item = find_swap_item(*box);
        if (!item || !is_focused(rt, *box, *item)) return false;
        return rt.take_key(menu::Key::Accept);
    }

private:
    static menu::LiveWidget* engine_tuning_page(menu::Runtime& rt) {
        if (rt.finished() || !rt.project() || rt.project()->name() != "gtmode") return nullptr;
        menu::LiveWidget* page = rt.current_page();
        if (!page || page->name != "TuningApplyRoot") return nullptr;
        const auto& g = rt.game();
        if (g.riding_car < 0 || size_t(g.riding_car) >= g.garage.size() || !g.garage[size_t(g.riding_car)].used) return nullptr;
        const script::Value grp = rt.vm().lookup("GTmodeProject::TuningApplyRoot::current_group");
        if (grp.kind != script::Kind::String || grp.as_string() != "engine") return nullptr;
        return page;
    }

    static std::shared_ptr<menu::LiveWidget> find_swap_item(const menu::LiveWidget& box) {
        for (const auto& c : box.children)
            if (c && c->name == kItemName) return c;
        return nullptr;
    }

    static bool is_focused(menu::Runtime& rt, const menu::LiveWidget& box, const menu::LiveWidget& item) {
        const menu::LiveWidget* f = rt.focused();
        if (!f) return false;
        for (const menu::LiveWidget* p = f; p; p = p->parent_widget())
            if (p == &item) return true;
        if (f == &box) {
            int idx = 0;
            for (const auto& c : box.children) {
                if (c && c->visible()) {
                    if (c.get() == &item) return box.index() == idx;
                    ++idx;
                }
            }
        }
        return false;
    }

    static void hide_overlays(menu::LiveWidget& item) {
        for (const char* name : {"done", "none", "yet"})
            if (const auto c = item.child(name); c && c->visible()) c->set_property("visible", script::Value::integer(0));
    }

    static void set_extra(menu::LiveWidget& w, const char* name, script::Value val) {
        w.extras[name] = std::make_shared<script::Variable>(std::move(val));
    }

    const menu::LiveWidget* last_page_ = nullptr;
};

} // namespace gt4r
