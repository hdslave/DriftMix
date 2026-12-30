#include "engine/mix/DjEffects.h"

#include "dsp/DelayLine.h"
#include "engine/mix/StripKernels.h"
#include "fx/effects/ChannelEq.h"
#include "fx/effects/Phaser.h"
#include "fx/effects/Reverb.h"

#include <algorithm>
#include <cmath>

namespace engine::mix
{
namespace
{
using Color = DjEffects::Color;
using Beat = DjEffects::Beat;
constexpr int kN = base::kBlockFrames;
constexpr int kRate = static_cast<int>(base::kEngineRate);
constexpr int kMaxDelay = 4 * kRate;

struct Stereo
{
    float l, r;
    Stereo operator+(Stereo b) const noexcept { return {l + b.l, r + b.r}; }
    Stereo operator-(Stereo b) const noexcept { return {l - b.l, r - b.r}; }
    Stereo operator*(float x) const noexcept { return {l * x, r * x}; }
};

struct Sweep
{
    dsp::DelayLine ring;
    float phase = 0;
    Stereo lp {};
    int recorded = 0;

    void reset() noexcept
    {
        ring.clear();
        phase = 0;
        lp = {};
        recorded = 0;
        head = filled = 0;
    }
    Stereo tap(int age) const noexcept { return {ring.readL(age), ring.readR(age)}; }
    Stereo read(float age) const noexcept
    {
        Stereo s {};
        ring.readLinear(age, s.l, s.r);
        return s;
    }
    void push(Stereo s) noexcept
    {
        ring.write(std::clamp(s.l, -8.0f, 8.0f), std::clamp(s.r, -8.0f, 8.0f));
    }
    void advance(float step) noexcept
    {
        phase += step;
        if (phase >= 1)
            phase -= 1;
        if (phase < 0)
            phase += 1;
    }
    // Pitch needs only 40 ms of history. An interleaved pair shares the wrap and
    // interpolation indices. Until the entire window is valid, keep the dry path.
    static constexpr int kSpan = kRate / 25;
    static constexpr int kSize = kSpan + 2;
    Stereo history[kSize] {};
    int head = 0, filled = 0;

    Stereo grain(float p) const noexcept
    {
        const float age = 1 + kSpan * p;
        const int whole = static_cast<int>(age);
        int newer = head - whole;
        if (newer < 0)
            newer += kSize;
        const int older = newer == 0 ? kSize - 1 : newer - 1;
        const auto a = history[newer];
        return a + (history[older] - a) * (age - static_cast<float>(whole));
    }

    void record(Stereo in) noexcept
    {
        history[head] = {std::clamp(in.l, -8.0f, 8.0f), std::clamp(in.r, -8.0f, 8.0f)};
        if (++head == kSize)
            head = 0;
    }

    bool primePitch(const float* l, const float* r, float step) noexcept
    {
        if (filled >= kSize)
            return false;
        for (int i = 0; i < kN; ++i)
        {
            record({l[i], r[i]});
            advance(step);
        }
        filled += kN;
        return true;
    }

    Stereo pitch(Stereo in, float step) noexcept
    {
        record(in);
        const float other = phase < 0.5f ? phase + 0.5f : phase - 0.5f;
        const float weight = std::abs(2 * phase - 1);
        const auto a = grain(phase);
        const auto b = grain(other);
        advance(step);
        return a + (b - a) * weight;
    }
    Stereo filter(Stereo x, float coeff, bool high) noexcept
    {
        lp = lp + (x - lp) * coeff;
        return high ? x - lp : lp;
    }
};

// Interpolate depth for one block. A wet processor never writes into another track's block.
struct Blend
{
    float depth = 0;
    template <class Wet>
    void apply(float* l, float* r, float to, Wet wet) noexcept
    {
        const float step = (to - depth) / kN;
        for (int i = 0; i < kN; ++i)
        {
            const Stereo dry {l[i], r[i]};
            const auto out = dry + (wet(i, dry) - dry) * (depth + step * static_cast<float>(i + 1));
            l[i] = out.l;
            r[i] = out.r;
        }
        depth = to;
    }
};

struct Channel
{
    fx::ChannelEq eq;
    dsp::strip::GainRamp trim;
    Sweep sweep;
    Blend blend;
    Color mode = Color::Off;
    float knob = 0, coeff = 0, pitchStep = 0;
    int age = 0;
    unsigned noise = 1;
    static constexpr int kSettleBlocks = 16; // lint-ok: EQ glide duration in blocks
    int settle = 0;

    void flat() noexcept
    {
        trim.snap(1);
        setEq({});
        eq.reset();
        settle = 0;
        mode = Color::Off;
        blend = {};
    }
    void setEq(const DjEffects::Strip& strip) noexcept
    {
        eq.setParam(1, (1 + strip.low) * 0.5f);
        eq.setParam(3, (1 + strip.mid) * 0.5f);
        eq.setParam(4, (1 + strip.hi) * 0.5f);
    }
    bool update(const DjEffects::Strip& strip, Color selected, double bpm, bool& pending) noexcept
    {
        trim.target = 1 + strip.trim;
        setEq(strip);
        if (strip.low != 0 || strip.mid != 0 || strip.hi != 0)
            settle = kSettleBlocks; // let the EQ glide all the way back to flat
        else if (settle > 0 && --settle == 0)
            eq.reset();
        const auto next = strip.color == 0 ? Color::Off : selected;
        if (next != mode && (next != Color::Off || blend.depth == 0))
        {
            mode = next;
            sweep.reset();
            blend = {};
        }
        if (next != Color::Off && knob != strip.color)
        {
            knob = strip.color;
            const float cutoff = (knob > 0 ? 24.0f : 18000.0f) * std::exp2(9 * knob);
            coeff = 1 - std::exp(-6.2831853f * cutoff / kRate);
            pitchStep = (1 - std::exp2(knob)) / Sweep::kSpan;
        }
        if (mode == Color::Dub)
            age = std::min(sweep.ring.maxAge(), static_cast<int>(kRate * (knob > 0 ? 15.0 : 30.0) / bpm));
        // Revisit only a release ramp or an EQ returning to neutral.
        pending |= mode != next || (settle > 0 && settle < kSettleBlocks) || trim.cur != trim.target;
        return mode != Color::Off || settle || trim.cur != 1 || trim.target != 1;
    }
    void process(float* l, float* r, const fx::ProcessContext& ctx, bool enabled) noexcept
    {
        // On a full cut the ramp belongs after the wet signal, including a frozen Roll.
        if (trim.target == 0)
            dsp::strip::GainRamp {trim.cur, trim.cur}.apply(l, r, kN);
        else
            trim.apply(l, r, kN);
        if (settle)
            eq.process(l, r, ctx);
        if (mode == Color::Off)
            return;
        const float amount = std::abs(knob);
        const bool high = knob > 0;
        const float wet = mode == Color::Filter || mode == Color::Pitch ? std::min(1.0f, 6 * amount) : amount;
        const float to = enabled ? wet : 0;
        switch (mode)
        {
            case Color::Filter:
                blend.apply(l, r, to, [&](int, Stereo x) { return sweep.filter(x, coeff, high); });
                break;
            case Color::Dub:
            {
                // Even the shortest tap is older than a block. Read it once in two contiguous spans at most.
                alignas(16) float left[kN], right[kN];
                sweep.ring.readBlock(left, right, age, kN);
                const float feedback = 0.25f + 0.48f * amount;
                blend.apply(l, r, to, [&](int i, Stereo x) {
                    const auto echo = sweep.filter({left[i], right[i]}, coeff, high);
                    sweep.push(x + echo * feedback);
                    return x + echo * 0.7f;
                });
                break;
            }
            case Color::Noise:
                blend.apply(l, r, to, [&](int, Stereo x) {
                    noise = noise * 1664525u + 1013904223u;
                    const float n = static_cast<float>(noise >> 8) / 8388608.0f - 1;
                    const float scale = 0.5f * std::min(1.0f, std::abs(x.l) + std::abs(x.r));
                    return x + sweep.filter({n, n}, coeff, high) * scale;
                });
                break;
            case Color::Pitch:
                if (! sweep.primePitch(l, r, pitchStep))
                    blend.apply(l, r, to, [&](int, Stereo x) { return sweep.pitch(x, pitchStep); });
                break;
            case Color::Off: break;
        }
    }
};

struct BeatUnit
{
    fx::Reverb reverb;
    fx::Phaser phaser;
    Sweep sweep;
    Blend blend;
    Beat mode = Beat::Echo;
    int target = -1, length = 0, division = -1;
    float gate = 1, pitchStep = 0;

    void update(const DjEffects::Controls& c, double bpm) noexcept
    {
        const bool live = c.on && c.depth > 0 && c.target >= 0 && c.target <= DjEffects::kMaster;
        if (! live)
        {
            if (blend.depth == 0 || target != c.target)
                target = -1;
            return;
        }
        const int steps = 1 << std::clamp(c.division, 0, DjEffects::kMaxDivision);
        const int frames = std::min(kMaxDelay, static_cast<int>(std::lround(kRate * 60.0 * steps / (16 * bpm))));
        const bool roll = c.beat == Beat::Roll || c.beat == Beat::SlipRoll;
        // Keep a captured loop intact when an external clock fluctuates by a few samples.
        if (roll && mode == c.beat && target == c.target && division == c.division)
            return;
        if (target != c.target || mode != c.beat || roll)
        {
            target = c.target;
            mode = c.beat;
            blend = {};
            sweep.reset();
            gate = 1;
            if (mode == Beat::Reverb)
                reverb.reset();
            if (mode == Beat::Phaser)
                phaser.reset();
        }
        if (mode == Beat::Pitch)
            pitchStep = (1 - std::exp2((static_cast<float>(c.division) - 3.5f) / 4)) / Sweep::kSpan;
        length = frames;
        division = c.division;
    }

    void process(float* l, float* r, const fx::ProcessContext& ctx, const DjEffects::Controls& c) noexcept
    {
        const float depth = c.on ? c.depth : 0;
        if (mode == Beat::Phaser || mode == Beat::Reverb)
        {
            alignas(16) float a[kN], b[kN];
            std::copy_n(l, kN, a);
            std::copy_n(r, kN, b);
            if (mode == Beat::Phaser)
            {
                // DriftMix's synced phaser has a dotted eighth between 1/2 and 1.
                const int index = (c.division >= 4 ? 10 : 11) - c.division;
                phaser.setParam(0, static_cast<float>(index) / 11);
                phaser.process(a, b, ctx);
            }
            else
            {
                reverb.setParam(2, 0.2f + 0.1f * static_cast<float>(c.division));
                reverb.process(a, b, ctx);
            }
            blend.apply(l, r, depth, [&](int i, Stereo x) {
                const Stereo wet {a[i], b[i]};
                return mode == Beat::Reverb ? x + wet * 0.6f : wet;
            });
            return;
        }
        const float step = 1.0f / static_cast<float>(length);
        if (mode == Beat::Pitch)
        {
            if (! sweep.primePitch(l, r, pitchStep))
                blend.apply(l, r, depth, [&](int, Stereo x) { return sweep.pitch(x, pitchStep); });
            return;
        }
        blend.apply(l, r, depth, [&](int, Stereo x) {
            switch (mode)
            {
                case Beat::Trans:
                    gate += std::clamp((sweep.phase < 0.5f ? 1.0f : 0.0f) - gate, -0.02f, 0.02f);
                    sweep.advance(step);
                    return x * gate;
                case Beat::Roll:
                case Beat::SlipRoll:
                {
                    // ROLL freezes the first beat slice. SLIP refreshes the slice every other interval.
                    if (sweep.recorded == 0 && x.l == 0 && x.r == 0)
                        return x;
                    const bool capture = sweep.recorded < length;
                    const auto y = capture ? x : sweep.tap(length);
                    sweep.push(y);
                    if (capture || mode == Beat::SlipRoll)
                        ++sweep.recorded;
                    if (mode == Beat::SlipRoll && sweep.recorded == 2 * length)
                        sweep.recorded = 0;
                    return y;
                }
                case Beat::Flanger:
                case Beat::Jet:
                case Beat::Saw:
                case Beat::Triangle:
                {
                    const float p = sweep.phase;
                    const float tri = 1 - std::abs(2 * p - 1);
                    const float shape = mode == Beat::Saw ? p : mode == Beat::Jet ? p * p : tri;
                    const float width = mode == Beat::Flanger ? 110.0f : mode == Beat::Jet ? 350.0f : 780.0f;
                    const auto y = sweep.read(2 + width * shape);
                    sweep.push(x + y * (mode == Beat::Jet ? 0.67f : 0.42f));
                    sweep.advance(step);
                    // Hide the discontinuity at the reset of a one-way sweep.
                    const float fade = mode == Beat::Jet || mode == Beat::Saw ? std::min(1.0f, tri * 12) : 1;
                    return x + (y * 0.5f - x * 0.3f) * fade;
                }
                default:
                {
                    auto echo = sweep.tap(length);
                    if (mode == Beat::LowCut)
                        echo = sweep.filter(echo, 0.08f, true);
                    if (mode == Beat::MultiTap)
                        echo = (echo + sweep.tap(length / 2) + sweep.tap(3 * length / 4)) * (1.0f / 3);
                    if (mode == Beat::Spiral)
                    {
                        echo = sweep.filter({echo.r, echo.l}, 0.25f, false);
                        sweep.push(x + echo * 0.72f);
                    }
                    else
                        sweep.push(x + echo * 0.45f);
                    return x + echo * 0.65f;
                }
            }
        });
    }
};
} // namespace

struct DjEffects::State
{
    std::array<Channel, base::kDecks> channels;
    BeatUnit beat;
    fx::ProcessContext ctx {};
    const Controls* front = nullptr;
    Controls applied {};
    int scene = -1;
    unsigned generation = 0, mask = 0, tails = 0;
    bool pending = false;
    bool attached = false;

    State() // rt-ok: message thread, created once on first use
    {
        ctx.sampleRate = base::kEngineRate;
        unsigned seed = 1;
        for (auto& channel : channels)
        {
            channel.eq.prepareFixedBands(ctx.sampleRate, kN);
            channel.sweep.ring.prepare(kRate * 3 / 4);
            channel.noise = seed++;
        }
        beat.sweep.ring.prepare(kMaxDelay);
        beat.reverb.prepare(ctx.sampleRate, kN);
        beat.reverb.setParam(1, 0.55f);
        beat.phaser.prepare(ctx.sampleRate, kN);
        beat.phaser.setOption(0, 1);
        beat.phaser.setParam(1, 0.9f);
        beat.phaser.setParam(3, 0.7f);
        beat.phaser.setParam(4, 0.35f);
    }
};

DjEffects::DjEffects() = default;
DjEffects::~DjEffects() = default;

void DjEffects::publish(const Controls& controls) // rt-ok: message thread
{
    if (sent_ == controls)
        return;
    if (! storage_)
        storage_ = std::make_unique<State>(); // rt-ok: message thread only
    if (controls.scene < 0 || sent_.scene < 0)
        ++generation_;
    sent_ = controls;
    mailbox_.write() = {storage_.get(), controls, generation_};
    mailbox_.publish();
}

DjEffects* DjEffects::beginBlock(double bpm, int scene, bool internal) noexcept
{
    const auto& snapshot = mailbox_.read();
    active_ = snapshot.state;
    if (! active_)
        return nullptr;
    auto& s = *active_;
    const auto& incoming = snapshot.controls;
    if (! internal || incoming.scene < 0)
    {
        s.attached = false;
        return nullptr;
    }
    // The triple buffer cannot hand its current front back to the writer until the next read.
    const double tempo = std::isfinite(bpm) && bpm > 0 ? std::clamp(bpm, 20.0, 400.0) : 120.0;
    if (s.attached && s.front == &incoming && s.scene == scene && ! s.pending && s.ctx.bpm == tempo)
        return s.mask || s.beat.target == kMaster ? this : nullptr;
    const bool fresh = ! s.attached || s.generation != snapshot.generation;
    if (fresh)
    {
        for (auto& ch : s.channels)
            ch.flat();
        s.beat.target = -1;
        s.generation = snapshot.generation;
        s.attached = true;
    }
    else if (s.scene != scene)
        clearTails();
    // UI and audio can cross the boundary in either order. Retain an owned
    // copy of the previous strip values until the matching scene arrives.
    // Do not flatten the gain ramp or carry a previous scene's delay into it.
    if (fresh || incoming.scene == scene)
        s.applied = incoming;
    if (s.applied.scene != scene)
        s.applied.on = false;
    const auto& c = s.applied;
    s.front = &incoming;
    s.scene = scene;
    s.ctx.bpm = tempo;
    s.pending = false;
    s.mask = s.tails = 0;
    bool mutedTarget = false;
    for (std::size_t t = 0; t < s.channels.size(); ++t)
    {
        auto& ch = s.channels[t];
        // Retire the old capture before workers start, even if pickup
        // immediately follows the ramp. Never change the shared target mid-block.
        if (ch.trim.cur == 0)
        {
            if (s.beat.target == static_cast<int>(t))
                s.beat.target = -1;
            if (c.strip[t].trim == -1)
            {
                s.mask |= 1u << t;
                mutedTarget |= c.target == static_cast<int>(t);
                continue;
            }
        }
        if (ch.update(c.strip[t], c.color, tempo, s.pending))
            s.mask |= 1u << t;
        if (ch.mode != Color::Off || ch.settle || ch.trim.cur != ch.trim.target)
            s.tails |= 1u << t;
    }
    if (mutedTarget)
        s.beat.target = -1;
    else
        s.beat.update(c, tempo);
    if (s.beat.target >= 0 && (! c.on || c.depth == 0))
        s.pending = true;
    if (base::deckIndex(s.beat.target))
    {
        s.mask |= 1u << s.beat.target;
        s.tails |= 1u << s.beat.target;
    }
    return s.mask || s.beat.target == kMaster ? this : nullptr;
}

bool DjEffects::fourStripsEngaged() const noexcept
{
    if (! active_ || ! active_->attached || ! active_->front)
        return false;
    const auto& c = active_->applied;
    if (! c.on || c.depth <= 0 || ! base::deckIndex(c.target) || c.color == Color::Off)
        return false;
    for (const auto& strip : c.strip)
        if (strip.trim == -1 || strip.color == 0 || strip.low == 0 || strip.mid == 0 || strip.hi == 0)
            return false;
    return true;
}

void DjEffects::clearTails() noexcept
{
    if (! active_ || ! active_->attached)
        return;
    for (auto& ch : active_->channels)
    {
        ch.sweep.reset();
        ch.blend = {};
        ch.eq.reset();
    }
    active_->beat.target = -1;
    active_->beat.blend = {};
    active_->front = nullptr; // re-arm held effects, keeping only the controller settings
}

unsigned DjEffects::liveTracks() const noexcept { return active_->tails; }

void DjEffects::process(int target, float* l, float* r) noexcept
{
    auto& s = *active_;
    const auto& c = s.applied;
    if (target == kMaster ? target != s.beat.target : (s.mask & (1u << target)) == 0)
        return;
    if (target == kMaster)
    {
        kernels::clearNonFinite(l, r);
        s.beat.process(l, r, s.ctx, c);
        return;
    }
    const auto t = static_cast<std::size_t>(target);
    auto& ch = s.channels[t];
    if (ch.trim.cur == 0 && ch.trim.target == 0)
    {
        std::fill_n(l, kN, 0.0f);
        std::fill_n(r, kN, 0.0f);
        return;
    }
    kernels::clearNonFinite(l, r);
    ch.process(l, r, s.ctx, c.color != Color::Off && c.strip[t].color != 0);
    if (s.beat.target == target)
        s.beat.process(l, r, s.ctx, c);
    if (ch.trim.target == 0)
    {
        dsp::strip::GainRamp {1, 0}.apply(l, r, kN);
        ch.trim.snap(0);
        ch.sweep.reset();
        ch.blend = {};
        ch.eq.reset();
    }
}
} // namespace engine::mix
