#pragma once
// High-Definition 48 kHz Stereo Float Multi-Track Engine Synthesizer (.hdeng)
//
// Plays uncompressed 48 kHz 16-bit PCM multi-track engine banks ported directly from
// Assetto Corsa FMOD Studio (.bank / FSB5) sound mods, bypassing PS2 4-bit ADPCM:
//   - 4 independent engine banks: ExtOn, ExtOff, IntOn, IntOff
//   - Dedicated Limiter loop, Turbo spool, and Straight-Cut Gear Whine tracks
//   - Exact FMOD Studio 32-point RPM gain automation curves & autopitch rootRpm
//   - Per-sample RPM/load/view smoothing + 4-point Catmull-Rom cubic interpolation
//   - Per-sample 2-pole resonant State-Variable LPF tied to throttle opening & RPM
//   - Sample-exact ignition-cut rev limiter + stereo early-reflection track ambience

#include "base/file.h"
#include "base/log.h"
#include "gt4r/base/types.h"

#include <SDL3/SDL_audio.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace gt4r::audio {

enum class HdTrackBank : u32 {
    ExtOn = 0,
    ExtOff = 1,
    IntOn = 2,
    IntOff = 3,
    Limiter = 4,
    Turbo = 5,
    Whine = 6,
};

struct HdEngineTrack {
    HdTrackBank bank = HdTrackBank::ExtOn;
    u32 channels = 1; // 1 = mono, 2 = stereo interleaved
    u32 sample_offset = 0; // offset in s16 samples into pcm[]
    u32 sample_frames = 0; // loop length in frames
    float root_rpm = 4000.0f;
    float min_rpm = 0.0f;
    float max_rpm = 12000.0f;
    float base_gain = 1.0f;
    std::array<float, 32> gain_curve{};

    float eval_gain(float rpm) const {
        if (max_rpm <= min_rpm) return base_gain;
        const float t = (rpm - min_rpm) / (max_rpm - min_rpm);
        if (t < 0.0f || t > 1.0f) return 0.0f;
        const float idx = t * 31.0f;
        const int i0 = std::clamp(int(idx), 0, 30);
        const float frac = idx - float(i0);
        const float c = gain_curve[size_t(i0)] + frac * (gain_curve[size_t(i0 + 1)] - gain_curve[size_t(i0)]);
        return c * base_gain;
    }
};

struct HdEngineBank {
    u32 sample_rate = 48000;
    float idle_rpm = 950.0f;
    float redline_rpm = 7500.0f;
    float master_gain = 1.0f;
    u32 flags = 0; // bit 0: has_int, bit 1: has_ext_off, bit 2: has_limiter, bit 3: boosted, bit 4: baked_whine, bit 5: baked_turbo
    std::vector<HdEngineTrack> tracks;
    std::vector<s16> pcm;

    bool has_baked_whine() const { return (flags & 0x10u) != 0; }
    bool has_baked_turbo() const { return (flags & 0x20u) != 0; }

    bool has_bank(HdTrackBank b) const {
        for (const auto& t : tracks)
            if (t.bank == b && t.sample_frames > 4) return true;
        return false;
    }

    static std::shared_ptr<const HdEngineBank> load_file(const std::string& path) {
        try {
            const auto file = gt3r::File::open(path);
            if (!file || file->size() < 32 || file->size() > 96u * 1024u * 1024u) return {};
            const Bytes raw = file->read_at(0, size_t(file->size()));
            return parse(raw);
        } catch (const std::exception& e) {
            LOG_WARN("HD engine bank %s: %s", path.c_str(), e.what());
            return {};
        }
    }

    static std::shared_ptr<const HdEngineBank> parse(ByteSpan raw) {
        if (raw.size() < 32) return {};
        if (raw[0] != 'H' || raw[1] != 'D' || raw[2] != 'E' || raw[3] != 'N') return {};
        auto rd_u32 = [&](size_t off) -> u32 {
            u32 v = 0;
            std::memcpy(&v, raw.data() + off, 4);
            return v;
        };
        auto rd_f32 = [&](size_t off) -> float {
            float v = 0;
            std::memcpy(&v, raw.data() + off, 4);
            return v;
        };
        const u32 version = rd_u32(4);
        if (version != 1) return {};
        auto b = std::make_shared<HdEngineBank>();
        b->sample_rate = rd_u32(8);
        const u32 n_tracks = rd_u32(12);
        b->idle_rpm = rd_f32(16);
        b->redline_rpm = rd_f32(20);
        b->master_gain = rd_f32(24);
        b->flags = rd_u32(28);
        if (b->sample_rate < 16000 || b->sample_rate > 96000 || n_tracks == 0 || n_tracks > 96) return {};
        constexpr size_t kTrackBytes = 32 + 32 * 4; // 160 bytes per track
        const size_t pcm_byte_off = 32 + size_t(n_tracks) * kTrackBytes;
        if (pcm_byte_off >= raw.size()) return {};
        const size_t pcm_bytes = raw.size() - pcm_byte_off;
        const size_t pcm_samples = pcm_bytes / 2;
        b->pcm.resize(pcm_samples);
        std::memcpy(b->pcm.data(), raw.data() + pcm_byte_off, pcm_samples * 2);

        b->tracks.reserve(n_tracks);
        for (u32 i = 0; i < n_tracks; ++i) {
            const size_t o = 32 + size_t(i) * kTrackBytes;
            HdEngineTrack tr;
            tr.bank = HdTrackBank(rd_u32(o + 0));
            tr.channels = rd_u32(o + 4);
            const u32 byte_off = rd_u32(o + 8);
            tr.sample_frames = rd_u32(o + 12);
            tr.root_rpm = std::max(200.0f, rd_f32(o + 16));
            tr.min_rpm = rd_f32(o + 20);
            tr.max_rpm = rd_f32(o + 24);
            tr.base_gain = rd_f32(o + 28);
            for (int k = 0; k < 32; ++k) tr.gain_curve[size_t(k)] = rd_f32(o + 32 + size_t(k) * 4);
            if (tr.channels != 1 && tr.channels != 2) return {};
            tr.sample_offset = byte_off / 2;
            const u64 need = u64(tr.sample_offset) + u64(tr.sample_frames) * u64(tr.channels);
            if (tr.sample_frames < 8 || need > pcm_samples) return {};
            b->tracks.push_back(tr);
        }
        return b;
    }
};

struct HdEngineState {
    bool live = false;
    float rpm = 950.0f;
    float throttle = 0.0f;      // 0..1 driver throttle
    float redline_rpm = 7500.0f;
    bool rev_limiter = false;
    bool in_car = false;        // cockpit vs exterior view
    float doppler = 1.0f;
    float gain_l = 0.7f;        // spatialized left gain
    float gain_r = 0.7f;        // spatialized right gain
    float turbo_level = 0.0f;   // 0..1
    float turbo_pitch = 1.0f;   // playback rate
    float whine_level = 0.0f;   // 0..1
    float whine_pitch = 1.0f;   // playback rate
};

class HdEngineSynth {
public:
    static constexpr float kRate = 48000.0f;

    void set_bank(std::shared_ptr<const HdEngineBank> bank) {
        std::lock_guard lock(mutex_);
        bank_ = std::move(bank);
        phases_.assign(bank_ ? bank_->tracks.size() : 0, 0.0);
        // Decorrelate initial phases slightly so multi-layer tracks never stack a synchronized peak at t=0.
        for (size_t i = 0; i < phases_.size(); ++i) {
            if (bank_->tracks[i].sample_frames > 16)
                phases_[i] = std::fmod(double(i) * 0.3719 * double(bank_->tracks[i].sample_frames),
                                       double(bank_->tracks[i].sample_frames));
        }
        has_int_on_ = bank_ && bank_->has_bank(HdTrackBank::IntOn);
        has_int_off_ = bank_ && bank_->has_bank(HdTrackBank::IntOff);
        has_ext_off_ = bank_ && bank_->has_bank(HdTrackBank::ExtOff);
        has_limiter_ = bank_ && bank_->has_bank(HdTrackBank::Limiter);
        reset_dsp();
    }

    bool loaded() const {
        std::lock_guard lock(mutex_);
        return bank_ != nullptr;
    }

    bool has_baked_whine() const {
        std::lock_guard lock(mutex_);
        return bank_ && bank_->has_baked_whine();
    }

    bool has_baked_turbo() const {
        std::lock_guard lock(mutex_);
        return bank_ && bank_->has_baked_turbo();
    }

    void set_state(const HdEngineState& s) {
        std::lock_guard lock(mutex_);
        target_ = s;
    }

    void silence() {
        std::lock_guard lock(mutex_);
        target_.live = false;
        target_.gain_l = 0.0f;
        target_.gain_r = 0.0f;
    }

    // Audio-thread render callback: adds `frames` interleaved stereo float samples into `out`.
    void render(float* out, size_t frames, float global_scale) {
        std::shared_ptr<const HdEngineBank> bank;
        HdEngineState tgt;
        {
            std::lock_guard lock(mutex_);
            bank = bank_;
            tgt = target_;
        }
        if (!bank || global_scale <= 1e-5f) return;

        const float sr_ratio = float(bank->sample_rate) / kRate;
        const float redline = tgt.redline_rpm > 1000.0f ? tgt.redline_rpm : bank->redline_rpm;
        const float tgt_live = tgt.live ? 1.0f : 0.0f;
        const float tgt_int = tgt.in_car ? 1.0f : 0.0f;
        const float tgt_lim = (tgt.live && tgt.throttle > 0.32f &&
                               (tgt.rev_limiter || (tgt.rpm >= redline - 80.0f && tgt.throttle > 0.65f)))
                                  ? 1.0f
                                  : 0.0f;

        // Per-sample smoothing coefficients at 48 kHz (zero 60 Hz steps!)
        constexpr float kAlphaRpm = 0.0022f;      // ~9.5 ms smooth RPM tracking
        constexpr float kAlphaLoadUp = 0.0014f;   // ~15 ms crisp throttle tip-in
        constexpr float kAlphaLoadDn = 0.00045f;  // ~46 ms smooth vacuum release
        constexpr float kAlphaGain = 0.0018f;     // ~11 ms smooth spatial/live fade
        constexpr float kAlphaCam = 0.0008f;      // ~26 ms smooth cockpit<->chase crossfade
        constexpr float kAlphaLim = 0.0040f;

        const size_t n_tracks = std::min(bank->tracks.size(), phases_.size());
        const s16* pcm = bank->pcm.data();
        const float master = bank->master_gain * global_scale;

        // Cytomic TPT/ZDF 2-pole SVF coefficients (unconditionally stable up to Nyquist, zero warping/ringing!)
        const float cut_hz_target = [&] {
            const float rpm_u = std::clamp(cur_rpm_ / std::max(2500.0f, redline), 0.0f, 1.0f);
            // Exterior opens wide up to 18.5 kHz under WOT; off-throttle closes warmly; cockpit rolls off harsh highs.
            const float ext_hz = 2600.0f + 11200.0f * cur_load_ + 4500.0f * rpm_u;
            const float int_hz = 1900.0f + 6800.0f * cur_load_ + 3200.0f * rpm_u;
            return std::clamp(ext_hz * (1.0f - cur_int_) + int_hz * cur_int_, 1400.0f, 18500.0f);
        }();
        const float g_svf = std::tan(3.14159265f * cut_hz_target / kRate);
        constexpr float k_svf = 1.25f; // damping 1/Q (Q = 0.80 -> smooth musical roll-off, zero resonance ringing)
        const float a1_svf = 1.0f / (1.0f + g_svf * (g_svf + k_svf));
        const float a2_svf = g_svf * a1_svf;
        const float a3_svf = g_svf * a2_svf;

        // Ignition-cut limiter frequency scaled by redline (~13-18 Hz crisp motorsport stutter)
        const float lim_hz = redline <= 7000.0f ? 13.5f : redline >= 8500.0f ? 18.0f : 15.5f;
        const float lim_step = lim_hz / kRate;

        for (size_t n = 0; n < frames; ++n) {
            // Smooth per-sample parameters
            cur_live_ += kAlphaGain * (tgt_live - cur_live_);
            if (cur_live_ < 1e-4f && tgt_live == 0.0f) continue;

            cur_rpm_ += kAlphaRpm * (std::max(300.0f, tgt.rpm) - cur_rpm_);
            const float load_a = tgt.throttle > cur_load_ ? kAlphaLoadUp : kAlphaLoadDn;
            cur_load_ += load_a * (std::clamp(tgt.throttle, 0.0f, 1.0f) - cur_load_);
            cur_int_ += kAlphaCam * (tgt_int - cur_int_);
            cur_gl_ += kAlphaGain * (tgt.gain_l - cur_gl_);
            cur_gr_ += kAlphaGain * (tgt.gain_r - cur_gr_);
            cur_doppler_ += kAlphaGain * (std::clamp(tgt.doppler, 0.5f, 2.0f) - cur_doppler_);
            cur_lim_ += kAlphaLim * (tgt_lim - cur_lim_);

            // Sample-exact ignition-cut rev limiter modulation (if bank has no dedicated limiter stem,
            // or blended subtly on top of limiter stem for visceral firing-cut chop!)
            float lim_chop = 1.0f;
            float lim_rpm_mod = 1.0f;
            if (cur_lim_ > 0.01f) {
                lim_phase_ += lim_step;
                if (lim_phase_ >= 1.0f) lim_phase_ -= 1.0f;
                const bool fire = lim_phase_ < 0.48f;
                const float raw_gate = fire ? 1.12f : (has_limiter_ ? 0.35f : 0.14f);
                lim_gate_ += 0.018f * (raw_gate - lim_gate_); // ~1.2 ms de-click edge
                lim_chop = 1.0f + cur_lim_ * (lim_gate_ - 1.0f);
                lim_rpm_mod = 1.0f + cur_lim_ * (fire ? 0.008f : -0.022f);
            } else {
                lim_gate_ += 0.01f * (1.0f - lim_gate_);
            }

            const float eff_rpm = std::max(300.0f, cur_rpm_ * lim_rpm_mod);
            const float rpm_u = std::clamp(eff_rpm / std::max(2500.0f, redline), 0.0f, 1.08f);

            // Equal-power On-Load vs Off-Load crossfade (exact Assetto Corsa / FMOD behavior!)
            constexpr float kHalfPi = 1.5707963267948966f;
            const float w_on = std::sin(kHalfPi * cur_load_);
            const float w_off = std::cos(kHalfPi * cur_load_);
            // At idle (<16% redline), hold On-Load warm idle steady so the engine never drops silent.
            // Subtle 0.08x safety bleed on On-Load during coast prevents any digital silence dropout.
            const float off_gate = std::clamp((rpm_u - 0.14f) / 0.18f, 0.0f, 1.0f);
            const float ext_on_bleed = has_ext_off_ ? 0.08f : 0.55f;
            const float int_on_bleed = has_int_off_ ? 0.08f : 0.55f;
            const float ext_on_w = (1.0f - cur_int_) * (w_on + (1.0f - off_gate) * w_off * 0.78f + w_off * off_gate * ext_on_bleed);
            const float ext_off_w = (1.0f - cur_int_) * w_off * off_gate;
            const float int_on_w = has_int_on_
                                       ? cur_int_ * (w_on + (1.0f - off_gate) * w_off * 0.78f + w_off * off_gate * int_on_bleed)
                                       : 0.0f;
            const float int_off_w = has_int_off_ ? (cur_int_ * w_off * off_gate) : 0.0f;
            // If bank has no dedicated Int tracks, route Ext through cockpit filter cleanly!
            const float ext_fallback_int = has_int_on_ ? 0.0f : cur_int_;
            const float fin_ext_on = ext_on_w + ext_fallback_int * (w_on + (1.0f - off_gate) * w_off * 0.78f + w_off * off_gate * ext_on_bleed);
            const float fin_ext_off = ext_off_w + ext_fallback_int * w_off * off_gate;

            float sum_l = 0.0f, sum_r = 0.0f;
            for (size_t i = 0; i < n_tracks; ++i) {
                const HdEngineTrack& tr = bank->tracks[i];
                float g = 0.0f;
                float rate = 1.0f;
                switch (tr.bank) {
                case HdTrackBank::ExtOn:
                    g = fin_ext_on * tr.eval_gain(eff_rpm) * lim_chop;
                    rate = (eff_rpm / tr.root_rpm) * cur_doppler_;
                    break;
                case HdTrackBank::ExtOff:
                    g = fin_ext_off * tr.eval_gain(eff_rpm);
                    rate = (eff_rpm / tr.root_rpm) * cur_doppler_;
                    break;
                case HdTrackBank::IntOn:
                    g = int_on_w * tr.eval_gain(eff_rpm) * lim_chop;
                    rate = (eff_rpm / tr.root_rpm);
                    break;
                case HdTrackBank::IntOff:
                    g = int_off_w * tr.eval_gain(eff_rpm);
                    rate = (eff_rpm / tr.root_rpm);
                    break;
                case HdTrackBank::Limiter:
                    g = cur_lim_ * tr.base_gain * (1.0f - cur_int_ * 0.18f);
                    rate = std::clamp(eff_rpm / tr.root_rpm, 0.75f, 1.35f);
                    break;
                case HdTrackBank::Turbo:
                    g = tgt.turbo_level * tr.base_gain;
                    rate = std::clamp(tgt.turbo_pitch, 0.45f, 2.2f);
                    break;
                case HdTrackBank::Whine:
                    g = tgt.whine_level * tr.base_gain;
                    rate = std::clamp(tgt.whine_pitch * cur_doppler_, 0.35f, 2.8f);
                    break;
                }

                // Always advance phase smoothly for audible tracks (skip only dead tracks)
                if (g < 1e-4f) continue;
                const double len = double(tr.sample_frames);
                double ph = phases_[i];
                const double step = double(std::clamp(rate * sr_ratio, 0.15f, 4.0f));
                const u32 i1 = u32(ph);
                const float frac = float(ph - double(i1));
                const u32 N = tr.sample_frames;
                const u32 i0 = (i1 == 0 ? N - 1 : i1 - 1);
                const u32 i2 = (i1 + 1 >= N ? 0 : i1 + 1);
                const u32 i3 = (i2 + 1 >= N ? 0 : i2 + 1);

                auto catmull = [](float p0, float p1, float p2, float p3, float t) -> float {
                    const float a = -0.5f * p0 + 1.5f * p1 - 1.5f * p2 + 0.5f * p3;
                    const float b = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
                    const float c = -0.5f * p0 + 0.5f * p2;
                    return ((a * t + b) * t + c) * t + p1;
                };

                constexpr float kInv32768 = 1.0f / 32768.0f;
                if (tr.channels == 2) {
                    const s16* base = pcm + tr.sample_offset;
                    const float sl = catmull(base[i0 * 2], base[i1 * 2], base[i2 * 2], base[i3 * 2], frac) * kInv32768;
                    const float sr = catmull(base[i0 * 2 + 1], base[i1 * 2 + 1], base[i2 * 2 + 1], base[i3 * 2 + 1], frac) * kInv32768;
                    sum_l += sl * g;
                    sum_r += sr * g;
                } else {
                    const s16* base = pcm + tr.sample_offset;
                    const float s = catmull(base[i0], base[i1], base[i2], base[i3], frac) * kInv32768;
                    sum_l += s * g;
                    sum_r += s * g;
                }
                ph += step;
                if (ph >= len) ph -= len;
                phases_[i] = ph;
            }

            // Cytomic TPT/ZDF 2-pole dynamic Low-Pass Filter (zero Nyquist warping, opens crisply under WOT!)
            const float v3_l = sum_l - svf_l_lp_;
            const float v1_l = a1_svf * svf_l_bp_ + a2_svf * v3_l;
            const float v2_l = svf_l_lp_ + a2_svf * svf_l_bp_ + a3_svf * v3_l;
            svf_l_bp_ = 2.0f * v1_l - svf_l_bp_;
            svf_l_lp_ = 2.0f * v2_l - svf_l_lp_;

            const float v3_r = sum_r - svf_r_lp_;
            const float v1_r = a1_svf * svf_r_bp_ + a2_svf * v3_r;
            const float v2_r = svf_r_lp_ + a2_svf * svf_r_bp_ + a3_svf * v3_r;
            svf_r_bp_ = 2.0f * v1_r - svf_r_bp_;
            svf_r_lp_ = 2.0f * v2_r - svf_r_lp_;

            // Subtle analog saturation + near-redline harmonic bite under full throttle!
            const float drive = 1.0f + 0.30f * cur_load_ * (0.4f + 0.6f * rpm_u);
            const float sat_l = std::tanh(v2_l * drive) / std::tanh(drive);
            const float sat_r = std::tanh(v2_r * drive) / std::tanh(drive);

            // Stereo early-reflection exhaust/track space (11ms & 19ms crossed reflections -> Assetto Corsa width!)
            const float refl_l = amb_r_[(amb_pos_ + kAmbLen - 528) & (kAmbLen - 1)] * 0.14f +
                                 amb_l_[(amb_pos_ + kAmbLen - 912) & (kAmbLen - 1)] * 0.08f;
            const float refl_r = amb_l_[(amb_pos_ + kAmbLen - 612) & (kAmbLen - 1)] * 0.14f +
                                 amb_r_[(amb_pos_ + kAmbLen - 996) & (kAmbLen - 1)] * 0.08f;
            amb_l_[amb_pos_] = sat_l + refl_l * 0.25f;
            amb_r_[amb_pos_] = sat_r + refl_r * 0.25f;
            amb_pos_ = (amb_pos_ + 1) & (kAmbLen - 1);

            const float wet = 0.85f * (1.0f - cur_int_ * 0.45f);
            const float fin_l = (sat_l + refl_l * wet) * cur_gl_ * cur_live_ * master;
            const float fin_r = (sat_r + refl_r * wet) * cur_gr_ * cur_live_ * master;

            out[2 * n] += fin_l;
            out[2 * n + 1] += fin_r;
        }
    }

private:
    void reset_dsp() {
        cur_rpm_ = bank_ ? bank_->idle_rpm : 950.0f;
        cur_load_ = 0.0f;
        cur_int_ = 0.0f;
        cur_gl_ = cur_gr_ = 0.0f;
        cur_doppler_ = 1.0f;
        cur_live_ = 0.0f;
        cur_lim_ = 0.0f;
        lim_phase_ = 0.0f;
        lim_gate_ = 1.0f;
        svf_l_lp_ = svf_l_bp_ = svf_r_lp_ = svf_r_bp_ = 0.0f;
        amb_l_.fill(0.0f);
        amb_r_.fill(0.0f);
        amb_pos_ = 0;
    }

    mutable std::mutex mutex_;
    std::shared_ptr<const HdEngineBank> bank_;
    HdEngineState target_{};
    std::vector<double> phases_;
    bool has_int_on_ = false, has_int_off_ = false, has_ext_off_ = false, has_limiter_ = false;

    // Audio-thread DSP state
    float cur_rpm_ = 950.0f;
    float cur_load_ = 0.0f;
    float cur_int_ = 0.0f;
    float cur_gl_ = 0.0f, cur_gr_ = 0.0f;
    float cur_doppler_ = 1.0f;
    float cur_live_ = 0.0f;
    float cur_lim_ = 0.0f;
    float lim_phase_ = 0.0f;
    float lim_gate_ = 1.0f;
    float svf_l_lp_ = 0.0f, svf_l_bp_ = 0.0f;
    float svf_r_lp_ = 0.0f, svf_r_bp_ = 0.0f;
    static constexpr size_t kAmbLen = 2048; // power of 2 (~42 ms @ 48 kHz)
    std::array<float, kAmbLen> amb_l_{};
    std::array<float, kAmbLen> amb_r_{};
    size_t amb_pos_ = 0;
};

// Derive "<dir>/<id>.hdeng" from a mod engine/exhaust path such as "<dir>/<id>_engine.engn" or "<dir>/engine.engn".
inline std::string hd_bank_path_for(const std::string& mod_engine, const std::string& mod_exhaust) {
    const std::string& ref = !mod_exhaust.empty() ? mod_exhaust : mod_engine;
    if (ref.empty()) return {};
    const size_t dot = ref.rfind('.');
    if (dot == std::string::npos) return {};
    std::string stem = ref.substr(0, dot);
    for (const std::string_view suffix : {"_exhaust", "_engine"}) {
        if (stem.size() > suffix.size() && stem.compare(stem.size() - suffix.size(), suffix.size(), suffix) == 0) {
            stem.resize(stem.size() - suffix.size());
            return stem + ".hdeng";
        }
    }
    const size_t slash = ref.find_last_of("/\\");
    return (slash == std::string::npos ? std::string() : ref.substr(0, slash + 1)) + "engine.hdeng";
}

// Self-contained 48 kHz 32-bit float stereo SDL3 playback bus for HdEngineSynth instances.
// Opens lazily on first registered .hdeng car so stock GT4 cars and headless tests incur zero overhead.
class HdAudioBus {
public:
    static HdAudioBus& instance() {
        static HdAudioBus bus;
        return bus;
    }

    u32 add(std::weak_ptr<HdEngineSynth> synth) {
        std::lock_guard lock(mutex_);
        ensure_open_locked();
        const u32 id = next_id_++;
        if (next_id_ == 0) next_id_ = 1;
        sources_.push_back({id, std::move(synth)});
        return id;
    }

    void remove(u32 id) {
        if (id == 0) return;
        std::lock_guard lock(mutex_);
        sources_.erase(std::remove_if(sources_.begin(), sources_.end(),
                                      [id](const Entry& e) { return e.id == id || e.synth.expired(); }),
                       sources_.end());
    }

    void set_master_gain(float g) { master_gain_.store(std::clamp(g, 0.0f, 2.0f), std::memory_order_relaxed); }

    ~HdAudioBus() {
        if (stream_) {
            SDL_DestroyAudioStream(stream_);
            stream_ = nullptr;
        }
    }

private:
    struct Entry {
        u32 id = 0;
        std::weak_ptr<HdEngineSynth> synth;
    };

    void ensure_open_locked() {
        if (tried_open_) return;
        tried_open_ = true;
        scratch_live_.reserve(16);
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, int(HdEngineSynth::kRate)};
        stream_ = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, &HdAudioBus::audio_cb, this);
        if (stream_) {
            SDL_ResumeAudioStreamDevice(stream_);
            LOG_INFO("HdAudioBus: opened 48 kHz 32-bit float stereo stream");
        }
    }

    static void SDLCALL audio_cb(void* userdata, SDL_AudioStream* stream, int additional_amount, int /*total_amount*/) {
        auto* self = static_cast<HdAudioBus*>(userdata);
        if (!self || additional_amount <= 0) return;
        const size_t frames = size_t(additional_amount) / (2 * sizeof(float));
        if (frames == 0) return;
        self->feed(stream, frames);
    }

    void feed(SDL_AudioStream* stream, size_t total_frames) {
        scratch_live_.clear();
        {
            std::lock_guard lock(mutex_);
            for (const auto& e : sources_)
                if (auto s = e.synth.lock()) scratch_live_.push_back(std::move(s));
        }
        const float master = master_gain_.load(std::memory_order_relaxed);
        constexpr size_t kChunk = 512;
        float buf[kChunk * 2];
        size_t left = total_frames;
        while (left > 0) {
            const size_t n = std::min(kChunk, left);
            std::fill_n(buf, n * 2, 0.0f);
            if (!scratch_live_.empty() && master > 1e-5f) {
                for (const auto& s : scratch_live_) s->render(buf, n, master);
                for (size_t i = 0; i < n * 2; ++i) {
                    float v = buf[i];
                    if (v > 0.92f) v = 0.92f + 0.075f * std::tanh((v - 0.92f) * 4.0f);
                    else if (v < -0.92f) v = -0.92f + 0.075f * std::tanh((v + 0.92f) * 4.0f);
                    buf[i] = std::clamp(v, -0.995f, 0.995f);
                }
            }
            SDL_PutAudioStreamData(stream, buf, int(n * 2 * sizeof(float)));
            left -= n;
        }
        scratch_live_.clear();
    }

    std::mutex mutex_;
    std::vector<Entry> sources_;
    std::vector<std::shared_ptr<HdEngineSynth>> scratch_live_;
    u32 next_id_ = 1;
    std::atomic<float> master_gain_{0.85f};
    SDL_AudioStream* stream_ = nullptr;
    bool tried_open_ = false;
};

} // namespace gt4r::audio
