#include "gt4r/swap/engine_model.h"

#include "base/config.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace gt4r::swap {

namespace scene = gt3r::scene;
namespace render = gt3r::render;

namespace {

constexpr float kPi = 3.14159265358979323846f;

u32 pack_rgba(u8 r, u8 g, u8 b, u8 a = 255) {
    return u32(r) | (u32(g) << 8) | (u32(b) << 16) | (u32(a) << 24);
}

u32 scale_rgb(std::array<u8, 3> c, float factor) {
    auto clamp_c = [&](u8 v) { return u8(std::clamp(int(std::lround(float(v) * factor)), 0, 255)); };
    return pack_rgba(clamp_c(c[0]), clamp_c(c[1]), clamp_c(c[2]), 255);
}

scene::Material make_material(float spec, float shininess, float amb = 0.42f, float diff = 0.92f) {
    scene::Material m;
    m.valid = true;
    m.ambient[0] = m.ambient[1] = m.ambient[2] = amb;
    m.diffuse[0] = m.diffuse[1] = m.diffuse[2] = diff;
    m.specular[0] = m.specular[1] = m.specular[2] = spec;
    m.shininess = shininess;
    m.scale = 1.0f;
    return m;
}

struct PartBuilder {
    scene::Mesh mesh;

    explicit PartBuilder(std::string name) { mesh.name = std::move(name); }

    u32 begin_prim() const { return u32(mesh.indices.size()); }

    void end_prim(u32 start_idx, const scene::Material& mat, u32 flags = 0) {
        const u32 count = u32(mesh.indices.size()) - start_idx;
        if (count == 0) return;
        scene::Primitive p;
        p.first_index = start_idx;
        p.index_count = count;
        p.texture = -1;
        p.flags = flags;
        p.material = mat;
        mesh.primitives.push_back(p);
    }

    // Adds a solid box rotated by `xform` (centered at local origin with half-extents hx, hy, hz).
    void add_box(const render::Mat4& xform, float hx, float hy, float hz, u32 color) {
        struct Face {
            render::Vec3 n;
            render::Vec3 p[4];
        };
        const Face faces[6] = {
            {{0, 1, 0}, {{-hx, hy, -hz}, {-hx, hy, hz}, {hx, hy, hz}, {hx, hy, -hz}}},
            {{0, -1, 0}, {{-hx, -hy, hz}, {-hx, -hy, -hz}, {hx, -hy, -hz}, {hx, -hy, hz}}},
            {{1, 0, 0}, {{hx, -hy, -hz}, {hx, hy, -hz}, {hx, hy, hz}, {hx, -hy, hz}}},
            {{-1, 0, 0}, {{-hx, -hy, hz}, {-hx, hy, hz}, {-hx, hy, -hz}, {-hx, -hy, -hz}}},
            {{0, 0, 1}, {{-hx, -hy, hz}, {hx, -hy, hz}, {hx, hy, hz}, {-hx, hy, hz}}},
            {{0, 0, -1}, {{hx, -hy, -hz}, {-hx, -hy, -hz}, {-hx, hy, -hz}, {hx, hy, -hz}}},
        };
        const render::Mat4 nmat = render::normal_matrix_3x3(xform);
        for (const Face& f : faces) {
            const render::Vec3 wn = render::normalize(nmat.transform_point(f.n));
            const u32 base = u32(mesh.vertices.size());
            for (int i = 0; i < 4; ++i) {
                const render::Vec3 wp = xform.transform_point(f.p[i]);
                scene::Vertex v;
                v.pos[0] = wp.x;
                v.pos[1] = wp.y;
                v.pos[2] = wp.z;
                v.normal[0] = wn.x;
                v.normal[1] = wn.y;
                v.normal[2] = wn.z;
                v.color = color;
                mesh.vertices.push_back(v);
            }
            mesh.indices.push_back(base + 0);
            mesh.indices.push_back(base + 1);
            mesh.indices.push_back(base + 2);
            mesh.indices.push_back(base + 0);
            mesh.indices.push_back(base + 2);
            mesh.indices.push_back(base + 3);
        }
    }

    void add_box_at(float cx, float cy, float cz, float hx, float hy, float hz, u32 color) {
        add_box(render::translate({cx, cy, cz}), hx, hy, hz, color);
    }

    // Adds a closed cylinder along local Y from -half_h to +half_h, transformed by `xform`.
    void add_cylinder(const render::Mat4& xform, float r_bottom, float r_top, float half_h, int segs, u32 color) {
        const render::Mat4 nmat = render::normal_matrix_3x3(xform);
        const float slope = (r_bottom - r_top) / std::max(0.0001f, 2.0f * half_h);
        const u32 side_base = u32(mesh.vertices.size());
        for (int i = 0; i <= segs; ++i) {
            const float a = (float(i) / float(segs)) * 2.0f * kPi;
            const float ca = std::cos(a), sa = std::sin(a);
            const render::Vec3 ln = render::normalize({ca, slope, sa});
            const render::Vec3 wn = render::normalize(nmat.transform_point(ln));

            const render::Vec3 pb = xform.transform_point({r_bottom * ca, -half_h, r_bottom * sa});
            const render::Vec3 pt = xform.transform_point({r_top * ca, half_h, r_top * sa});

            scene::Vertex vb;
            vb.pos[0] = pb.x; vb.pos[1] = pb.y; vb.pos[2] = pb.z;
            vb.normal[0] = wn.x; vb.normal[1] = wn.y; vb.normal[2] = wn.z;
            vb.color = color;
            mesh.vertices.push_back(vb);

            scene::Vertex vt;
            vt.pos[0] = pt.x; vt.pos[1] = pt.y; vt.pos[2] = pt.z;
            vt.normal[0] = wn.x; vt.normal[1] = wn.y; vt.normal[2] = wn.z;
            vt.color = color;
            mesh.vertices.push_back(vt);
        }
        for (int i = 0; i < segs; ++i) {
            const u32 b0 = side_base + u32(i * 2);
            const u32 t0 = b0 + 1;
            const u32 b1 = b0 + 2;
            const u32 t1 = b0 + 3;
            mesh.indices.push_back(b0);
            mesh.indices.push_back(b1);
            mesh.indices.push_back(t1);
            mesh.indices.push_back(b0);
            mesh.indices.push_back(t1);
            mesh.indices.push_back(t0);
        }
        // Top & bottom caps.
        auto add_cap = [&](float y, float r, bool top) {
            if (r <= 1e-4f) return;
            const render::Vec3 wn = render::normalize(nmat.transform_point({0.0f, top ? 1.0f : -1.0f, 0.0f}));
            const render::Vec3 center = xform.transform_point({0.0f, y, 0.0f});
            const u32 cidx = u32(mesh.vertices.size());
            scene::Vertex vc;
            vc.pos[0] = center.x; vc.pos[1] = center.y; vc.pos[2] = center.z;
            vc.normal[0] = wn.x; vc.normal[1] = wn.y; vc.normal[2] = wn.z;
            vc.color = color;
            mesh.vertices.push_back(vc);
            for (int i = 0; i <= segs; ++i) {
                const float a = (float(i) / float(segs)) * 2.0f * kPi;
                const render::Vec3 p = xform.transform_point({r * std::cos(a), y, r * std::sin(a)});
                scene::Vertex v;
                v.pos[0] = p.x; v.pos[1] = p.y; v.pos[2] = p.z;
                v.normal[0] = wn.x; v.normal[1] = wn.y; v.normal[2] = wn.z;
                v.color = color;
                mesh.vertices.push_back(v);
            }
            for (int i = 0; i < segs; ++i) {
                const u32 v0 = cidx + 1 + u32(i);
                const u32 v1 = cidx + 1 + u32(i + 1);
                if (top) {
                    mesh.indices.push_back(cidx);
                    mesh.indices.push_back(v1);
                    mesh.indices.push_back(v0);
                } else {
                    mesh.indices.push_back(cidx);
                    mesh.indices.push_back(v0);
                    mesh.indices.push_back(v1);
                }
            }
        };
        add_cap(half_h, r_top, true);
        add_cap(-half_h, r_bottom, false);
    }

    // Adds a smooth curved tube (torus segment in the XY plane around local origin).
    void add_torus_arc(const render::Mat4& xform, float major_r, float minor_r, float a0, float a1,
                       int major_segs, int minor_segs, u32 color) {
        const render::Mat4 nmat = render::normal_matrix_3x3(xform);
        const u32 base = u32(mesh.vertices.size());
        for (int i = 0; i <= major_segs; ++i) {
            const float u = a0 + (a1 - a0) * (float(i) / float(major_segs));
            const float cu = std::cos(u), su = std::sin(u);
            for (int j = 0; j <= minor_segs; ++j) {
                const float v = (float(j) / float(minor_segs)) * 2.0f * kPi;
                const float cv = std::cos(v), sv = std::sin(v);
                const float rr = major_r + minor_r * cv;
                const render::Vec3 lp{rr * cu, rr * su, minor_r * sv};
                const render::Vec3 ln{cv * cu, cv * su, sv};
                const render::Vec3 wp = xform.transform_point(lp);
                const render::Vec3 wn = render::normalize(nmat.transform_point(ln));
                scene::Vertex vtx;
                vtx.pos[0] = wp.x; vtx.pos[1] = wp.y; vtx.pos[2] = wp.z;
                vtx.normal[0] = wn.x; vtx.normal[1] = wn.y; vtx.normal[2] = wn.z;
                vtx.color = color;
                mesh.vertices.push_back(vtx);
            }
        }
        const int ring = minor_segs + 1;
        for (int i = 0; i < major_segs; ++i) {
            for (int j = 0; j < minor_segs; ++j) {
                const u32 i00 = base + u32(i * ring + j);
                const u32 i10 = base + u32((i + 1) * ring + j);
                const u32 i01 = i00 + 1;
                const u32 i11 = i10 + 1;
                mesh.indices.push_back(i00);
                mesh.indices.push_back(i10);
                mesh.indices.push_back(i11);
                mesh.indices.push_back(i00);
                mesh.indices.push_back(i11);
                mesh.indices.push_back(i01);
            }
        }
    }

    // Adds a recognizable 3D snail turbocharger assembly (compressor snail + CHRA + turbine housing).
    void add_turbocharger(const render::Mat4& xform, float scale_f, u32 comp_col, u32 hot_col, u32 coupler_col,
                          const scene::Material& chrome_mat, const scene::Material& cast_mat) {
        const render::Mat4 S = xform * render::scale({scale_f, scale_f, scale_f});
        // Compressor snail (polished aluminum volute + front inlet bell)
        u32 p0 = begin_prim();
        add_torus_arc(S * render::translate({0.0f, 0.0f, -0.055f}), 0.068f, 0.036f, 0.0f, 2.0f * kPi, 14, 10, comp_col);
        add_cylinder(S * render::translate({0.0f, 0.0f, -0.075f}) * render::rotate_x(kPi * 0.5f),
                     0.044f, 0.036f, 0.032f, 12, comp_col);
        // Compressor outlet neck pointing up
        add_cylinder(S * render::translate({0.045f, 0.075f, -0.055f}), 0.024f, 0.024f, 0.045f, 10, comp_col);
        // Silicone coupler ring
        add_cylinder(S * render::translate({0.045f, 0.125f, -0.055f}), 0.027f, 0.027f, 0.022f, 10, coupler_col);
        end_prim(p0, chrome_mat);

        // Center cartridge (CHRA) + hot-side cast bronze/iron turbine snail + downpipe elbow
        p0 = begin_prim();
        add_cylinder(S * render::rotate_x(kPi * 0.5f), 0.036f, 0.036f, 0.045f, 12, pack_rgba(95, 92, 88));
        add_torus_arc(S * render::translate({0.0f, 0.0f, 0.055f}), 0.060f, 0.032f, 0.0f, 2.0f * kPi, 14, 10, hot_col);
        add_cylinder(S * render::translate({0.0f, -0.015f, 0.105f}) * render::rotate_x(kPi * 0.5f),
                     0.032f, 0.030f, 0.055f, 10, hot_col);
        end_prim(p0, cast_mat);
    }

    // Adds front timing pulleys + ribbed belt assembly at z = front_z.
    void add_front_pulleys(float front_z, float width_scale, const scene::Material& metal_mat, const scene::Material& rubber_mat) {
        u32 p0 = begin_prim();
        const u32 pulley_col = pack_rgba(62, 66, 74);
        const u32 hub_col = pack_rgba(190, 195, 205);
        // Crank pulley (bottom center)
        add_cylinder(render::translate({0.0f, -0.10f, front_z - 0.024f}) * render::rotate_x(kPi * 0.5f),
                     0.068f, 0.068f, 0.018f, 14, pulley_col);
        add_cylinder(render::translate({0.0f, -0.10f, front_z - 0.036f}) * render::rotate_x(kPi * 0.5f),
                     0.024f, 0.024f, 0.010f, 10, hub_col);
        // Alternator & water-pump pulleys
        add_cylinder(render::translate({0.105f * width_scale, 0.02f, front_z - 0.024f}) * render::rotate_x(kPi * 0.5f),
                     0.042f, 0.042f, 0.016f, 12, hub_col);
        add_cylinder(render::translate({-0.095f * width_scale, 0.03f, front_z - 0.024f}) * render::rotate_x(kPi * 0.5f),
                     0.038f, 0.038f, 0.016f, 12, pulley_col);
        end_prim(p0, metal_mat);

        // Serpentine belt loop bars
        p0 = begin_prim();
        const u32 belt_col = pack_rgba(26, 28, 32);
        add_box(render::translate({0.055f * width_scale, -0.04f, front_z - 0.024f}) * render::rotate_z(0.68f),
                0.008f, 0.085f, 0.012f, belt_col);
        add_box(render::translate({-0.050f * width_scale, -0.035f, front_z - 0.024f}) * render::rotate_z(-0.64f),
                0.008f, 0.085f, 0.012f, belt_col);
        add_box_at(0.005f, 0.045f, front_z - 0.024f, 0.10f * width_scale, 0.008f, 0.012f, belt_col);
        end_prim(p0, rubber_mat);
    }

    // Adds a workshop rolling engine stand under the block (when viewing on stand).
    void add_engine_stand(float block_rear_z, const scene::Material& paint_mat, const scene::Material& rubber_mat) {
        u32 p0 = begin_prim();
        const u32 stand_red = pack_rgba(185, 34, 34);
        const u32 steel = pack_rgba(52, 56, 64);
        const float floor_y = -0.58f;
        const float post_z = block_rear_z + 0.16f;
        // Rear mounting plate + upright column
        add_box_at(0.0f, -0.04f, block_rear_z + 0.05f, 0.12f, 0.12f, 0.02f, steel);
        add_cylinder(render::translate({0.0f, -0.04f, block_rear_z + 0.10f}) * render::rotate_x(kPi * 0.5f),
                     0.032f, 0.032f, 0.06f, 10, steel);
        add_box_at(0.0f, -0.31f, post_z, 0.036f, 0.28f, 0.036f, stand_red);
        // Gusset brace
        add_box(render::translate({0.0f, -0.44f, post_z - 0.08f}) * render::rotate_x(0.75f),
                0.022f, 0.14f, 0.022f, stand_red);
        // H-frame base legs
        add_box_at(0.0f, floor_y + 0.04f, post_z, 0.34f, 0.028f, 0.028f, stand_red);
        add_box_at(-0.28f, floor_y + 0.04f, -0.04f, 0.026f, 0.026f, 0.44f, stand_red);
        add_box_at(0.28f, floor_y + 0.04f, -0.04f, 0.026f, 0.026f, 0.44f, stand_red);
        end_prim(p0, paint_mat);

        // 4 caster wheels
        p0 = begin_prim();
        const u32 wheel_col = pack_rgba(30, 32, 36);
        const float cx[2] = {-0.28f, 0.28f};
        const float cz[2] = {-0.42f, post_z};
        for (float x : cx) {
            for (float z : cz) {
                add_cylinder(render::translate({x, floor_y + 0.02f, z}) * render::rotate_z(kPi * 0.5f),
                             0.032f, 0.032f, 0.014f, 10, wheel_col);
            }
        }
        end_prim(p0, rubber_mat);
    }
};

void compute_transformed_bounds(const scene::Model& model, float out_min[3], float out_max[3]) {
    bool any = false;
    for (int k = 0; k < 3; ++k) {
        out_min[k] = std::numeric_limits<float>::max();
        out_max[k] = std::numeric_limits<float>::lowest();
    }
    for (const scene::Mesh& m : model.meshes) {
        const render::Mat4 xf = render::Mat4::from(m.transform);
        for (const scene::Vertex& v : m.vertices) {
            const render::Vec3 p = xf.transform_point({v.pos[0], v.pos[1], v.pos[2]});
            const float c[3] = {p.x, p.y, p.z};
            for (int k = 0; k < 3; ++k) {
                out_min[k] = std::min(out_min[k], c[k]);
                out_max[k] = std::max(out_max[k], c[k]);
            }
            any = true;
        }
    }
    if (!any) {
        for (int k = 0; k < 3; ++k) out_min[k] = out_max[k] = 0.0f;
    }
}

} // namespace

bool is_hood_mesh_name(std::string_view name) {
    if (name.empty()) return false;
    const std::string l = gt3r::to_lower(name);
    // Exclude non-visual helper/collider/shadow nodes.
    if (l.find("dummy") != std::string::npos || l.find("shadow") != std::string::npos ||
        l.find("coll") != std::string::npos || l.find("under") != std::string::npos) {
        return false;
    }
    return l.find("bonnet") != std::string::npos || l.find("hood") != std::string::npos ||
           l.find("capo") != std::string::npos || l.find("cap\xc3\xb4") != std::string::npos;
}

HoodSplitResult split_car_hood(const scene::Model& car_model) {
    HoodSplitResult res;
    bool found = false;
    for (const scene::Mesh& m : car_model.meshes) {
        if (is_hood_mesh_name(m.name) && !m.vertices.empty()) {
            found = true;
            break;
        }
    }
    if (!found) {
        res.body = car_model;
        res.has_hood = false;
        return res;
    }

    res.body = scene::extract(car_model, [](const scene::Mesh& m) { return !is_hood_mesh_name(m.name); });
    res.hood = scene::extract(car_model, [](const scene::Mesh& m) { return is_hood_mesh_name(m.name); });
    res.has_hood = !res.hood.meshes.empty();

    if (res.has_hood) {
        compute_transformed_bounds(res.hood, res.hood_min, res.hood_max);
        // GT4 car coordinates: -Z = front bumper, +Z = windshield/rear, +Y = up.
        // Rear cowl hinge sits along the hood's +Z edge near its top.
        res.hinge.x = 0.5f * (res.hood_min[0] + res.hood_max[0]);
        res.hinge.y = res.hood_max[1] - 0.14f * std::max(0.0f, res.hood_max[1] - res.hood_min[1]);
        res.hinge.z = res.hood_max[2];
    }
    return res;
}

render::Mat4 hood_open_transform(const render::Vec3& hinge, float open_fraction) {
    const float t = std::clamp(open_fraction, 0.0f, 1.0f);
    if (t <= 1e-4f) return render::Mat4::identity();
    // Smooth ease-in-out cubic for natural hydraulic strut feel.
    const float ease = t * t * (3.0f - 2.0f * t);
    // +angle around +X lifts -Z (front nose of hood) upward toward +Y.
    const float angle_rad = ease * (52.0f * kPi / 180.0f);
    return render::translate(hinge) * render::rotate_x(angle_rad) * render::translate(-hinge);
}

render::Mat4 engine_bay_transform(const scene::Model& car_body,
                                  const HoodSplitResult& hood,
                                  const scene::Model& engine_model) {
    float cmin[3], cmax[3];
    compute_transformed_bounds(car_body, cmin, cmax);
    float emin[3], emax[3];
    compute_transformed_bounds(engine_model, emin, emax);

    const float eng_w = std::max(0.15f, emax[0] - emin[0]);
    const float eng_h = std::max(0.15f, emax[1] - emin[1]);
    const float eng_l = std::max(0.15f, emax[2] - emin[2]);
    const render::Vec3 eng_center{0.5f * (emin[0] + emax[0]), 0.5f * (emin[1] + emax[1]), 0.5f * (emin[2] + emax[2])};

    render::Vec3 bay_center;
    float bay_w = 0.72f, bay_h = 0.52f, bay_l = 0.85f;
    if (hood.has_hood) {
        const float hw = std::max(0.4f, hood.hood_max[0] - hood.hood_min[0]);
        const float hl = std::max(0.4f, hood.hood_max[2] - hood.hood_min[2]);
        bay_w = hw * 0.70f;
        bay_l = hl * 0.76f;
        bay_h = std::max(0.38f, (hood.hood_min[1] - cmin[1]) * 0.62f);
        bay_center.x = 0.5f * (hood.hood_min[0] + hood.hood_max[0]);
        bay_center.z = 0.5f * (hood.hood_min[2] + hood.hood_max[2]) + hl * 0.04f;
        bay_center.y = std::max(cmin[1] + 0.34f, hood.hood_min[1] - bay_h * 0.34f);
    } else {
        const float cw = std::max(1.2f, cmax[0] - cmin[0]);
        const float ch = std::max(0.9f, cmax[1] - cmin[1]);
        const float cl = std::max(2.5f, cmax[2] - cmin[2]);
        bay_w = cw * 0.44f;
        bay_h = ch * 0.36f;
        bay_l = cl * 0.22f;
        bay_center.x = 0.5f * (cmin[0] + cmax[0]);
        bay_center.z = cmin[2] + cl * 0.23f; // front engine bay near nose (-Z)
        bay_center.y = cmin[1] + ch * 0.40f;
    }

    const float s = std::clamp(std::min({bay_w / eng_w, bay_h / eng_h, bay_l / eng_l}), 0.45f, 1.15f);
    return render::translate(bay_center) * render::scale({s, s, s}) * render::translate(-eng_center);
}

scene::Model build_engine_model(const EngineSpec& spec, bool with_stand) {
    PartBuilder b("engine_" + spec.id);

    const scene::Material mat_cast = make_material(0.28f, 6.0f, 0.36f, 0.88f);
    const scene::Material mat_paint = make_material(0.65f, 16.0f, 0.42f, 0.96f);
    const scene::Material mat_chrome = make_material(0.95f, 16.0f, 0.48f, 0.98f);
    const scene::Material mat_rubber = make_material(0.08f, 4.0f, 0.32f, 0.80f);

    const u32 col_block = pack_rgba(148, 154, 162);
    const u32 col_head = pack_rgba(196, 202, 210);
    const u32 col_pan = pack_rgba(44, 48, 54);
    const u32 col_cover = pack_rgba(spec.cover_color[0], spec.cover_color[1], spec.cover_color[2]);
    const u32 col_cover_dark = scale_rgb(spec.cover_color, 0.65f);
    const u32 col_accent = pack_rgba(spec.accent_color[0], spec.accent_color[1], spec.accent_color[2]);
    const u32 col_chrome = pack_rgba(224, 228, 236);
    const u32 col_exhaust = pack_rgba(154, 114, 78);
    const u32 col_coupler = pack_rgba(32, 102, 212);
    const u32 col_coil = pack_rgba(34, 38, 44);
    const u32 col_filter = pack_rgba(192, 42, 48);

    float rear_z = 0.28f;

    if (spec.layout == EngineLayout::Inline4Turbo || spec.layout == EngineLayout::Inline4NA ||
        spec.layout == EngineLayout::Inline5Turbo || spec.layout == EngineLayout::Inline6TwinTurbo) {
        const int cyls = spec.layout == EngineLayout::Inline6TwinTurbo ? 6
                       : spec.layout == EngineLayout::Inline5Turbo ? 5 : 4;
        const bool is_turbo = spec.layout != EngineLayout::Inline4NA;
        const bool twin_turbo = spec.layout == EngineLayout::Inline6TwinTurbo;
        const float half_len = 0.105f + float(cyls) * 0.044f; // I4: 0.28, I5: 0.325, I6: 0.37
        rear_z = half_len;

        // 1. Oil pan + engine block + cylinder head + bellhousing flange
        u32 p0 = b.begin_prim();
        b.add_box_at(0.0f, -0.20f, 0.02f, 0.115f, 0.065f, half_len * 0.90f, col_pan);
        b.add_box_at(0.0f, -0.04f, 0.0f, 0.125f, 0.115f, half_len, col_block);
        b.add_box_at(0.0f, 0.11f, 0.0f, 0.138f, 0.058f, half_len * 0.98f, col_head);
        // Rear transmission flange ring
        b.add_cylinder(render::translate({0.0f, -0.06f, half_len + 0.015f}) * render::rotate_x(kPi * 0.5f),
                       0.145f, 0.135f, 0.018f, 16, col_block);
        // Front cam gear cover
        b.add_box_at(0.0f, 0.14f, -half_len - 0.016f, 0.125f, 0.085f, 0.018f, col_cover_dark);
        b.end_prim(p0, mat_cast);

        // 2. Sculpted DOHC Valve Cover (colored) + spark plug valley + oil filler cap
        p0 = b.begin_prim();
        b.add_box_at(-0.070f, 0.215f, 0.0f, 0.056f, 0.050f, half_len * 0.96f, col_cover);
        b.add_box_at(0.070f, 0.215f, 0.0f, 0.056f, 0.050f, half_len * 0.96f, col_cover);
        b.add_box_at(0.0f, 0.195f, 0.0f, 0.042f, 0.025f, half_len * 0.94f, col_cover_dark);
        // Oil filler cap
        b.add_cylinder(render::translate({-0.065f, 0.275f, -half_len * 0.62f}), 0.024f, 0.024f, 0.016f, 12, col_accent);
        b.end_prim(p0, mat_paint);

        // 3. Individual ignition coils in the center valley
        p0 = b.begin_prim();
        for (int i = 0; i < cyls; ++i) {
            const float frac = (float(i) + 0.5f) / float(cyls);
            const float cz = -half_len * 0.80f + frac * (half_len * 1.60f);
            b.add_box_at(0.0f, 0.232f, cz, 0.022f, 0.024f, 0.022f, col_coil);
        }
        b.end_prim(p0, mat_rubber);

        // 4. Intake side (-X): Plenum + runners (or 4 gleaming ITB velocity stacks for NA!)
        p0 = b.begin_prim();
        if (spec.layout == EngineLayout::Inline4NA) {
            for (int i = 0; i < cyls; ++i) {
                const float frac = (float(i) + 0.5f) / float(cyls);
                const float cz = -half_len * 0.78f + frac * (half_len * 1.56f);
                const render::Mat4 stack_xf = render::translate({-0.195f, 0.185f, cz}) * render::rotate_z(0.62f);
                b.add_cylinder(stack_xf, 0.024f, 0.036f, 0.068f, 12, col_chrome);
            }
            // Fuel rail
            b.add_cylinder(render::translate({-0.155f, 0.145f, 0.0f}) * render::rotate_x(kPi * 0.5f),
                           0.012f, 0.012f, half_len * 0.85f, 10, col_cover);
        } else {
            // Intake runners + big cast/polished surge tank plenum
            for (int i = 0; i < cyls; ++i) {
                const float frac = (float(i) + 0.5f) / float(cyls);
                const float cz = -half_len * 0.78f + frac * (half_len * 1.56f);
                b.add_cylinder(render::translate({-0.185f, 0.115f, cz}) * render::rotate_z(kPi * 0.45f),
                               0.022f, 0.022f, 0.065f, 10, col_head);
            }
            b.add_cylinder(render::translate({-0.245f, 0.105f, 0.0f}) * render::rotate_x(kPi * 0.5f),
                           0.056f, 0.052f, half_len * 0.84f, 14, col_chrome);
            // Throttle body & front silicone coupler
            b.add_cylinder(render::translate({-0.245f, 0.105f, -half_len * 0.84f - 0.035f}) * render::rotate_x(kPi * 0.5f),
                           0.036f, 0.036f, 0.035f, 12, col_accent);
            b.add_cylinder(render::translate({-0.245f, 0.105f, -half_len * 0.84f - 0.085f}) * render::rotate_x(kPi * 0.5f),
                           0.039f, 0.039f, 0.022f, 12, col_coupler);
            // Fuel rail along intake runners
            b.add_cylinder(render::translate({-0.160f, 0.165f, 0.0f}) * render::rotate_x(kPi * 0.5f),
                           0.012f, 0.012f, half_len * 0.82f, 10, col_cover);
        }
        b.end_prim(p0, mat_chrome);

        // 5. Exhaust header (+X) + Turbocharger(s) + Charge Pipe + Cone Filter
        p0 = b.begin_prim();
        for (int i = 0; i < cyls; ++i) {
            const float frac = (float(i) + 0.5f) / float(cyls);
            const float cz = -half_len * 0.78f + frac * (half_len * 1.56f);
            b.add_cylinder(render::translate({0.185f, 0.095f, cz}) * render::rotate_z(-1.15f),
                           0.019f, 0.019f, 0.068f, 10, col_exhaust);
        }
        // Collector log
        b.add_cylinder(render::translate({0.235f, 0.060f, 0.0f}) * render::rotate_x(kPi * 0.5f),
                       0.026f, 0.026f, half_len * 0.76f, 12, col_exhaust);
        b.end_prim(p0, mat_cast);

        if (is_turbo) {
            if (twin_turbo) {
                b.add_turbocharger(render::translate({0.275f, 0.085f, -0.145f}), 0.86f, col_chrome, col_exhaust, col_coupler, mat_chrome, mat_cast);
                b.add_turbocharger(render::translate({0.275f, 0.085f, 0.125f}), 0.86f, col_chrome, col_exhaust, col_coupler, mat_chrome, mat_cast);
                // Twin-turbo chrome crossover pipe across front
                p0 = b.begin_prim();
                b.add_cylinder(render::translate({0.03f, 0.185f, -half_len - 0.065f}) * render::rotate_z(kPi * 0.5f),
                               0.024f, 0.024f, 0.27f, 12, col_accent);
                b.end_prim(p0, mat_chrome);
            } else {
                b.add_turbocharger(render::translate({0.270f, 0.095f, -0.02f}), 1.05f, col_chrome, col_exhaust, col_coupler, mat_chrome, mat_cast);
                // Front charge pipe sweeping from turbo compressor over to intake side
                p0 = b.begin_prim();
                b.add_cylinder(render::translate({0.03f, 0.205f, -half_len - 0.055f}) * render::rotate_z(kPi * 0.5f),
                               0.024f, 0.024f, 0.26f, 12, col_accent);
                b.add_cylinder(render::translate({0.31f, 0.22f, -0.18f}) * render::rotate_x(kPi * 0.5f),
                               0.023f, 0.023f, 0.12f, 10, col_accent);
                b.end_prim(p0, mat_chrome);
            }
            // High-flow red cone air filter in front of turbo
            p0 = b.begin_prim();
            b.add_cylinder(render::translate({0.270f, 0.095f, -half_len + 0.02f}) * render::rotate_x(kPi * 0.5f),
                           0.056f, 0.038f, 0.058f, 14, col_filter);
            b.end_prim(p0, mat_paint);
        }

        b.add_front_pulleys(-half_len, 1.0f, mat_chrome, mat_rubber);

    } else if (spec.layout == EngineLayout::V8) {
        const float half_len = 0.295f;
        rear_z = half_len;

        // 1. V8 crank case + oil pan + 90-degree cylinder banks
        u32 p0 = b.begin_prim();
        b.add_box_at(0.0f, -0.19f, 0.0f, 0.135f, 0.055f, half_len * 0.92f, col_pan);
        b.add_box_at(0.0f, -0.06f, 0.0f, 0.145f, 0.090f, half_len, col_block);
        // Left & right angled cylinder banks (+45 / -45 deg)
        b.add_box(render::translate({-0.135f, 0.075f, 0.0f}) * render::rotate_z(0.74f), 0.085f, 0.115f, half_len * 0.96f, col_head);
        b.add_box(render::translate({0.135f, 0.075f, 0.0f}) * render::rotate_z(-0.74f), 0.085f, 0.115f, half_len * 0.96f, col_head);
        b.add_cylinder(render::translate({0.0f, -0.06f, half_len + 0.016f}) * render::rotate_x(kPi * 0.5f),
                       0.155f, 0.145f, 0.018f, 16, col_block);
        b.end_prim(p0, mat_cast);

        // 2. Dual V8 Valve Covers + central intake plenum
        p0 = b.begin_prim();
        b.add_box(render::translate({-0.205f, 0.145f, 0.0f}) * render::rotate_z(0.74f), 0.056f, 0.058f, half_len * 0.94f, col_cover);
        b.add_box(render::translate({0.205f, 0.145f, 0.0f}) * render::rotate_z(-0.74f), 0.056f, 0.058f, half_len * 0.94f, col_cover);
        // Center valley plenum / carbon airbox
        b.add_box_at(0.0f, 0.185f, 0.01f, 0.118f, 0.052f, half_len * 0.88f, col_cover_dark);
        // Accent twin fuel rails / M stripes on top
        b.add_cylinder(render::translate({-0.095f, 0.228f, 0.0f}) * render::rotate_x(kPi * 0.5f),
                       0.014f, 0.014f, half_len * 0.82f, 10, col_accent);
        b.add_cylinder(render::translate({0.095f, 0.228f, 0.0f}) * render::rotate_x(kPi * 0.5f),
                       0.014f, 0.014f, half_len * 0.82f, 10, col_accent);
        b.end_prim(p0, mat_paint);

        // 3. Front twin throttle intake snout + cone filter
        p0 = b.begin_prim();
        b.add_cylinder(render::translate({0.0f, 0.185f, -half_len - 0.035f}) * render::rotate_x(kPi * 0.5f),
                       0.045f, 0.042f, 0.048f, 14, col_chrome);
        b.end_prim(p0, mat_chrome);

        // 4. Dual 4-into-1 exhaust headers (both sides)
        p0 = b.begin_prim();
        for (int side : {-1, 1}) {
            const float sx = float(side);
            for (int i = 0; i < 4; ++i) {
                const float cz = -half_len * 0.72f + (float(i) + 0.5f) / 4.0f * (half_len * 1.44f);
                b.add_cylinder(render::translate({sx * 0.26f, 0.02f, cz}) * render::rotate_z(sx * -0.95f),
                               0.019f, 0.019f, 0.068f, 10, col_exhaust);
            }
            b.add_cylinder(render::translate({sx * 0.305f, -0.025f, 0.03f}) * render::rotate_x(kPi * 0.5f),
                           0.028f, 0.028f, half_len * 0.80f, 12, col_exhaust);
        }
        b.end_prim(p0, mat_cast);

        b.add_front_pulleys(-half_len, 1.25f, mat_chrome, mat_rubber);

    } else {
        // Boxer4Turbo (Subaru EJ20 STi)
        const float half_len = 0.225f;
        rear_z = half_len;

        // 1. Flat-4 horizontally opposed block + left/right flat cylinder heads
        u32 p0 = b.begin_prim();
        b.add_box_at(0.0f, -0.17f, 0.0f, 0.145f, 0.045f, half_len * 0.90f, col_pan);
        b.add_box_at(0.0f, -0.04f, 0.0f, 0.235f, 0.088f, half_len, col_block);
        b.add_box_at(-0.275f, -0.035f, 0.0f, 0.055f, 0.095f, half_len * 0.96f, col_head);
        b.add_box_at(0.275f, -0.035f, 0.0f, 0.055f, 0.095f, half_len * 0.96f, col_head);
        b.add_cylinder(render::translate({0.0f, -0.04f, half_len + 0.015f}) * render::rotate_x(kPi * 0.5f),
                       0.145f, 0.135f, 0.018f, 16, col_block);
        b.end_prim(p0, mat_cast);

        // 2. Outer boxer valve covers + iconic STi Pink/Red spider intake manifold on top
        p0 = b.begin_prim();
        b.add_box_at(-0.335f, -0.035f, 0.0f, 0.025f, 0.088f, half_len * 0.92f, col_coil);
        b.add_box_at(0.335f, -0.035f, 0.0f, 0.025f, 0.088f, half_len * 0.92f, col_coil);
        // STi Red/Pink intake plenum + 4 spider legs
        b.add_box_at(0.0f, 0.115f, -0.03f, 0.125f, 0.038f, 0.115f, col_cover);
        for (int side : {-1, 1}) {
            for (int r = 0; r < 2; ++r) {
                const float rz = r == 0 ? -0.085f : 0.065f;
                b.add_cylinder(render::translate({float(side) * 0.17f, 0.065f, rz}) * render::rotate_z(float(side) * -0.95f),
                               0.022f, 0.022f, 0.085f, 10, col_cover);
            }
        }
        b.end_prim(p0, mat_paint);

        // 3. Iconic Top-Mount Intercooler (TMIC) sitting behind intake plenum + BOV
        p0 = b.begin_prim();
        b.add_box_at(0.0f, 0.195f, 0.115f, 0.195f, 0.036f, 0.105f, col_chrome);
        b.add_box_at(-0.205f, 0.195f, 0.115f, 0.022f, 0.042f, 0.102f, col_accent);
        b.add_box_at(0.205f, 0.195f, 0.115f, 0.022f, 0.042f, 0.102f, col_accent);
        // Gold/Brass Blow-Off Valve
        b.add_cylinder(render::translate({0.145f, 0.255f, 0.055f}), 0.024f, 0.018f, 0.028f, 12, pack_rgba(220, 180, 52));
        b.end_prim(p0, mat_chrome);

        // 4. Rear-right twin-scroll turbocharger
        b.add_turbocharger(render::translate({0.185f, 0.085f, 0.165f}), 0.92f, col_chrome, col_exhaust, col_coupler, mat_chrome, mat_cast);

        b.add_front_pulleys(-half_len, 1.35f, mat_chrome, mat_rubber);
    }

    if (with_stand) {
        b.add_engine_stand(rear_z, mat_paint, mat_rubber);
    }

    scene::Model model;
    model.name = "engine_" + spec.id;
    model.meshes.push_back(std::move(b.mesh));
    model.compute_bounds();
    return model;
}

} // namespace gt4r::swap
