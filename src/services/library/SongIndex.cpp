#include "services/library/SongIndex.h"

#include "base/os/Memory.h"
#include "base/os/Time.h"
#include "dsp/stretch/StretchFft.h"
#include "services/decks/SongStore.h"
#include "services/decks/SongBeats.h"
#include "services/decks/SongCodec.h"
#include "services/decks/SongReader.h"
#include "services/decks/SongScan.h"
#include "services/library/AudioFile.h"
#include "services/library/BrowserRead.h"
#include "services/library/OpeningKey.h"
#include "services/library/SamplePool.h"
#include "services/library/SongArtwork.h"
#include "services/store/Pace.h"

#include <algorithm>
#include <bit>
#include <cctype>
#include <charconv>
#include <cmath>
#include <exception>
#include <memory>
#include <numbers>
#include <numeric>
#include <optional>

namespace services::library
{
namespace
{
std::string_view trim(std::string_view s)
{
    constexpr std::string_view space = " \t\r\n";
    const auto start = s.find_first_not_of(space);
    if (start == s.npos)
        return {};
    return s.substr(start, s.find_last_not_of(space) - start + 1);
}

std::uint8_t parseKey(std::string_view key)
{
    key = trim(key);
    if (key.empty() || key.size() > 24)
        return 0;
    int index = 0;
    const auto number = std::from_chars(key.data(), key.data() + key.size(), index);
    if (number.ec == std::errc{} && index >= 1 && index <= 12 && number.ptr == key.data() + key.size() - 1)
    {
        const char letter = key.back();
        if (letter == 'A' || letter == 'a' || letter == 'B' || letter == 'b')
            return static_cast<std::uint8_t>(index * 2 - (letter == 'A' || letter == 'a'));
        // Open Key starts with C major / A minor at 1d / 1m.
        if (letter == 'd' || letter == 'D' || letter == 'm' || letter == 'M')
            return static_cast<std::uint8_t>(1 + 2 * ((index + 6) % 12) + (letter == 'd' || letter == 'D'));
        return 0;
    }
    constexpr int notes[] = {9, 11, 0, 2, 4, 5, 7};
    const int letter = std::toupper(static_cast<unsigned char>(key.front()));
    if (letter < 'A' || letter > 'G')
        return 0;
    int note = notes[letter - 'A'];
    key.remove_prefix(1);
    if (key.starts_with('#') || key.starts_with("♯"))
    {
        ++note;
        key.remove_prefix(key.front() == '#' ? 1 : 3);
    }
    else if (key.starts_with('b') || key.starts_with("♭"))
    {
        note += 11;
        key.remove_prefix(key.front() == 'b' ? 1 : 3);
    }
    key = trim(key);
    if (key.empty() || key == "M")
        return base::SongTags::camelot(note, false);
    std::string suffix(key);
    for (auto& c : suffix)
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (suffix == "m" || suffix == "min" || suffix == "minor")
        return base::SongTags::camelot(note, true);
    if (suffix == "maj" || suffix == "major")
        return base::SongTags::camelot(note, false);
    return 0;
}

// Hann-windowed, real-valued spectra. Share the immutable plan across worker jobs.
// Pack pairs of real samples into one complex input of half the length.
class KeySpectrum
{
public:
    static constexpr int kSize = 2048, kHalf = kSize / 2;
    KeySpectrum()
    {
        fft_.prepare(kHalf);
        for (int i = 0; i < kHalf; ++i)
        {
            const double angle = 2 * std::numbers::pi * i / kSize;
            cosine_[i] = static_cast<float>(std::cos(angle));
            sine_[i] = static_cast<float>(std::sin(angle));
            window_[i] = 0.5f - 0.5f * cosine_[i];
            window_[i + kHalf] = 0.5f + 0.5f * cosine_[i];
        }
    }

    // Replace the input with squared magnitudes for just the bins used by the detector.
    void power(float* samples, float* real, float* imag, int first, int last) const
    {
        for (int i = 0; i < kHalf; ++i)
        {
            real[i] = samples[2 * i] * window_[2 * i];
            imag[i] = samples[2 * i + 1] * window_[2 * i + 1];
        }
        fft_.forward(real, imag);
        // Unpack the conjugate pair together where both bins are used.
        const auto unpack = [&](int begin, int end, bool mirror) {
            for (int i = begin; i < end; ++i)
            {
                const int j = kHalf - i;
                const float evenRe = real[i] + real[j], evenIm = imag[i] - imag[j];
                const float oddRe = imag[i] + imag[j], oddIm = real[j] - real[i];
                const float re = evenRe + cosine_[i] * oddRe + sine_[i] * oddIm;
                const float im = evenIm + cosine_[i] * oddIm - sine_[i] * oddRe;
                if (mirror)
                {
                    const float otherRe = evenRe - cosine_[i] * oddRe - sine_[i] * oddIm;
                    const float otherIm = -evenIm + cosine_[i] * oddIm - sine_[i] * oddRe;
                    samples[j] = 0.25f * (otherRe * otherRe + otherIm * otherIm);
                }
                samples[i] = 0.25f * (re * re + im * im);
            }
        };
        const int paired = kHalf - last;
        if (first > paired || last < kHalf / 2)
            unpack(first, last + 1, false);
        else
        {
            unpack(first, paired, false);
            unpack(paired, kHalf / 2 + 1, true);
        }
    }

private:
    dsp::stretch::StretchFft fft_;
    std::array<float, kSize> window_ {};
    std::array<float, kHalf> cosine_ {}, sine_ {};
};

// Weigh each window separately so a single loud hit cannot set the key.
class Tonality
{
    using Chroma = std::array<double, 12>;

    struct Profile
    {
        Chroma weight {};
        double norm = 0;

        constexpr explicit Profile(const double* w)
        {
            const double centre = std::accumulate(w, w + 12, 0.0) / 12;
            for (std::size_t i = 0; i < weight.size(); ++i)
            {
                weight[i] = w[i] - centre;
                norm += weight[i] * weight[i];
            }
        }
    };

    struct Match
    {
        double fit, margin;
        std::size_t root;
        std::uint8_t key, candidate;
    };

public:
    struct Bands { Match full, upper; };

    explicit Tonality(double rate, bool opening = false)
        : step_(std::max(1, static_cast<int>(rate / 4000.0))), scale_(1.0f / static_cast<float>(step_)),
          hz_(static_cast<float>(rate / (step_ * kSize))), first_(std::max(3, static_cast<int>(std::ceil(55 / hz_)))),
          mid_(static_cast<int>(100 / hz_) + 1), upper_(static_cast<int>(180 / hz_) + 1),
          bassStart_(static_cast<int>(85 / hz_) + 1), treble_(static_cast<int>(300 / hz_) + 1),
          last_(std::min(kSize / 2 - 3, static_cast<int>(1700 / hz_))), opening_(opening)
    {
    }

    // Cover the entire excerpt at about 4 kHz, carrying partial groups across reads.
    template<typename Sample>
    void add(std::int64_t count, Sample sample)
    {
        std::int64_t i = 0;
        const auto push = [&](float sum) {
            input_[at_++] = sum * scale_;
            if (at_ == kSize)
            {
                analyse();
                at_ = 0;
            }
        };
        if (samples_)
        {
            while (i < count && samples_ < step_)
            {
                sum_ += sample(i++);
                ++samples_;
            }
            if (samples_ < step_)
                return;
            push(sum_);
            samples_ = 0;
            sum_ = 0;
        }
        // The common 22.05 kHz MP3 path has five samples per group. Let the
        // compiler unroll whole groups and handle partial ones only at the ends.
        const auto groups = [&](int step) {
            for (; i + step <= count; i += step)
            {
                float sum = 0;
                for (int k = 0; k < step; ++k)
                    sum += sample(i + k);
                push(sum);
            }
        };
        if (step_ == 5)
            groups(5);
        else if (step_ == 11)
            groups(11);
        else
            groups(step_);
        samples_ = static_cast<int>(count - i);
        while (i < count)
            sum_ += sample(i++);
    }

    // The two early readings can describe the same loop. Only spend more
    // of the browser budget when the opening gives reason to doubt it.
    enum class Check { None, Sparse, Thin, Conflict, Ambiguous, NoBass, LowOnly, Harmony, Diffuse };

    // Choose the confirmation from how much of the intro was pitched.
    // A single new bass window should not send a sparse intro to a
    // different section simply because it crossed a profile threshold.
    Check coverageCheck(const Match& scale, const Bands& bands) const
    {
        const auto& [full, upper] = bands;
        if (upper.fit >= 0.60 && full.fit >= 0.60 && windows_ * 2 <= analysed_ && ! bassWindows_ && highWindows_ >= 3 &&
            highWindows_ * 4 < windows_ * 3)
            return Check::Diffuse;
        if (scale.candidate && full.fit >= 0.70 && highWindows_ * 10 < analysed_ && upper.fit >= 0.45 &&
            bassWindows_ * 5 < analysed_ && windows_ * 3 <= 2 * analysed_ && scale.fit < 0.70)
            return Check::LowOnly;
        if (heldChord())
            return Check::None;
        // A lone treble line may dominate both overlapping spectra.
        // Test whether it has independent support below the lead.
        if (clearWindows_ < 3 && highWindows_ * 3 >= windows_ * 2 &&
            upper.fit >= 0.45 && full.fit >= 0.55)
        {
            const auto lead = pitchShare(high_, full.root);
            if (! clearWindows_ && bassWindows_ < 2 && windows_ * 4 >= analysed_ * 3 &&
                scale.fit >= 0.40 && full.candidate != upper.candidate && lead < 0.25)
                return Check::Conflict;
            if (windows_ * 5 <= analysed_ * 4)
            {
                const auto below = pitchShare(lowMids_, upper.root);
                if (clearWindows_ < 2 && lead > 0.20 && pitchShare(lowMids_, full.root) < 0.05)
                    return below > 0.10 && full.margin >= kMinMargin ? Check::Ambiguous : Check::Sparse;
                if (windows_ * 2 > analysed_ && upper.fit >= 0.60 && lead < 0.20 &&
                    below < 0.15 && bassWindows_ * 4 <= analysed_)
                    return Check::Sparse;
            }
        }
        if (windows_ < kMinChordWindows && ! bassWindows_ && highWindows_ == windows_ &&
            full.fit < 0.65 && upper.fit < 0.60)
            return Check::Sparse;
        if (full.fit < 0.55 && upper.fit < 0.55 && scale.fit < 0.40 && highWindows_ * 2 >= analysed_ &&
            clearWindows_ < 2 && bassWindows_ * 5 < analysed_ && match(voices_).fit < 0.55)
            return Check::Diffuse;
        const bool partial = windows_ * 4 < analysed_ * 3;
        const bool bright = highWindows_ * 2 >= windows_;
        if (partial && bright && (scale.fit >= 0.80 || (upper.fit >= 0.75 && clearWindows_ >= 3)) &&
            bassWindows_ * 5 < analysed_)
            return Check::Harmony;
        if (scale.fit < 0.70 && full.fit >= 0.70 && upper.fit < 0.55 && full.margin < 0.10 &&
            bassWindows_ * 5 < analysed_ && highWindows_ * 2 >= windows_ && windows_ * 2 >= analysed_)
            return Check::Conflict;
        if (! scale.candidate && upper.fit >= 0.60 && upper.fit > full.fit &&
            highWindows_ * 4 >= analysed_ * 3 && bassWindows_ * 3 >= analysed_ && full.fit >= 0.50)
            return Check::Ambiguous;
        if (! scale.candidate && upper.fit >= 0.60 && full.fit >= 0.50 &&
            highWindows_ >= windows_ && windows_ * 2 >= analysed_ &&
            bassWindows_ * 3 >= windows_ && clearWindows_ >= 3 && full.fit < 0.70)
            return Check::Ambiguous;
        if (scale.fit >= 0.70 || full.fit < 0.55 || ! partial || ! bright)
            return Check::None;
        if (windows_ * 5 <= analysed_ * 3)
        {
            // A marginal treble reading alone should not redirect a
            // partial intro to the section used for missing bass.
            const bool pitched = upper.fit >= 0.55 && highWindows_ && bassWindows_ * 4 >= windows_;
            const bool repeated = highWindows_ * 4 >= windows_ * 3 && bassWindows_ && full.fit >= 0.70;
            if (pitched || repeated)
            {
                const auto high = match(high_);
                if (pitched && high.fit >= (full.fit >= 0.60 ? 0.70 : 0.75))
                    return Check::NoBass;
                if (repeated && high.fit >= 0.75 && match(recurring_).fit >= 0.80)
                    return Check::NoBass;
            }
            return Check::None;
        }
        if (upper.fit < 0.60)
            return Check::None;
        if (upper.fit >= 0.65 && ((full.fit < 0.75 && bassWindows_ * 4 >= windows_) ||
                                  (! scale.candidate && full.margin >= 0.10 && upper.candidate != full.candidate)))
            return Check::Ambiguous;
        if (bassWindows_ * 3 >= windows_)
            return full.fit < 0.75 && upper.candidate == full.candidate ? Check::Ambiguous : Check::None;
        if (full.fit >= 0.65 && (full.margin < 0.10 || upper.candidate == full.candidate))
            return Check::Sparse;
        return Check::None;
    }

    Check recheck(std::uint8_t first, std::uint8_t now, const Bands& bands) const
    {
        const auto& [full, upper] = bands;
        const bool thin = bassWindows_ * 5 < analysed_;
        const bool mixed = ! heldChord();
        // A few isolated peaks can cross the reporting threshold as the
        // window moves. Choose the section from coverage and fit first.
        // With less than a chord's worth of tonal windows, a weak
        // full-mix fit can change abruptly. Let repeated treble and
        // a coherent upper band select the same mid-song check.
        if (thin && windows_ < kMinChordWindows && highWindows_ >= 2 && upper.fit >= 0.65)
            return Check::NoBass;
        if (mixed && thin && full.fit >= 0.60 && highWindows_ * 5 < analysed_ &&
            (windows_ * 5 < 3 * analysed_ || upper.fit >= 0.65))
        {
            const bool treble = highWindows_ && (upper.fit >= 0.65 || upperWindows_ * 3 < analysed_ ||
                                                 highWindows_ * 3 >= upperWindows_);
            return treble ? Check::NoBass : Check::LowOnly;
        }
        // In a partial intro a single pitch can swamp the rest of the
        // chord. Keep the same check on either side of the margin cutoff.
        if (mixed && bassWindows_ && upperWindows_ * 2 >= analysed_ && windows_ * 4 < analysed_ * 3 &&
            full.fit >= 0.60 && full.margin < 0.08 && upper.fit < 0.60 && pitchShare(chroma_, full.root) > 0.30)
            return Check::Sparse;
        // Without bass, agreement between the two overlapping bands
        // may come from a single voice. Check the treble separately.
        if (! bassWindows_ && windows_ * 3 <= analysed_ * 2 && full.key && full.key == upper.key &&
            highWindows_ * 2 >= windows_ && upper.fit >= 0.65 && match(high_).candidate != full.key)
            return Check::Sparse;
        if (windows_ * 2 < analysed_)
        {
            // If a pitched intro disappears under percussion before
            // the second check, check farther into the song.
            if (! bassWindows_ && first && ! now && first == full.key)
                return Check::NoBass;
            if (now && ! bassWindows_ && full.fit >= 0.70 && upper.fit < 0.65)
                return Check::NoBass;
            return Check::Sparse;
        }
        if (mixed && thin && full.candidate != upper.candidate && full.fit >= 0.60 && upper.fit > 0.40 &&
            upperWindows_ * 2 >= analysed_ && (now == full.key || full.margin < 0.08) &&
            (upper.margin >= kMinMargin || (! bassWindows_ && upper.fit >= 0.50)))
        {
            if (bassWindows_ && full.margin >= 0.15 && upper.margin < 0.08 && upper.fit >= 0.60)
                return Check::Ambiguous;
            return Check::Conflict;
        }
        // Two weak readings can agree even if neither cleared the margin.
        if (mixed && ! thin && full.candidate == upper.candidate && upper.fit >= 0.60 &&
            full.fit >= 0.55 && full.fit < 0.70 && full.margin < 0.12)
            return Check::Ambiguous;
        if (! now)
            return ! first && ! full.key ? Check::Sparse : Check::None;
        if (now != full.key)
            return Check::None;
        if (! thin)
            return full.fit < 0.65 && full.margin < 0.12 && upper.key == now ? Check::Ambiguous : Check::None;
        if (upper.key && upper.key != full.key)
            return Check::Conflict;
        if (! upper.key && full.margin > 0.10)
            return Check::Ambiguous;
        return first == now && full.fit >= 0.60 ? Check::Thin : Check::None;
    }

    void restart()
    {
        // Never join samples across a seek. Reuse the FFT buffers, which
        // are overwritten in full before the next spectrum is evaluated.
        opening_ = tail_ = false;
        minorRoot_ = -1;
        at_ = samples_ = 0;
        analysed_ = windows_ = upperWindows_ = clearWindows_ = bassWindows_ = highWindows_ = 0;
        sum_ = 0;
        chroma_ = harmony_ = clearTones_ = bass_ = high_ = {};
    }

    // The third can be louder than the root. Identify all three notes
    // directly when they account for almost the entire excerpt.
    std::uint8_t sustainedTriad() const
    {
        if (analysed_ < kMinChordWindows || clearWindows_ * 4 < analysed_ * 3)
            return 0;
        const double total = std::accumulate(chroma_.begin(), chroma_.end(), 0.0);
        for (std::size_t i = 0; i < chroma_.size(); ++i)
        {
            const double root = chroma_[i], fifth = chroma_[(i + 7) % 12];
            if (std::min(root, fifth) <= 0.02 * total)
                continue;
            for (bool minor : {false, true})
            {
                const double third = chroma_[(i + (minor ? 3 : 4)) % 12];
                if (third > 0.02 * total && root + third + fifth >= 0.97 * total)
                    return base::SongTags::camelot(static_cast<int>(i), minor);
            }
        }
        return 0;
    }

    bool singleTone() const
    {
        // analyse() caps the strongest partial at the sum of the rest.
        // A pitch pinned there throughout the excerpt can be a lone
        // oscillator with percussion or broadband noise under it.
        return analysed_ >= kMinChordWindows && windows_ * 4 >= analysed_ * 3 &&
               *std::max_element(chroma_.begin(), chroma_.end()) >=
                   0.49 * std::accumulate(chroma_.begin(), chroma_.end(), 0.0);
    }

    std::uint8_t confirm(Check which, std::uint8_t intro) const
    {
        if (which == Check::Diffuse && upperWindows_ >= 3)
        {
            const auto upper = match(harmony_);
            if (upper.fit >= 0.50 && upper.margin >= 0.10)
                return upper.key;
        }
        if (which == Check::Harmony)
            return finishOpening(intro, true);
        if (windows_ < 3 || windows_ * 2 < analysed_)
            return intro;
        if (auto chord = sustainedTriad())
            return chord;
        if (singleTone())
            return intro;
        const auto pair = bands();
        const auto& [full, upper] = pair;
        const auto later = result(pair, false);
        // A newly audible bass chord can break a tie in the main mix.
        if (which == Check::NoBass && ! later && bassWindows_ >= 4 && bassWindows_ * 2 >= windows_)
        {
            const auto bass = match(bass_);
            if (bass.key && bass.fit >= 0.80 && bass.margin >= 0.08)
                return bass.key;
        }
        if (highWindows_ * 2 >= analysed_ && which != Check::Thin && which != Check::NoBass)
        {
            const auto high = match(high_);
            // A sparse intro has little weight. Listen for agreement above
            // the bass, including a relative minor over a major chord.
            if (which == Check::Sparse && high.fit >= 0.65 && upper.fit >= 0.65)
            {
                if ((high.candidate & 1) && high.candidate + 1 == upper.candidate && upper.margin >= 0.05)
                    return high.candidate;
                if (high.key && high.key == upper.candidate && high.fit >= 0.75 && upper.fit >= 0.75)
                    return high.key;
            }
            if (which == Check::Ambiguous)
            {
                // A single prominent partial can tip the high register.
                // Require the same bass or a clear lead over the runner-up.
                if (high.key && high.fit >= 0.55 && bassWindows_ >= 4 && high.key == match(bass_).candidate)
                    return high.key;
                if ((full.key & 1) && full.fit >= 0.55 && full.margin >= 0.04 &&
                    high.margin < 0.10 && upper.margin < 0.10)
                    return full.key;
                if (full.key == intro && high.key && high.fit >= 0.55 && high.margin >= 0.10)
                    return high.key;
            }
            if (high.key && (intro || which == Check::Conflict) && which != Check::Sparse)
            {
                const double margin = which == Check::Conflict && upper.fit < 0.50 ? 0.04 : 0.08;
                if (which == Check::LowOnly ? high.fit >= 0.70 && high.margin >= 0.05
                                             : high.fit >= 0.65 && high.margin >= margin)
                    return high.key;
            }
        }
        if (! intro || which == Check::Sparse || which == Check::NoBass)
            return later ? later : intro;
        if (! later || later == intro)
            return intro;
        if (which == Check::Ambiguous && (full.key == later || upper.key == later))
            return later;
        if (full.key == later && (full.fit >= 0.70 || upper.key == later))
            return later;
        return intro;
    }

    detail::OpeningVote openingVote() const
    {
        // Half of the minimum tonal windows can carry the upper chord
        // in sparse intros. The vote must still clear its usual margin.
        if (windows_ < kMinChordWindows || upperWindows_ < 3)
            return {};
        // When a clear chord persists in every window, let the chord
        // and scale checks below resolve it directly. A vote calibrated
        // on changing phrases can otherwise promote its fifth.
        if (clearWindows_ == analysed_ && midWindows_ == analysed_ &&
            steadyWindows_ == analysed_ && voiceWindows_ + 1 == analysed_)
        {
            const auto mids = match(lowMids_);
            if (mids.fit >= 0.80 && mids.margin >= 0.10)
                return {};
        }
        return detail::openingKey({&chroma_, &harmony_, &bass_, &high_, &steady_, &clearTones_,
                                   &voices_, &recurring_, &narrowTones_, &lowMids_, &lowerBass_, &upperBass_});
    }

    // Keep the browser's most confident opening judgement in a manual
    // scan. Continue collecting the full song in the same windows. An
    // isolated note or held intro chord says little about what follows.
    void finishIntro()
    {
        opening_ = false;
        if (windows_ < kMinChordWindows || upperWindows_ < 3 || singleTone() || sustainedTriad())
            return;
        const auto vote = openingVote();
        if (vote.support == detail::OpeningVote::Decisive)
            introKey_ = vote.key;
        else
        {
            // Use the browser's check against the underlying harmony
            // for less certain votes, and only to break a close tie.
            introKey_ = openingHarmony(scaleMatch(), bands(), vote);
            introTieBreak_ = true;
        }
    }

    // A diffuse vote adds little when it just echoes a strong chord.
    // It can still help when the spectrum is weak, the chord is tied,
    // or a missing bass line leaves the mode ambiguous.
    bool supportsVote(detail::OpeningVote vote, const Match& scale, const Match& full) const
    {
        if (vote.support >= detail::OpeningVote::Strong || full.fit < 0.60)
            return true;
        const bool clear = vote.support >= detail::OpeningVote::ClearPeak;
        if (vote.key == full.candidate)
            return clear;
        const bool sameMode = (vote.key & 1) == (full.candidate & 1);
        if (full.margin < 0.10 && (sameMode || (clear && scale.margin < 0.01)))
            return true;
        const bool relative = (vote.key + 1) / 2 == (full.candidate + 1) / 2;
        if (scale.fit < 0.60 && ! relative)
            return true;
        return bassWindows_ * 5 < analysed_ && (relative || ! scale.candidate);
    }

    // A loud pedal can obscure the third. If the two registers disagree
    // on mode, check for a minor seventh outlining the relative major.
    std::uint8_t pedalHarmony(const Match& full) const
    {
        const auto root = full.root;
        if ((full.candidate & 1) || full.fit < 0.65 || midWindows_ < kMinChordWindows ||
            pitchShare(lowMids_, root) <= 0.40 || pitchShare(bass_, root) >= 0.50 ||
            chroma_[(root + 10) % 12] <= 1.5 * chroma_[(root + 4) % 12])
            return 0;
        const auto pedal = match(lowMids_);
        if (pedal.fit >= 0.60 && pedal.root == root && (pedal.candidate & 1))
            return pedal.candidate + 1;
        return 0;
    }

    // Relative keys share their scale. Check whether the apparent
    // tonic is present in the bass or mainly in the low mids.
    std::uint8_t relativeTonic(const Match& scale, const Match& full) const
    {
        const auto root = full.root;
        if (full.candidate & 1)
        {
            // An intact minor triad in the same register outweighs a
            // major fifth heard only higher up.
            const auto major = (root + 3) % 12;
            if (bassWindows_ * 5 < analysed_ && midWindows_ >= kMinChordWindows &&
                pitchShare(lowMids_, (root + 7) % 12) < 0.10 &&
                pitchShare(bass_, root) < 0.10 && pitchShare(lowMids_, major) > 0.15 &&
                pitchShare(lowMids_, root) > 0.15 && pitchShare(chroma_, (major + 7) % 12) > 0.08)
                return full.candidate + 1;
        }
        else if (full.candidate == scale.candidate && full.fit >= 0.85 && scale.fit >= 0.85 &&
                 bassWindows_ >= 3 && bassWindows_ * 2 < analysed_ && pairedWindows_ >= kMinChordWindows)
        {
            const auto minor = (root + 9) % 12;
            // When the two bass counts tie, let the missing major
            // third decide. An empty bass register supplies no vote.
            if (lowerBass_[minor] > 0 && lowerBass_[minor] >= lowerBass_[root] &&
                pitchShare(chroma_, minor) > 0.07 && pitchShare(chroma_, (root + 4) % 12) < 0.125)
                return full.candidate - 1;
        }
        return 0;
    }

    // A dominant chord can persist for the whole opening. Test the tonic
    // a fourth above it against the bass and the balance of the triad.
    std::uint8_t dominantResolution(const Match& scale, const Match& full) const
    {
        if (bassWindows_ * 5 >= 2 * analysed_)
        {
            // Require the root and third to outweigh the fifth separately.
            const auto tonic = (full.root + 5) % 12;
            const auto third = (tonic + 4) % 12;
            const auto weaker = std::min(bass_[tonic], bass_[third]);
            if (! (full.candidate & 1) && (full.candidate == scale.candidate || scale.margin < 0.01) &&
                weaker > 1.5 * bass_[full.root] &&
                weaker > 0.15 * std::accumulate(bass_.begin(), bass_.end(), 0.0))
                return base::SongTags::camelot(static_cast<int>(tonic), false);
            return 0;
        }
        const auto tonic = (scale.root + 5) % 12;
        const auto fifth = scale.root;
        if (bassWindows_ * 3 >= analysed_ || scale.fit < 0.70 ||
            pitchShare(chroma_, tonic) < 0.10 || pitchShare(chroma_, fifth) < 0.10)
            return 0;
        if (scale.candidate & 1)
        {
            if (midWindows_ < kMinChordWindows || pitchShare(chroma_, (tonic + 3) % 12) <= 0.06)
                return 0;
            const double second = pitchShare(lowMids_, (tonic + 2) % 12);
            const bool outerNotes = pitchShare(lowMids_, tonic) > 0.15 && pitchShare(lowMids_, fifth) > 0.10;
            if (second > 1.0 / 3 || (second > 0.10 && outerNotes))
                return base::SongTags::camelot(static_cast<int>(tonic), true);
        }
        else if (chroma_[tonic] > 0.90 * chroma_[fifth] && pitchShare(chroma_, (tonic + 11) % 12) > 0.18)
            return base::SongTags::camelot(static_cast<int>(tonic), false);
        return 0;
    }

    // A minor seventh chord can move by a semitone between phrases.
    // Only follow a well-defined bass pair when neither profile has a
    // strong fit. Tempo is still listening, so reuse its remaining audio.
    std::uint8_t checkBassChange(const Match& scale, const Match& full)
    {
        if (bassWindows_ * 3 < analysed_ || full.fit < 0.60 || full.fit >= 0.85 || scale.fit >= 0.80)
            return 0;
        const auto root = (full.root + ((full.candidate & 1) ? 0 : 9)) % 12;
        const auto third = (root + 3) % 12;
        if (pitchShare(bass_, root) < 0.20 || pitchShare(bass_, third) < 0.20 ||
            pitchShare(chroma_, third) < 0.10 || pitchShare(chroma_, (root + 10) % 12) < 0.08)
            return 0;
        tail_ = true;
        lowerBass_ = upperBass_ = {};
        pairedWindows_ = 0;
        minorRoot_ = static_cast<int>(root);
        return base::SongTags::camelot(minorRoot_, true);
    }

    // Test the two most common alternatives to a major chord with
    // a strong fifth. Look for the leading tone below a minor tonic
    // or a stable major tonic in the next register.
    std::uint8_t supportingTonic(const Bands& bands, const Match& scale) const
    {
        const auto& [full, upper] = bands;
        if (full.fit < 0.60 || (full.candidate & 1))
            return 0;
        const auto tonic = (full.root + 5) % 12;
        const auto leading = (tonic + 11) % 12;
        // A low chord and its bass can both suggest major even when
        // the few treble notes outline the relative minor tonic.
        if (scale.fit < 0.60 && full.margin > 0.20 && highWindows_ * 3 < analysed_ &&
            pitchShare(high_, (full.root + 9) % 12) > 0.125 &&
            (pitchShare(bass_, full.root) < 0.25 || bass_[(full.root + 9) % 12] > 0.5 * bass_[full.root]) &&
            upper.candidate == full.candidate && match(upperBass_).candidate == full.candidate)
            return full.candidate - 1;
        if (scale.fit < 0.80 && midWindows_ >= kMinChordWindows && pitchShare(chroma_, tonic) > 0.10 &&
            pitchShare(chroma_, leading) > 0.125 && pitchShare(lowMids_, tonic) > 0.25)
            return base::SongTags::camelot(static_cast<int>(tonic), true);
        if (full.margin < 0.06 && bassWindows_ * 2 >= analysed_ && midWindows_ >= kMinChordWindows)
        {
            const auto mids = match(lowMids_);
            if (mids.fit >= 0.65 && mids.root == tonic && ! (mids.candidate & 1))
                return mids.candidate;
        }
        if (scale.fit >= 0.80 && scale.candidate == full.candidate && bassWindows_ * 5 < analysed_)
        {
            if (upper.fit >= 0.60 && upper.candidate + 1 == full.candidate)
            {
                const auto high = match(high_);
                if (high.candidate == upper.candidate && high.fit >= 0.70)
                    return high.candidate;
            }
        }
        return 0;
    }

    // Check two intervals against the same total. Never treat an
    // empty register as support for a chord.
    static bool supportsPair(const Chroma& band, std::size_t a, double minA, std::size_t b, double minB)
    {
        const auto sum = std::accumulate(band.begin(), band.end(), 0.0);
        return band[a] > minA * sum && band[b] > minB * sum;
    }

    // A strong scale can have a different root from the loudest chord.
    // Require supporting intervals outside the winning register.
    std::uint8_t scaleTonic(const Match& scale, const Bands& bands) const
    {
        const auto root = scale.root;
        if (scale.fit < 0.75 || bassWindows_ < kMinChordWindows)
            return 0;
        if (scale.candidate & 1)
        {
            if (bands.full.fit >= 0.75 && bands.full.candidate == scale.candidate &&
                bands.upper.candidate == scale.candidate && pitchShare(bass_, root) > 0.20 &&
                pitchShare(chroma_, (root + 3) % 12) > 0.15)
                return scale.candidate;
        }
        else if (scale.fit >= 0.85 && bassWindows_ * 2 >= analysed_ &&
                 supportsPair(chroma_, (root + 4) % 12, 0.20, (root + 7) % 12, 0.10))
            return scale.candidate;

        // A sustained subdominant in the bass can outweigh the
        // tonic. Look for a recurring major triad in the treble.
        if (scale.fit >= 0.80 && bassWindows_ * 2 < analysed_ && highWindows_ * 4 >= analysed_ * 3 &&
            recurringWindows_ >= kMinChordWindows)
        {
            const auto repeated = match(recurring_);
            if (repeated.candidate && ! (repeated.candidate & 1) &&
                pitchShare(bass_, (repeated.root + 5) % 12) > 0.40 &&
                pitchShare(chroma_, (repeated.root + 7) % 12) > 0.10 && match(high_).candidate == repeated.candidate)
                return repeated.candidate;
        }
        return 0;
    }

    // In a quiet or noisy mix, agreement between octaves is more
    // informative than the strongest partial in the full spectrum.
    std::uint8_t bassTonic(const Match& scale, const Match& full) const
    {
        if (full.fit < 0.50)
        {
            const auto low = match(lowerBass_);
            if (low.fit >= 0.55)
            {
                const auto upper = match(upperBass_);
                if (upper.fit >= 0.55 && low.candidate == upper.candidate)
                    return low.candidate;
            }
        }
        if (clearWindows_ * 4 >= analysed_ * 3 && recurringWindows_ >= kMinChordWindows)
        {
            const auto repeated = match(recurring_);
            if (repeated.candidate && ! (repeated.candidate & 1) &&
                pitchShare(lowerBass_, repeated.root) > 0.15 &&
                pitchShare(recurring_, (repeated.root + 7) % 12) > 0.15)
                return repeated.candidate;
        }
        // With a noisy opening the fifth may only be audible above
        // the bass. Require the same tonic in the mix and the bass.
        if (bassWindows_ < 4)
            return 0;
        const auto root = loudest(bass_);
        if (scale.fit < 0.60 && full.fit >= 0.75 && clearWindows_ * 4 < analysed_ &&
            highWindows_ >= kMinChordWindows && pitchShare(bass_, root) > 0.25 &&
            pitchShare(chroma_, root) > 0.10 && supportsPair(high_, (root + 3) % 12, 0.20, (root + 7) % 12, 1.0 / 12))
            return base::SongTags::camelot(static_cast<int>(root), true);
        if (bassWindows_ < kMinChordWindows)
            return 0;
        const bool major = bassWindows_ * 2 >= analysed_ && full.key && ! (full.key & 1);
        if (major || scale.fit >= 0.80)
        {
            const auto bass = match(bass_);
            if (major && bass.candidate == full.key && match(lowerBass_).candidate == full.key)
                return full.key;
            // The minor and its relative major are adjacent in the same Camelot pair.
            if (scale.fit >= 0.80 && (bass.candidate & 1) &&
                (scale.candidate == bass.candidate + 1 || full.candidate == bass.candidate + 1) &&
                pitchShare(bass_, bass.root) > 0.40)
                return bass.candidate;
        }
        // A bass fifth and a recurrent minor third above the root
        // can settle a full-band match dominated by overtones.
        if (supportsPair(bass_, root, 0.25, (root + 7) % 12, 0.15))
        {
            const auto thirdAndFifth = [root](const Chroma& band) {
                return supportsPair(band, (root + 3) % 12, 0.20, (root + 7) % 12, 0.10);
            };
            if ((highWindows_ >= kMinChordWindows && thirdAndFifth(high_)) ||
                (recurringWindows_ >= kMinChordWindows && thirdAndFifth(recurring_)))
                return base::SongTags::camelot(static_cast<int>(root), true);
        }
        if (narrowWindows_ >= kMinChordWindows)
        {
            const auto sharp = match(narrowTones_);
            if ((sharp.candidate & 1) && pitchShare(lowerBass_, sharp.root) > 0.25 &&
                pitchShare(chroma_, (sharp.root + 7) % 12) > 0.20)
                return sharp.candidate;
        }
        return 0;
    }

    static std::size_t loudest(const Chroma& band)
    {
        return static_cast<std::size_t>(std::max_element(band.begin(), band.end()) - band.begin());
    }

    // In a sparse treble, the loudest low pitch may be the fifth.
    // Check the remaining chord tones outside its register and require
    // support for the root before changing the key.
    std::uint8_t bassFifth() const
    {
        const auto sub = loudest(lowerBass_);
        const auto major = (sub + 5) % 12;
        if (pitchShare(lowerBass_, sub) > 1.0 / 6 && pitchShare(voices_, sub) > 0.125 &&
            pitchShare(lowMids_, (major + 4) % 12) > 0.20 && pitchShare(upperBass_, major) > 1.0 / 12)
            return base::SongTags::camelot(static_cast<int>(major), false);

        const auto lead = loudest(chroma_);
        const auto minor = (lead + 5) % 12;
        if (pitchShare(chroma_, lead) > 0.20 && pitchShare(upperBass_, (minor + 3) % 12) > 1.0 / 12 &&
            supportsPair(voices_, minor, 0.075, (minor + 10) % 12, 1.0 / 12))
            return base::SongTags::camelot(static_cast<int>(minor), true);
        return 0;
    }

    // A few sharp peaks are enough to distinguish a thin pitched
    // passage from a single voice. Find the minor triad with both
    // fourth and fifth present, even when the fourth is the loudest.
    std::uint8_t minorWithFourth() const
    {
        if (clearWindows_ < 3 || windows_ * 6 > analysed_ * 5 ||
            bassWindows_ * 5 >= analysed_ || highWindows_ * 2 < analysed_)
            return 0;
        const double total = std::accumulate(chroma_.begin(), chroma_.end(), 0.0);
        std::uint8_t answer = 0;
        for (std::size_t root = 0; root < chroma_.size(); ++root)
        {
            if (chroma_[root] <= total / 8 || chroma_[(root + 5) % 12] <= total / 8 ||
                chroma_[(root + 7) % 12] <= total / 8)
                continue;
            const double third = chroma_[(root + 3) % 12];
            if (third <= total / 12 || third <= 1.5 * chroma_[(root + 4) % 12])
                continue;
            if (answer)
                return 0; // Two plausible roots. Keep the normal comparison.
            answer = base::SongTags::camelot(static_cast<int>(root), true);
        }
        return answer;
    }

    // Test independent parts of the spectrum before extending a weak
    // opening. Require about three seconds with both bass octaves.
    std::uint8_t openingTonic(const Match& scale, const Bands& bands) const
    {
        if (windows_ < kMinChordWindows || pairedWindows_ < kMinChordWindows)
            return 0;
        const auto& full = bands.full;
        if (scale.fit < 0.65 && bands.upper.fit < 0.65 && highWindows_ * 2 < analysed_ &&
            voiceWindows_ * 2 >= analysed_ && midWindows_ >= kMinChordWindows)
        {
            if (auto tonic = bassFifth())
                return tonic;
        }
        if (auto key = scaleTonic(scale, bands))
            return key;
        if (auto bass = bassTonic(scale, full))
            return bass;
        const bool bright = highWindows_ * 4 >= analysed_ * 3 && clearWindows_ < 2;
        const bool pitchedBass = bassWindows_ >= kMinChordWindows && scale.fit < 0.80;
        if ((bright || bassWindows_ >= kMinChordWindows) && voiceWindows_ >= kMinChordWindows)
        {
            const auto voices = match(voices_);
            if (voices.root == full.root && ! (voices.candidate & 1) && voices.fit >= 0.70 &&
                bassWindows_ >= kMinChordWindows &&
                supportsPair(chroma_, voices.root, 0.20, (voices.root + 5) % 12, 0.10) &&
                pitchShare(lowMids_, voices.root) < 0.05)
                return voices.candidate;
            if (bright && voices.candidate)
            {
                // Major sixth and relative minor triads share two
                // pitches. Look for the major second and fifth as well.
                const auto major = (voices.root + ((voices.candidate & 1) ? 3 : 0)) % 12;
                if (supportsPair(chroma_, major, 0.10, (major + 2) % 12, 0.10) &&
                    pitchShare(chroma_, (major + 7) % 12) > 0.05)
                    return base::SongTags::camelot(static_cast<int>(major), false);
            }
            if (pitchedBass && (voices.candidate & 1))
            {
                const auto root = voices.root;
                if (supportsPair(chroma_, root, 0.15, (root + 2) % 12, 0.125) &&
                    supportsPair(bass_, root, 0.15, (root + 7) % 12, 0.15))
                    return voices.candidate;
            }
        }
        // When the third is quiet a prominent second can obscure the
        // mode. Only let the low mids settle it if the bass is sparse
        // and they do not contradict a chord confirmed by the scale.
        if (bassWindows_ * 2 < analysed_ && midWindows_ * 2 >= analysed_)
        {
            const auto mids = match(lowMids_);
            if (bassWindows_ >= kMinChordWindows && full.key && full.key == scale.candidate &&
                full.key != mids.candidate)
                return 0;
            if (mids.fit >= 0.65 && ! (mids.candidate & 1))
            {
                const auto root = mids.root, fifth = (root + 7) % 12;
                if (supportsPair(chroma_, root, 0.15, (root + 2) % 12, 0.125) &&
                    pitchShare(chroma_, (root + 4) % 12) < 0.10 && pitchShare(chroma_, fifth) > 0.10 &&
                    supportsPair(lowMids_, root, 0.15, fifth, 0.15))
                    return mids.candidate;
            }
        }
        return 0;
    }

    // Resolve relative keys only after hearing both bass octaves.
    // In a thin mix, require the upper bass to agree with the voices
    // that persist across adjacent windows.
    std::uint8_t bassSupport(const Bands& bands, const Match& scale) const
    {
        const auto& [full, upper] = bands;
        if (pairedWindows_ < kMinChordWindows)
            return 0;
        // When the scale is incomplete, a chord shared between the
        // bass and sustained voices can still resolve a close call.
        if (! scale.candidate && upper.fit < 0.65 && bassWindows_ >= 4 && windows_ * 10 >= 9 * analysed_)
        {
            const auto supported = [this](const Match& chord) {
                const auto root = chord.root;
                return chord.candidate && ! (chord.candidate & 1) &&
                       supportsPair(bass_, root, 0.10, (root + 7) % 12, 0.15) &&
                       supportsPair(voices_, root, 1.0 / 12, (root + 4) % 12, 0.125);
            };
            if (supported(full))
                return full.candidate;
            if (upper.candidate != full.candidate && supported(upper))
                return upper.candidate;
        }
        if (scale.fit < 0.60 && highWindows_ * 2 >= analysed_)
        {
            if (bassWindows_ * 4 >= analysed_ && pitchShare(high_, loudest(high_)) > 0.18)
            {
                const auto high = match(high_);
                if ((high.candidate & 1) && supportsPair(high_, high.root, 0.18, (high.root + 7) % 12, 0.18))
                    return high.candidate;
            }
            // A quieter root below a prominent minor third can
            // disappear in the combined spectrum.
            if (bassWindows_ * 5 < analysed_ && midWindows_ >= kMinChordWindows)
            {
                const auto root = loudest(lowMids_);
                const auto third = (root + 3) % 12;
                if (pitchShare(lowMids_, root) > 0.30 && pitchShare(high_, third) > 0.20 &&
                    pitchShare(chroma_, root) > 0.10 && chroma_[third] > 2 * chroma_[(root + 4) % 12])
                    return base::SongTags::camelot(static_cast<int>(root), true);
            }
        }
        // When upper notes are intermittent, require the low mids to
        // confirm the same chord before breaking a tie in the mix.
        if (windows_ >= kMinChordWindows && upperWindows_ < 5 && midWindows_ >= 3 &&
            upper.fit >= 0.50 && full.margin < kMinMargin)
        {
            const auto mids = match(lowMids_);
            if (mids.fit >= 0.60 && mids.key == upper.candidate)
                return mids.key;
        }
        if (! (full.candidate & 1) && full.fit >= 0.55 && bassWindows_ * 5 < analysed_ &&
            scale.fit < 0.60 && highWindows_ * 4 >= analysed_ * 3 && clearWindows_ < 3)
        {
            const auto bass = match(upperBass_);
            if (bass.candidate + 1 == full.candidate && bass.fit >= 0.45 &&
                pitchShare(chroma_, (full.root + 10) % 12) > 0.05 && pitchShare(chroma_, full.root) < 0.16)
                return bass.candidate;
        }
        if (scale.candidate && scale.fit < 0.60 && clearWindows_ >= 4 && full.fit < 0.60 && (scale.candidate & 1) &&
            scale.candidate + 1 == full.candidate && full.candidate == upper.candidate)
            return scale.candidate;
        if (! (full.candidate & 1) && scale.candidate + 1 == full.candidate && scale.fit >= 0.50 &&
            upper.fit < 0.65 && bassWindows_ >= 2 && bassWindows_ * 3 < analysed_ && match(narrowTones_).candidate == full.candidate &&
            pitchShare(chroma_, (full.root + 9) % 12) >= 0.08)
            return full.candidate;
        if (upper.fit < 0.50 && bassWindows_ * 3 >= analysed_ && full.fit >= 0.50 &&
            scale.candidate && scale.fit < 0.75)
        {
            const auto bass = match(upperBass_);
            if ((bass.candidate & 1) && bass.fit >= 0.50 && bass.margin >= 0.05)
                return bass.candidate;
        }
        if (scale.fit < 0.40 && bassWindows_ * 5 < analysed_ && voiceWindows_ * 2 >= analysed_ && windows_ * 4 >= analysed_ * 3)
        {
            const auto bass = match(upperBass_);
            if (bass.candidate == full.candidate && bass.fit >= 0.50 && (bass.fit >= 0.65 || bass.margin >= 0.10))
            {
                const auto voices = match(voices_);
                if (voices.fit >= 0.65 && voices.candidate == full.candidate)
                    return voices.candidate;
            }
        }
        return 0;
    }

    // Resolve the scale against the uncompressed chord. Relative keys
    // share their scale, so check which tonic actually stands out.
    std::uint8_t openingHarmony(const Match& scale, const Bands& bands, detail::OpeningVote vote) const
    {
        const auto& [full, upper] = bands;
        if (scale.fit >= 0.60 && full.fit >= 0.65)
        {
            if (auto resolution = dominantResolution(scale, full))
                return resolution;
            if (auto relative = relativeTonic(scale, full))
                return relative;
        }
        if (auto tonic = supportingTonic(bands, scale))
            return tonic;
        // The minor third and seventh together in the bass can settle
        // a tie with the relative major even if the chord changes.
        if (scale.fit >= 0.75 && scale.margin < 0.05 && bassWindows_ >= 3 && bassWindows_ * 3 <= analysed_)
        {
            const auto minor = (scale.root + ((scale.candidate & 1) ? 0 : 9)) % 12;
            const auto seventh = (minor + 10) % 12;
            if (pitchShare(chroma_, seventh) > 0.15 && supportsPair(bass_, seventh, 0.25, (minor + 3) % 12, 0.15))
                return base::SongTags::camelot(static_cast<int>(minor), true);
        }
        const bool minorSeventh = (full.candidate & 1) && full.fit >= 0.75 && scale.fit >= 0.80 &&
                                  scale.margin < 0.05 && bassWindows_ * 3 <= analysed_ &&
                                  pitchShare(chroma_, (full.root + 10) % 12) > 0.10;
        if (minorSeventh && scale.candidate == full.candidate + 1 &&
            pitchShare(chroma_, (full.root + 10) % 12) > 0.125)
            return full.candidate;
        if (vote.key && supportsVote(vote, scale, full))
            return vote.key;
        if (scale.fit < 0.60)
            return scale.candidate ? pedalHarmony(full) : 0;
        if (full.fit < 0.65)
            return 0;
        const bool stronger = chroma_[full.root] > chroma_[scale.root];
        // The same Camelot number pairs a major key with its relative minor.
        const auto number = [](const Match& m) { return (m.candidate + 1) / 2; };
        const bool sameScale = number(full) == number(scale);
        if (clearWindows_ * 4 >= analysed_ * 3 && bassWindows_ * 2 < analysed_ &&
            full.margin < 0.05 && scale.margin < 0.05 &&
            highWindows_ * 2 >= analysed_ && pairedWindows_ >= kMinChordWindows)
        {
            const auto bass = match(upperBass_);
            if (bass.fit >= 0.60 && bass.candidate == match(voices_).candidate && number(bass) != number(full))
                return bass.candidate;
        }
        if (scale.fit >= 0.65 && full.margin < 0.10 && scale.margin < 0.05 &&
            scale.candidate != full.candidate && pairedWindows_ >= kMinChordWindows)
        {
            const auto bass = match(upperBass_);
            if (bass.fit >= 0.65 && bass.candidate == scale.candidate && match(narrowTones_).candidate == scale.candidate)
                return scale.candidate;
        }
        if (sameScale && minorSeventh)
            return full.candidate;
        if (sameScale && full.candidate != scale.candidate)
        {
            if (! (full.candidate & 1) && bassWindows_ * 3 < analysed_ && upper.fit < 0.65 &&
                match(narrowTones_).candidate == full.candidate && pitchShare(chroma_, (full.root + 9) % 12) >= 0.08)
                return full.candidate;
            // A loud third alone can imply the relative major.
            // Require pitched bass in several windows to back a switch.
            if (full.margin >= 0.10 && stronger && bassWindows_ >= 3)
                return full.candidate;
            if (full.margin < 0.05 && chroma_[scale.root] > chroma_[full.root] &&
                (! bassWindows_ || scale.margin >= 0.01))
                return scale.candidate;
        }
        const bool bass = bassWindows_ * 2 >= analysed_;
        // If both rankings are tied, look for a different scale, leaving
        // relative major and minor to the tonic check above. Use the low
        // mids and clear peaks over a bass line, or recurring voices
        // and treble when the opening has little bass.
        const int paired = bass ? std::min(midWindows_, clearWindows_) : std::min(voiceWindows_, recurringWindows_);
        if (full.margin < 0.04 && scale.margin < 0.05 && paired >= kMinChordWindows &&
            (bass ? scale.margin >= 0.01 && full.candidate != scale.candidate
                  : upper.candidate == full.candidate))
        {
            const auto first = match(bass ? lowMids_ : voices_);
            const auto other = match(bass ? clearTones_ : recurring_);
            if (first.fit >= 0.70 && other.fit >= 0.70 && first.candidate == other.candidate &&
                number(first) != number(full) && number(first) != number(scale))
                return first.candidate;
        }
        // With bass in most windows a strong scale can settle a
        // tie before a change of chord skews the next reading.
        if (bass && scale.fit >= 0.70 && full.margin >= 0.05 &&
            (full.candidate == scale.candidate || (! sameScale && scale.margin >= 0.01 && scale.fit > full.fit)))
            return scale.candidate;

        // Otherwise require the stronger root across adjacent windows
        // and in the low mids before overruling the scale.
        if (! stronger || midWindows_ < kMinChordWindows || voiceWindows_ * 2 < analysed_)
            return 0;
        const auto voices = match(voices_);
        if (voices.fit < 0.65 || voices.candidate != full.candidate)
            return 0;
        const auto mids = match(lowMids_);
        if (mids.candidate == full.candidate && mids.fit >= 0.45 &&
            std::max(full.margin, mids.margin) >= 0.05)
            return full.candidate;
        return 0;
    }

    // While tempo still needs contiguous audio, a weak reading can use
    // the entire 24 s budget. Keep the accumulated notes for a tie.
    // Only start a new phrase when an isolated chord may be misleading.
    enum class Extension { None, Chord, Scale, Fresh, Modulation };

    Extension extensionFor(const Match& scale, const Bands& bands) const
    {
        const auto& [full, upper] = bands;
        if ((full.candidate & 1) && scale.fit < 0.70 && full.margin >= 0.07 && full.fit >= 0.70 &&
            bassWindows_ * 3 >= analysed_ && upper.fit >= 0.70)
            return Extension::Modulation;
        if (! scale.candidate && full.fit < 0.60 && upper.fit < 0.55 && highWindows_ * 2 >= analysed_)
            return Extension::Chord;
        if (scale.fit >= 0.60 && scale.fit < 0.75 && full.fit >= 0.70 && full.fit > scale.fit &&
            ! (full.candidate & 1) && bassWindows_ * 5 < analysed_ && highWindows_ * 2 >= analysed_ &&
            upper.fit >= 0.70)
            return Extension::Fresh;
        // A relative major above a weak minor tonic can pull a longer
        // scale estimate off the root. Keep the chord check in that case.
        const bool relativeMajor = (full.candidate & 1) && upper.candidate == full.candidate + 1;
        if (scale.fit >= 0.50 && scale.fit < 0.60 && full.fit < 0.65 &&
            ((scale.margin >= 0.10 && upper.fit >= 0.50) || (scale.candidate == full.candidate && ! relativeMajor)))
            return Extension::Scale;
        return Extension::None;
    }

    std::uint8_t finishExtension(Extension which, std::uint8_t intro)
    {
        if (which == Extension::Modulation)
        {
            // A different scale must win convincingly on its own.
            const auto scale = scaleMatch();
            return scale.fit >= 0.70 && scale.margin >= 0.05 ? scale.candidate : intro;
        }
        if (which == Extension::Chord)
        {
            const auto chord = mixMatch();
            if (chord.fit >= 0.35 && chord.margin >= 0.015)
                return chord.candidate;
            if (auto key = finishExcerpt())
                return key;
            return intro;
        }
        const auto next = which == Extension::Scale ? scaleMatch() : mixMatch();
        return next.fit >= 0.55 && next.margin >= 0.025 ? next.candidate : intro;
    }

    bool thinHarmony(const Match& scale, const Match& full, bool sequential) const
    {
        // On a close call with pitched bass, keep those windows in
        // the running scale instead of starting over mid-phrase.
        if (sequential && bassWindows_ >= 2 && scale.margin < 0.05)
            return false;
        return scale.margin >= 0.01 && full.fit >= 0.65 && full.fit > scale.fit &&
               bassWindows_ * 5 < analysed_ && highWindows_ * 2 >= analysed_;
    }

    // Once a phrase covers several notes, a loud third or fifth can
    // outweigh the tonic. Compress the pitch totals and give the other
    // scale degrees more influence than in the chord profiles.
    Match scaleMatch()
    {
        opening_ = false;
        if (upperWindows_ < 12 || upperWindows_ * 2 < analysed_)
            return {};
        const auto total = std::accumulate(chroma_.begin(), chroma_.end(), 0.0);
        const auto present = [total](double v) { return v > 0.06 * total; };
        if (std::count_if(chroma_.begin(), chroma_.end(), present) < 5)
            return {};

        Chroma notes;
        std::transform(chroma_.begin(), chroma_.end(), notes.begin(), [](double v) { return std::sqrt(v); });
        const double mean = std::accumulate(notes.begin(), notes.end(), 0.0) / 12;
        double energy = 0;
        std::array<double, 24> shifted;
        for (std::size_t i = 0; i < notes.size(); ++i)
        {
            const double v = notes[i] - mean;
            shifted[i] = shifted[i + 12] = v;
            energy += v * v;
        }
        // A nearly flat spectrum gives no reliable scale.
        if (energy < 0.04 * total)
            return {};

        // Give the third more weight than the fifth to separate relative
        // keys. Both profiles permute the same weights, so normalize once.
        constexpr double major[] = {4,-1,2,-2,3.5,2,-1,3,-1,2,-1,1};
        constexpr double minor[] = {4,-1,2,3.5,-2,2,-1,3,1,-1,2,-1};
        static constexpr Profile profiles[] {Profile(major), Profile(minor)};
        const double inverse = 1.0 / std::sqrt(profiles[0].norm * energy);
        return rank([&](int root, bool minorKey) {
            const auto& w = profiles[minorKey].weight;
            return std::inner_product(w.begin(), w.end(), shifted.begin() + root, 0.0) * inverse;
        });
    }

    // Called only for a long browser excerpt at its second checkpoint.
    // Repeated early readings can follow the same drum loop or mistake a
    // minor triad for its relative major when the third is the loudest note.
    std::uint8_t resolveOpening(std::uint8_t first, std::uint8_t now, const Bands& bands)
    {
        opening_ = false;
        if (upperWindows_ < 8 || upperWindows_ * 3 < windows_)
            return 0;
        const auto& [full, upper] = bands;
        // With weak harmony the first reading often flips between
        // neighbouring chords. Look for the same pitches two octaves apart.
        if (pairedWindows_ >= 8 && upper.fit < 0.60 && full.candidate &&
            bassWindows_ * 3 >= analysed_ && highWindows_ * 2 >= analysed_)
        {
            Chroma common {};
            for (std::size_t i = 0; i < common.size(); ++i)
                common[i] = std::sqrt(lowerBass_[i] * upperBass_[i]);
            const auto chord = match(common);
            if (chord.key && chord.fit >= 0.70 && chord.margin >= 0.08 && full.fit < 0.50 &&
                (chord.key == full.candidate || chord.key == match(voices_).candidate))
                return chord.key;
            if (full.margin < 0.15 && upper.fit < 0.50 && (chord.key & 1) &&
                chord.fit >= 0.55 && chord.margin >= 0.05 &&
                pitchShare(common, chord.root) > 1.0 / 12 && match(bass_).key != full.candidate &&
                chroma_[(chord.root + 3) % 12] > chroma_[(chord.root + 4) % 12])
                return chord.key;
        }
        // Keep the normal tempo scan contiguous. Start a fresh bass
        // comparison only if neither register could resolve the intro.
        if (! full.key && ! upper.key && bassWindows_ * 2 >= analysed_ && full.fit >= 0.60)
        {
            tail_ = true;
            lowerBass_ = upperBass_ = {};
            pairedWindows_ = 0;
        }
        if (! heldChord())
        {
            if (auto answer = openingChord(first, full, upper))
                return answer;
        }
        if (upperWindows_ * 2 < analysed_ || first != now)
            return 0;
        if (now && now == full.key && ! upper.key && highWindows_ * 2 < analysed_ && steadyWindows_ >= 8)
        {
            // The kick can swamp a sparse melody. Require a decisive fit
            // from sustained peaks outside the lowest octave.
            const auto steady = match(steady_);
            if (steady.key && steady.fit >= 0.65 && steady.margin >= 0.15)
                return steady.key;
        }
        if (bassWindows_ * 5 >= analysed_ || ! upper.key || (upper.key & 1) ||
            upper.fit < 0.60 || full.fit < 0.60 || (now && now != upper.key))
            return 0;
        const auto root = upper.root;
        const auto relative = (root + 9) % 12;
        const auto minor = base::SongTags::camelot(static_cast<int>(relative), true);
        if (full.candidate != upper.key && full.candidate != minor)
            return 0;

        // The two triads share the major tonic and third. Require the
        // relative minor tonic to outweigh the major fifth in both bands.
        const auto supportsMinor = [&](const Chroma& h) {
            const double mean = std::accumulate(h.begin(), h.end(), 0.0) / 12;
            return h[relative] > 1.5 * h[(root + 7) % 12] &&
                   h[relative] > mean && h[root] > mean && h[(root + 4) % 12] > 0.8 * mean;
        };
        return supportsMinor(chroma_) && supportsMinor(harmony_) ? minor : 0;
    }

    // The tempo detector still needs contiguous audio. Give those last
    // windows more weight if the initial key had little support.
    bool followOpening(std::uint8_t tone, const Match& full)
    {
        if (tone != full.key || (bassWindows_ * 5 >= analysed_ && full.margin >= 0.10))
            return false;
        for (auto& value : chroma_)
            value *= 0.5;
        return true;
    }

    // Tempo may settle at 21 seconds, before the next bass phrase
    // is clear. Use the remaining browser budget only for an unresolved
    // change. A confirmed move can still finish immediately.
    bool pendingBassChange() const
    {
        return minorRoot_ >= 0 && ! changedBass();
    }

    std::uint8_t finishOpening(std::uint8_t opening, bool requireStrong) const
    {
        if (minorRoot_ >= 0)
        {
            const auto changed = changedBass();
            return changed ? changed : opening;
        }
        if (requireStrong && (windows_ < kMinChordWindows || windows_ * 2 < analysed_))
            return opening;
        if (auto chord = sustainedTriad())
            return chord;
        if (singleTone())
            return opening;
        const auto full = match(chroma_);
        if (requireStrong)
            return full.key && full.fit >= 0.80 && full.margin >= 0.04 ? full.key : opening;
        return full.key && full.fit >= 0.65 && full.margin >= 0.035 ? full.key : opening;
    }

    // If the opening was tied, use the bass that arrived afterwards.
    // A relative major without its third is weak evidence against a
    // minor tonic heard in both octaves.
    std::uint8_t finishExcerpt() const
    {
        if (singleTone())
            return 0;
        constexpr int minPairedWindows = 6; // about three seconds of bass in both octaves
        if (tail_ && pairedWindows_ >= minPairedWindows && windows_ * 2 >= analysed_)
        {
            const auto low = match(lowerBass_);
            if (low.key && ! (low.key & 1) && low.fit >= 0.70)
            {
                const auto relative = (low.root + 9) % 12;
                const auto third = (low.root + 4) % 12;
                if (lowerBass_[relative] > 1.5 * lowerBass_[third] && upperBass_[relative] > upperBass_[third] &&
                    lowerBass_[relative] > std::accumulate(lowerBass_.begin(), lowerBass_.end(), 0.0) / 12 &&
                    upperBass_[relative] > std::accumulate(upperBass_.begin(), upperBass_.end(), 0.0) / 12)
                    return base::SongTags::camelot(static_cast<int>(relative), true);
            }
        }
        const auto pair = bands();
        if (pair.full.fit >= 0.65 && pair.full.margin < 0.05 && highWindows_ * 2 >= analysed_)
        {
            const auto high = match(high_);
            if (high.key && high.key == pair.full.candidate && high.fit >= 0.60 && high.margin >= 0.05)
                return high.key;
        }
        return result(pair, false);
    }

    Match mixMatch() const { return match(chroma_); }

    // Reuse both profile rankings throughout a checkpoint. Keep them
    // local so a seek or another spectrum can never reuse an old result.
    Bands bands() const
    {
        const auto full = mixMatch();
        const bool weakLong = upperWindows_ >= kLongScanWindows && full.fit < 0.60;
        return {full, match(harmony_, weakLong ? 1.20 : 1.35)};
    }

    std::uint8_t result() const { return result(bands(), false); }

    std::uint8_t result(const Bands& bands, bool provisional) const
    {
        // Require musical evidence in at least a fifth of the excerpt.
        if (windows_ < 3 || windows_ * 5 < analysed_)
            return 0;
        // A third louder than both the root and fifth can make a profile
        // prefer the relative key. For a clear, sustained three-note chord
        // identify its intervals directly, as in the opening check.
        if (auto chord = sustainedTriad())
            return chord;
        const auto& [full, upper] = bands;
        if (introKey_)
        {
            // Keep a strong full-song consensus, even when the intro
            // gives a decisive vote for another key.
            const bool settled = full.key && full.key == upper.key && std::min(full.fit, upper.fit) >= 0.75 &&
                                 std::min(full.margin, upper.margin) >= 0.10;
            if (! settled && (! introTieBreak_ || full.margin < 0.10))
                return introKey_;
        }
        if (full.fit == 0 || upperWindows_ * 5 < analysed_)
            return full.key;

        const bool longScan = upperWindows_ >= kLongScanWindows;
        const bool noisy = clearWindows_ * 5 < analysed_;
        if (longScan && ! noisy && full.fit >= 0.60)
            return full.key;

        // In a noisy mix even a good fit can follow the kick or bass. Require
        // about eight seconds of clear notes, and at least one window in 64.
        constexpr int minClearWindows = 16;
        if (longScan && full.fit >= 0.60 && full.key && clearWindows_ >= minClearWindows &&
            clearWindows_ * 64LL >= analysed_)
        {
            const auto clear = match(clearTones_);
            if (clear.key && clear.fit >= 0.70 && clearTones_[clear.root] >= 0.20 * clearWindows_ &&
                harmony_[clear.root] >= 0.125 * upperWindows_)
                return clear.key;
        }

        // A weak fit can hide a coherent chord above the bass. Only allow
        // less contrast with roughly half a minute of upper-band evidence.
        const bool weak = full.fit < 0.60;
        const bool preferUpper = weak ? upper.fit + 0.10 >= full.fit
                                      : longScan && full.fit < 0.70 && upper.margin >= 0.10 &&
                                            upper.fit + 0.15 >= full.fit;
        const auto choice = preferUpper && upper.key ? upper.key : full.key;
        // Compare the leading candidates even when a narrow margin kept
        // one of the matches below the reporting threshold.
        if (upper.candidate == full.candidate)
            return choice;
        const bool sameRoot = upper.key && full.key && full.root == upper.root;
        if (! noisy && ! sameRoot)
            return choice;
        return resolveConflict(full, upper, choice, noisy, sameRoot, provisional);
    }

private:
    static constexpr double kMinMargin = 0.025;
    static constexpr int kMinChordWindows = 6; // about three seconds of tonal evidence
    static constexpr int kLongScanWindows = 64;

    // Reuse the treble ranking across the opening checks. Give a
    // close result priority only with evidence from another register.
    std::uint8_t openingChord(std::uint8_t first, const Match& full, const Match& upper) const
    {
        const auto high = match(high_);
        if (auto answer = reinforced(full, upper, high))
            return answer;
        if (auto answer = corroborate(full, upper, high))
            return answer;
        // For interrupted phrases, compare coverage with the voiced
        // windows. Silence between them is not conflicting evidence.
        if (windows_ >= 10 && highWindows_ * 2 >= windows_ && voiceWindows_ * 2 >= windows_ &&
            full.key && full.key == upper.key && full.key == high.key &&
            full.fit >= 0.75 && upper.fit >= 0.65 && high.fit >= 0.70 &&
            ((full.key & 1) || (pitchShare(high_, (full.root + 4) % 12) > 0.09 &&
                               pitchShare(chroma_, (full.root + 3) % 12) < 0.04)) &&
            match(voices_).key == full.key)
            return full.key;
        if (upperWindows_ * 2 < analysed_)
            return 0;
        if (auto answer = sustained(first, full, upper, high))
            return answer;
        return chordAcrossBands(full, upper, high);
    }

    std::uint8_t changedBass() const
    {
        return pairedWindows_ >= kMinChordWindows ? detail::bassChange(minorRoot_, lowerBass_, upperBass_) : 0;
    }

    static double pitchShare(const Chroma& h, std::size_t note)
    {
        const auto mass = std::accumulate(h.begin(), h.end(), 0.0);
        return mass > 0 ? h[note] / mass : 0;
    }

    // A close full-mix result can have independent support in the
    // treble or the low mids. Check before falling back to a louder lead.
    std::uint8_t reinforced(const Match& full, const Match& upper, const Match& high) const
    {
        if (! full.candidate)
            return 0;
        if (full.candidate == high.candidate && full.fit >= 0.70 && high.fit >= 0.60 &&
            full.margin < 0.05 && upper.margin >= 0.10 && upper.candidate != full.candidate &&
            highWindows_ * 2 >= analysed_ && bassWindows_ * 5 >= analysed_)
            return full.candidate;
        if (midWindows_ * 2 < analysed_)
            return 0;
        const auto root = full.root;
        const auto third = (root + 4) % 12;
        if (! (full.candidate & 1) && full.fit >= 0.60 && pitchShare(lowMids_, root) > 0.12 &&
            pitchShare(lowMids_, third) > 0.12 && pitchShare(chroma_, root) > 0.10 &&
            pitchShare(chroma_, third) > 0.10 && chroma_[third] > 2 * chroma_[(root + 3) % 12] &&
            (pitchShare(lowMids_, (root + 7) % 12) > 0.12 || (upper.candidate == full.candidate && upper.fit < 0.55)))
            return full.candidate;
        if (high.key && ! (high.key & 1) && high.fit >= 0.60 && bassWindows_ * 5 < analysed_)
        {
            const auto relative = (high.root + 9) % 12;
            if (pitchShare(lowMids_, relative) > 0.25 && pitchShare(chroma_, relative) > 0.08 &&
                pitchShare(chroma_, high.root) > 0.08 && chroma_[high.root] > 2 * chroma_[(relative + 4) % 12] &&
                pitchShare(high_, (relative + 7) % 12) > 0.09)
                return base::SongTags::camelot(static_cast<int>(relative), true);
        }
        return 0;
    }

    // Require the tonic and its chord tones in different registers.
    // With sparse upper notes the full mix often follows the loudest
    // third or fifth while a quieter tonic persists in another band.
    std::uint8_t chordAcrossBands(const Match& full, const Match& upper, const Match& high) const
    {
        if (! full.candidate || highWindows_ < 3 || clearWindows_ * 4 >= analysed_ * 3)
            return 0;
        const auto root = full.root;
        if (highWindows_ * 2 < analysed_)
        {
            if (upper.fit >= 0.60 || pitchShare(chroma_, root) <= 0.15)
                return 0;
            const auto relative = (root + 9) % 12;
            if (full.candidate & 1)
            {
                const auto fourth = (root + 5) % 12;
                if (steadyWindows_ >= kMinChordWindows && pitchShare(steady_, fourth) > 0.14 && pitchShare(voices_, fourth) > 0.06 &&
                    pitchShare(chroma_, (fourth + 3) % 12) >= 0.04)
                    return base::SongTags::camelot(static_cast<int>(fourth), true);
                const auto below = (root + 8) % 12;
                if (pitchShare(chroma_, (root + 3) % 12) > 0.12 && pitchShare(upperBass_, below) > 0.08 &&
                    pitchShare(lowMids_, root) > 0.15 && pairedWindows_ >= 8)
                    return base::SongTags::camelot(static_cast<int>(below), false);
            }
            else if (pairedWindows_ >= 8 && pitchShare(high_, relative) >= 0.16 &&
                     pitchShare(lowerBass_, relative) >= 0.10 && pitchShare(chroma_, (root + 4) % 12) >= 0.10)
                return base::SongTags::camelot(static_cast<int>(relative), true);
            return 0;
        }
        // If the treble leads with the fifth, the low mids can
        // identify the missing root. Use the third to choose the mode.
        if (high.key && ! (high.key & 1) && high.fit >= 0.65 && midWindows_ * 2 >= analysed_)
        {
            const auto tonic = (high.root + 5) % 12;
            const auto third = (tonic + 4) % 12;
            if (high.fit >= 0.75 && full.fit < 0.65 && pitchShare(lowMids_, tonic) > 0.10 &&
                pitchShare(lowMids_, third) > 0.10 && pitchShare(chroma_, tonic) > 0.09 &&
                chroma_[third] > 1.5 * chroma_[(tonic + 3) % 12])
                return base::SongTags::camelot(static_cast<int>(tonic), false);
            if (pitchShare(lowMids_, tonic) > 0.20 && pitchShare(chroma_, tonic) >= 0.09 &&
                pitchShare(high_, (tonic + 3) % 12) >= 0.06 &&
                chroma_[(tonic + 3) % 12] > 1.4 * chroma_[third])
                return base::SongTags::camelot(static_cast<int>(tonic), true);
        }
        // Check the strongest note as a possible minor tonic when
        // the third is present only in intermittent lower voices.
        if (bassWindows_ * 5 < analysed_ && ! (full.candidate & 1) && midWindows_ >= kMinChordWindows &&
            midWindows_ * 3 < 2 * analysed_ && full.fit >= 0.65)
        {
            const auto lead = loudest(chroma_);
            const auto third = (lead + 3) % 12;
            const double fifth = pitchShare(chroma_, (lead + 7) % 12);
            if (pitchShare(chroma_, lead) >= 0.16 && fifth >= 0.07 && chroma_[third] > chroma_[(lead + 4) % 12] &&
                (pitchShare(lowMids_, third) > 0.10 || (lead == (root + 7) % 12 && fifth > 0.10)))
                return base::SongTags::camelot(static_cast<int>(lead), true);
        }
        if (upper.candidate && ! (upper.candidate & 1) && windows_ * 3 >= 2 * analysed_ &&
            full.fit >= 0.70 && upper.fit >= 0.70)
        {
            const auto tonic = (upper.root + 9) % 12;
            const auto minor = base::SongTags::camelot(static_cast<int>(tonic), true);
            if ((full.candidate == minor || full.margin < 0.05) &&
                minorTriad(chroma_, tonic) && minorTriad(harmony_, tonic) &&
                chroma_[upper.root] > 2 * chroma_[(tonic + 4) % 12] &&
                pitchShare(chroma_, tonic) > 0.13 && pitchShare(chroma_, (tonic + 7) % 12) > 0.12)
                return minor;
        }
        return 0;
    }

    // The same clear chord can dominate every register of a loop. In
    // that case keep the ordinary second check for a change of phrase.
    bool heldChord() const
    {
        return clearWindows_ * 2 >= analysed_ &&
               *std::max_element(chroma_.begin(), chroma_.end()) >
                   0.30 * std::accumulate(chroma_.begin(), chroma_.end(), 0.0);
    }

    // Require agreement with another register or the first checkpoint
    // before promoting a near tie to a reported key.
    std::uint8_t sustained(std::uint8_t first, const Match& full, const Match& upper, const Match& high) const
    {
        if (full.fit < 0.60)
            return 0;
        // The loudest upper note can be the fifth of the lower chord.
        if (highWindows_ * 2 <= analysed_ && (full.candidate & 1) && upper.key &&
            upper.root == (full.root + 7) % 12 && upper.fit >= 0.65)
            return full.candidate;
        if (bassWindows_ * 4 >= analysed_ && full.candidate != upper.candidate)
        {
            const auto bass = match(bass_);
            if ((bass.key & 1) && bass.fit >= 0.80 && bass.margin >= 0.08 && high.key == bass.key + 1)
                return bass.key;
        }
        if (full.margin >= 0.08 || upper.fit < 0.60)
            return 0;
        if (voiceWindows_ * 2 >= analysed_)
        {
            const auto voices = match(voices_);
            if (voices.fit >= 0.70)
            {
                if (first == voices.candidate && voices.margin >= 0.01 && first != full.candidate)
                    return first;
                if (upper.margin < 0.05 && bassWindows_ * 2 < analysed_ && recurringWindows_ * 2 >= analysed_)
                {
                    const auto recurring = match(recurring_);
                    if (recurring.candidate == voices.candidate && recurring.fit >= 0.70 &&
                        recurring.margin + voices.margin >= kMinMargin)
                        return voices.candidate;
                }
            }
        }
        if (upper.margin < 0.10 && narrowWindows_ * 2 >= analysed_ && midWindows_ * 2 >= analysed_)
        {
            const auto sharp = match(narrowTones_);
            const auto mids = match(lowMids_);
            if (sharp.key && sharp.key != full.key && sharp.key == mids.key && sharp.fit >= 0.70 &&
                mids.fit >= 0.70 && sharp.margin + mids.margin >= 0.10)
                return sharp.key;
        }
        if (full.candidate == upper.candidate && full.fit >= 0.70 && upper.fit >= 0.65 &&
            steadyWindows_ * 3 >= analysed_ && match(bass_).candidate == full.candidate)
        {
            const auto steady = match(steady_);
            if (steady.key == full.candidate && steady.fit >= 0.70)
                return steady.key;
        }
        return 0;
    }

    static bool minorTriad(const Chroma& h, std::size_t root)
    {
        const double mean = std::accumulate(h.begin(), h.end(), 0.0) / 12;
        const double third = h[(root + 3) % 12];
        return third > h[(root + 4) % 12] && std::min({h[root], third, h[(root + 7) % 12]}) > mean;
    }

    // At the second checkpoint only. An agreement across registers or
    // across successive spectra can spare a seek to an unrelated phrase.
    std::uint8_t corroborate(const Match& full, const Match& upper, const Match& high) const
    {
        // A single held chord is not independent confirmation. Let the
        // normal second section check whether it is only the intro.
        const double mass = std::accumulate(chroma_.begin(), chroma_.end(), 0.0);
        if (*std::max_element(chroma_.begin(), chroma_.end()) > 0.30 * mass)
            return 0;
        if (upper.key && upper.key != full.key && upper.fit >= 0.65)
        {
            // Do not let a kick or an isolated bass note decide a tie.
            if (! full.key && match(steady_).key == upper.key && steadyWindows_ * 2 >= analysed_)
                return upper.key;
            if (upper.fit >= 0.80 && upper.margin >= 0.15 && upper.fit > full.fit && ! bassWindows_)
                return upper.key;
            if (highWindows_ * 2 >= analysed_ && high.key == upper.key &&
                (upper.key & 1) && full.key && (upper.root == full.root || upper.key + 1 == full.key))
                return upper.key;
        }
        if (full.key && full.fit >= 0.70 && full.candidate == upper.candidate &&
            bassWindows_ * 2 >= analysed_ && match(bass_).key == full.key)
            return full.key;

        // A loud fifth can outweigh the tonic. Check for a complete
        // minor triad a fourth up, independently supported by narrow
        // partials or by the voices between the bass and treble.
        if (high.key && high.fit >= 0.65 && highWindows_ * 2 >= analysed_ &&
            (full.candidate == high.key || ((high.key & 1) && full.candidate == high.key + 1)))
        {
            const auto root = (high.root + 5) % 12;
            if (minorTriad(high_, root))
            {
                const auto minor = base::SongTags::camelot(static_cast<int>(root), true);
                if (narrowWindows_ * 2 >= analysed_ && minorTriad(narrowTones_, root))
                {
                    const auto sharp = match(narrowTones_);
                    if (sharp.key == minor && sharp.fit >= 0.50 && sharp.margin >= 0.04)
                        return minor;
                }
                if (narrowWindows_ * 2 >= analysed_ && minorTriad(chroma_, root) &&
                    minorTriad(harmony_, root) && minorTriad(narrowTones_, root) &&
                    chroma_[(root + 3) % 12] > 2 * chroma_[(root + 4) % 12])
                    return minor;
                if (midWindows_ * 2 >= analysed_ && minorTriad(chroma_, root) &&
                    bassWindows_ * 5 < analysed_ && full.margin < 0.10)
                {
                    const auto mids = match(lowMids_);
                    if (mids.candidate == minor && mids.fit >= 0.60)
                        return minor;
                }
            }
        }
        // When a bass line is absent, the treble and recurring pitches
        // can still identify a fifth. Let the lower voices set the mode.
        if (! bassWindows_ && full.fit < 0.55 && upper.fit < 0.55 && highWindows_ * 2 >= analysed_ &&
            recurringWindows_ * 2 >= analysed_)
        {
            const auto tonic = static_cast<std::size_t>(
                std::max_element(recurring_.begin(), recurring_.end()) - recurring_.begin());
            const auto fifth = (tonic + 7) % 12, third = (tonic + 3) % 12, major = (tonic + 4) % 12;
            if (pitchShare(high_, tonic) > 0.10 && pitchShare(high_, fifth) > 0.08 &&
                pitchShare(high_, major) < 1.0 / 12 && pitchShare(chroma_, fifth) > 0.10 &&
                pitchShare(chroma_, third) > 1.0 / 12 && chroma_[third] > chroma_[major] &&
                harmony_[third] > harmony_[major])
                return base::SongTags::camelot(static_cast<int>(tonic), true);
        }
        if (full.key && (full.fit < 0.60 || bassWindows_ * 5 >= analysed_ || highWindows_ < 8))
            return 0;
        const auto recurring = match(recurring_);
        if (! full.key && ! upper.key && recurringWindows_ * 2 >= analysed_)
        {
            // In a tie, pitches that persist across boundaries carry
            // more evidence than transient peaks in a single window.
            if (full.fit >= 0.60 && upper.fit >= 0.60 && recurring.key &&
                recurring.fit >= 0.70 && recurring.margin >= 0.06)
            {
                const auto voices = match(voices_);
                if (voiceWindows_ * 2 >= analysed_ && voices.fit >= 0.70 && voices.root == recurring.root)
                    return voices.candidate;
            }
            // A root and fifth can dominate the high register while
            // the third that establishes the mode sits lower.
            if (full.fit < 0.45 && upper.fit < 0.45 && high.key && high.key == recurring.key &&
                high.fit >= 0.60 && recurring.margin >= 0.10)
            {
                const auto root = high.root;
                const auto third = (root + 3) % 12, major = (root + 4) % 12;
                const double mean = std::accumulate(high_.begin(), high_.end(), 0.0) / 12;
                if (high_[root] > mean && high_[(root + 7) % 12] > mean && high_[major] < mean &&
                    chroma_[third] > chroma_[major] && harmony_[third] > harmony_[major] &&
                    harmony_[third] > std::accumulate(harmony_.begin(), harmony_.end(), 0.0) / 12)
                    return base::SongTags::camelot(static_cast<int>(root), true);
            }
        }
        if (! full.key)
            return 0;

        // A minor triad can be hidden by its relative major or by a
        // stronger major third in the accompaniment.
        if ((recurring.key & 1) && recurring.key == high.candidate && recurring.fit >= 0.60 &&
            recurring.margin >= 0.05 && recurringWindows_ * 2 >= analysed_ &&
            minorTriad(chroma_, recurring.root) && minorTriad(high_, recurring.root))
            return recurring.key;
        if (! (full.key & 1) && full.key == upper.key)
        {
            for (const auto root : {full.root, (full.root + 9) % 12})
                if ((root == full.root || high.root == root || (high.key && high.root == (root + 7) % 12)) &&
                    minorTriad(chroma_, root) && minorTriad(high_, root) &&
                    chroma_[(root + 3) % 12] > 1.5 * chroma_[(root + 4) % 12] &&
                    high_[(root + 3) % 12] > 1.5 * high_[(root + 4) % 12])
                    return base::SongTags::camelot(static_cast<int>(root), true);
        }
        return 0;
    }

    std::uint8_t resolveConflict(const Match& full, const Match& upper, std::uint8_t choice,
                                 bool noisy, bool sameRoot, bool provisional) const
    {
        // A recurring bass chord can be masked by a louder upper voice.
        // Require both a good fit and coverage of the tonal windows.
        constexpr int minBassWindows = 10, minHighWindows = 8;
        const auto bass = noisy && bassWindows_ >= 4 ? match(bass_) : Match {};
        if (bass.key && bassWindows_ >= minBassWindows && bassWindows_ * 5 >= windows_ && bass.fit >= 0.80)
            return bass.key;

        // Check above the low mids for a clearer chord or a more decisive
        // third when the two readings disagree on major versus minor.
        const auto high = highWindows_ >= 4 ? match(high_) : Match {};
        if (high.key && highWindows_ >= minHighWindows && highWindows_ * 8 >= analysed_)
        {
            if (! upper.key && high.fit >= 0.60 &&
                (high.root == full.root || (full.key && high.fit >= upper.fit + 0.10)))
                return high.key;
            if (noisy && full.key && full.fit < 0.60 && high.fit >= upper.fit + 0.20)
                return high.key;
            if (sameRoot && full.fit < 0.70 && high.key == upper.key && upper.margin > full.margin + 0.05)
                return high.key;
        }

        // A promising but short disagreement breaks the browser's streak.
        // Always return the best supported answer at the end of the scan.
        if (provisional && noisy && full.key)
        {
            if (bassWindows_ < minBassWindows && bass.key && bass.key != choice &&
                bass.root == full.root && bass.margin > 0.10)
                return 0;
            if (highWindows_ < minHighWindows && ! upper.key && high.key && high.key != choice && high.margin > 0.10)
                return 0;
        }
        return choice;
    }

    // Compare each key once, even when it has multiple profiles.
    template<typename Fit>
    static Match rank(Fit fit)
    {
        double best = 0, second = 0;
        std::size_t tonicIndex = 0;
        std::uint8_t choice = 0;
        for (int root = 0; root < 12; ++root)
            for (bool isMinor : {false, true})
            {
                const double score = fit(root, isMinor);
                if (score > best)
                {
                    second = best;
                    best = score;
                    tonicIndex = static_cast<std::size_t>(root);
                    choice = base::SongTags::camelot(root, isMinor);
                }
                else
                    second = std::max(second, score);
            }
        const auto candidate = choice;
        if (best < 0.45 || best - second < kMinMargin)
            choice = 0;
        return {best, best - second, tonicIndex, choice, candidate};
    }

    static Match match(const Chroma& chroma, double minContrast = 1.35)
    {
        const auto mean = std::accumulate(chroma.begin(), chroma.end(), 0.0) / 12;
        double energy = 0, strongest = 0;
        int distinct = 0;
        for (double v : chroma)
        {
            energy += (v - mean) * (v - mean);
            strongest = std::max(strongest, v);
            distinct += v > 0.8 * mean;
        }
        // Avoid assigning a key to one or two notes or a nearly flat pitch distribution.
        if (distinct < 3 || strongest < minContrast * mean)
            return {};
        // Give the recurring tonic more weight than the fifth, which is also
        // a strong bass harmonic. The third distinguishes parallel keys.
        // The second pair favors the fourth and fifth and gives the natural
        // seventh in minor extra weight while allowing the raised seventh.
        constexpr double major[] = {6,0,1,-2,3,1,-1,3,0,1,0,1};
        constexpr double minor[] = {6,0,1,3,-2,1,-1,3,1,0,1,1};
        constexpr double diatonicMajor[] = {6,0,1,-1,3,2,0,4,0,1,0,1};
        constexpr double diatonicMinor[] = {6,0,1,3,-1,2,0,4,1,0,2,1};
        // All roots use the same four profiles. Centre those once and
        // avoid dividing or taking a square root in the ranking loop.
        static constexpr Profile profiles[] {Profile(major), Profile(minor), Profile(diatonicMajor),
                                             Profile(diatonicMinor)};
        std::array<double, 4> inverse {};
        for (std::size_t i = 0; i < inverse.size(); ++i)
            inverse[i] = 1.0 / std::sqrt(profiles[i].norm * energy);
        std::array<double, 24> shifted {};
        for (std::size_t i = 0; i < chroma.size(); ++i)
            shifted[i] = shifted[i + 12] = chroma[i] - mean;
        const auto fit = [&](int root, int index) {
            const auto& w = profiles[index].weight;
            return std::inner_product(w.begin(), w.end(), shifted.begin() + root, 0.0) * inverse[index];
        };
        return rank([&](int root, bool minorKey) {
            return std::max(fit(root, minorKey ? 3 : 2), fit(root, minorKey ? 1 : 0));
        });
    }

    using Tones = std::array<float, 12>;
    static void voteFor(const Tones& tones, double vote, Chroma& chroma, int& windows)
    {
        const float mass = std::accumulate(tones.begin(), tones.end(), 0.0f);
        if (mass <= 0)
            return;
        ++windows;
        const float inverse = static_cast<float>(vote) / mass;
        for (std::size_t i = 0; i < tones.size(); ++i)
            chroma[i] += static_cast<double>(tones[i] * inverse);
    }

    // Compare normalized shares so a loud transient cannot dominate both
    // windows. Discard a note that appears on only one side of a boundary.
    static void overlap(const Tones& tones, Tones& previous, double vote, Chroma& out, int& windows)
    {
        const float mass = std::accumulate(tones.begin(), tones.end(), 0.0f);
        const float inverse = mass > 0 ? 1.0f / mass : 0.0f;
        Tones common {};
        for (std::size_t i = 0; i < tones.size(); ++i)
        {
            const float share = tones[i] * inverse;
            common[i] = std::min(previous[i], share);
            previous[i] = share;
        }
        voteFor(common, vote, out, windows);
    }

    // Estimate the fractional bin from the two sides of a Hann peak.
    float frequency(int k) const
    {
        const float left = std::sqrt(input_[k - 1]), right = std::sqrt(input_[k + 1]);
        return static_cast<float>(k) + 2 * (right - left) / (left + 2 * std::sqrt(input_[k]) + right);
    }

    // A kick can blur the top of a bass peak enough to fail narrow().
    // Compare octaves independently so a single loud partial gets no
    // vote of its own. Count occurrences in the opening. In a tie,
    // measure the prominence of new notes in the remaining windows.
    void bassOctaves()
    {
        const auto collect = [this](int first, int last, int startNote, Chroma& band) {
            bool heard = false;
            for (int k = first; k < last; ++k)
            {
                const float b = input_[k];
                if (b <= 0.001f || b <= input_[k - 1] || b <= input_[k + 1])
                    continue;
                const float sides = input_[k - 2] + input_[k + 2];
                if (sides >= 1.6f * b)
                    continue;
                const auto note = std::lround(69.0f + 12.0f * std::log2(frequency(k) * hz_ / 440.0f));
                if (note < startNote || note >= startNote + 12)
                    continue;
                const float weight = opening_ ? 1.0f : std::sqrt(b) * b / (b + 1.5f * sides);
                band[static_cast<std::size_t>(note % 12)] += static_cast<double>(weight);
                heard = true;
            }
            return heard;
        };
        // A0 and A2 during the opening, A1 and A2 after a tie.
        const int split = static_cast<int>(105 / hz_);
        const bool low = opening_ ? collect(static_cast<int>(25 / hz_), first_, 21, lowerBass_)
                                  : collect(first_, split + 2, 33, lowerBass_);
        if (collect(split, static_cast<int>(220 / hz_) + 1, 45, upperBass_) && low)
            ++pairedWindows_;
    }

    void analyse()
    {
        static const KeySpectrum spectrum;
        ++analysed_;
        spectrum.power(input_.data(), real_.data(), imag_.data(), opening_ ? 3 : first_ - 2, last_ + 2);
        if (opening_ || tail_)
            bassOctaves();
        float energy = 0, peak = 0, upperEnergy = 0, upperPeak = 0;
        int strongest = 0;
        for (int k = first_; k <= last_; ++k)
        {
            const float b = input_[k];
            energy += b;
            if (k >= mid_)
            {
                upperEnergy += b;
                if (b <= upperPeak || ! narrow(k))
                    continue;
                upperPeak = b;
            }
            else if (b <= peak || ! narrow(k))
                continue;
            if (b > peak)
            {
                peak = b;
                strongest = k;
            }
        }
        // If the bass peak straddles 100 Hz, its Hann main lobe is not noise in
        // the upper band. Otherwise a quiet chord just above it can be masked.
        if (strongest < mid_)
            for (int k = mid_; k <= strongest + 2; ++k)
                upperEnergy -= input_[k];
        // A sharp kick can dominate an otherwise noisy spectrum. Require a tonal
        // peak above 100 Hz as well, even if it is quiet compared with the bass.
        if (peak < 0.001f || peak < 0.018f * energy ||
            upperPeak < 0.015f * upperEnergy || upperPeak < 0.0002f * peak)
            return;
        const float fundamental = frequency(strongest);
        // Allow for the power in the neighbouring bins of a single Hann-windowed tone.
        // Raise the floor in noisy spectra while retaining soft voices under a loud bass.
        const float quietFloor = std::min(0.04f, 0.01f * peak);
        const float floor = std::max(quietFloor, 0.0002f * peak + 0.0005f * std::max(0.0f, energy - 1.8f * peak));
        const bool clear = input_[strongest - 2] + input_[strongest + 2] < 0.15f * peak;
        Tones tones {}, upper {}, sustained {}, bass {}, high {}, steady {}, sharp {}, lowMids {};
        float harmonic = 0, independent = 0;
        std::size_t dominant = 0;
        int lower = 0;
        for (int k = first_; k <= last_; ++k)
        {
            const float b = input_[k];
            if (b < floor || ! narrow(k))
                continue;
            const auto bin = k == strongest ? fundamental : frequency(k);
            // Broad peaks often come from a kick or a transient. Prefer
            // narrow sustained partials for the pitch-class histogram.
            const float sides = input_[k - 2] + input_[k + 2];
            float weight = b / (b + 1.5f * sides);
            if (k < strongest)
                ++lower;
            else if (k > strongest)
            {
                const auto multiple = std::round(bin / fundamental);
                const float offset = bin - multiple * fundamental;
                if (std::abs(offset) > bin * 0.014f)
                    independent = std::max(independent, b);
                else
                {
                    harmonic = std::max(harmonic, b);
                    // A major third two octaves up (5.040 times the bass)
                    // lies above the fifth harmonic, never below it.
                    // Count it only when both peaks are sharp. Retain the
                    // usual attenuation for this partial in a busy mix.
                    if (multiple == 5 && clear && sides < 0.15f * b && offset > bin * 0.005f)
                        independent = std::max(independent, b);
                    // Octaves support the same pitch. Other partials can sound
                    // like an extra fifth or third when the bass is very loud.
                    if (! std::has_single_bit(static_cast<unsigned>(multiple)))
                        weight *= 0.4f;
                }
            }
            const auto note = std::lround(69.0f + 12.0f * std::log2(bin * hz_ / 440.0f));
            const auto pc = static_cast<std::size_t>(note % 12);
            if (k == strongest)
                dominant = pc;
            const float strength = weight * std::sqrt(b);
            if (opening_ && k >= mid_ && sides < 0.15f * b)
                steady[pc] = std::max(steady[pc], strength);
            tones[pc] = std::max(tones[pc], strength);
            if (k >= upper_)
            {
                if (opening_)
                {
                    if (k < treble_)
                        lowMids[pc] = std::max(lowMids[pc], strength);
                    if (sides < 0.40f * b)
                        sharp[pc] = std::max(sharp[pc], strength);
                }
                upper[pc] = std::max(upper[pc], strength);
                if (k >= treble_ && sides < 0.8f * b)
                    high[pc] = std::max(high[pc], strength);
                // In windows with a sharp main peak, count octave support
                // from other narrow peaks without admitting broad transients.
                if (clear && sides < 0.40f * b)
                    sustained[pc] += strength;
            }
            else if (k >= bassStart_ && sides < 0.15f * b)
                bass[pc] = std::max(bass[pc], strength);
        }
        ++windows_;
        // Ramp up over roughly four seconds so a short intro in a relative
        // key has less influence. Short clips still contribute from the start.
        const double vote = std::min(1.0, static_cast<double>(analysed_) / 8);
        const float others = std::accumulate(tones.begin(), tones.end(), 0.0f) - tones[dominant];
        // A note and its overtones, even with one lower kick, give little evidence of a chord.
        const bool overtones = harmonic > 0 && independent <= 0.004f * harmonic && lower <= 1;
        if (others <= 0 || overtones)
        {
            chroma_[dominant] += 0.12 * vote;
            return;
        }
        // Normalize the voices above 180 Hz separately, before limiting the
        // bass. Reuse this window's peaks so no extra audio or FFT is needed.
        if (opening_)
        {
            voteFor(lowMids, vote, lowMids_, midWindows_);
            voteFor(sharp, vote, narrowTones_, narrowWindows_);
            voteFor(steady, vote, steady_, steadyWindows_);
            overlap(high, previous_, vote, recurring_, recurringWindows_);
            overlap(tones, previousVoices_, vote, voices_, voiceWindows_);
        }
        voteFor(upper, vote, harmony_, upperWindows_);
        // Separate narrow 85–180 Hz peaks from voices above 300 Hz.
        voteFor(bass, vote, bass_, bassWindows_);
        voteFor(high, vote, high_, highWindows_);
        if (clear)
            voteFor(sustained, vote, clearTones_, clearWindows_);
        // Keep a loud bass from overwhelming a quieter third.
        tones[dominant] = std::min(tones[dominant], others);
        // Reduce the vote of noisy windows. A uniform distribution has a
        // largest share of 1/12. Clear chords still get a full vote.
        const double total = tones[dominant] + others;
        const double focus = static_cast<double>(*std::max_element(tones.begin(), tones.end())) / total;
        const double scale = vote * std::clamp(8.0 * (focus - 1.0 / 12), 0.0, 1.0) / total;
        for (std::size_t i = 0; i < tones.size(); ++i)
            chroma_[i] += static_cast<double>(tones[i]) * scale;
    }

    bool narrow(int k) const
    {
        const float b = input_[k];
        // Be stricter in the bass, where a kick can span several adjacent bins.
        return b > input_[k - 1] && b > input_[k + 1] &&
               input_[k - 2] + input_[k + 2] < (k < mid_ ? 0.40f : 1.6f) * b;
    }

    static constexpr int kSize = KeySpectrum::kSize;
    const int step_;
    const float scale_, hz_;
    const int first_, mid_, upper_, bassStart_, treble_, last_;
    int at_ = 0, samples_ = 0, windows_ = 0, upperWindows_ = 0, clearWindows_ = 0, analysed_ = 0;
    bool tail_ = false;
    int pairedWindows_ = 0, minorRoot_ = -1;
    Chroma lowerBass_ {}, upperBass_ {};
    bool opening_; // collect narrow peaks only until the 15 s checkpoint
    std::uint8_t introKey_ = 0;
    bool introTieBreak_ = false;
    int steadyWindows_ = 0, recurringWindows_ = 0;
    int voiceWindows_ = 0, narrowWindows_ = 0, midWindows_ = 0;
    Chroma narrowTones_ {}, lowMids_ {};
    Tones previous_ {}, previousVoices_ {};
    Chroma recurring_ {}, voices_ {};
    int bassWindows_ = 0, highWindows_ = 0;
    float sum_ = 0;
    std::array<float, kSize> input_ {};
    std::array<float, kSize / 2> real_ {}, imag_ {};
    Chroma steady_ {}, chroma_ {}, harmony_ {}, clearTones_ {}, bass_ {}, high_ {};
};

// Worker-local pacing. A thread-local Pace::Scope must never survive a yield.
class AnalysisPace
{
public:
    AnalysisPace(const AnalysisLoad* load, const SongIndex::Cancel& stop,
                 const std::atomic<std::uint32_t>& generation, std::uint32_t expected, bool offline = false)
        : load_(load), stop_(stop), generation_(generation), expected_(expected), offline_(offline) {}

    bool proceed()
    {
        if ((stop_ && stop_()) || generation_.load(std::memory_order_relaxed) != expected_)
            return false;
        while (load_ && load_->hold())
        {
            if (! offline_)
            {
                interrupted = true;
                return false;
            }
            // A manual job keeps its cursor and does no I/O while a deck refills.
            base::os::sleepForNs(10'000'000);
            if ((stop_ && stop_()) || generation_.load(std::memory_order_relaxed) != expected_)
                return false;
        }
        const bool active = load_ && load_->active();
        if (! scope_ || active != active_)
        {
            scope_.reset();
            active_ = active;
            pace_.emplace(active ? store::Pace::Rate {250'000, 3'000'000, 64 * 1024}
                                 : store::Pace::Rate {450'000, 800'000, 384 * 1024});
            scope_.emplace(*pace_);
        }
        return true;
    }

    bool interrupted = false;

private:
    const AnalysisLoad* load_;
    const SongIndex::Cancel& stop_;
    const std::atomic<std::uint32_t>& generation_;
    const std::uint32_t expected_;
    const bool offline_;
    bool active_ = false;
    std::optional<store::Pace> pace_;
    std::optional<store::Pace::Scope> scope_;
};

// Decoders keep a cursor into a random-access source. Keep that source stable
// while closing the underlying file between jobs, including during USB STOP.
class ExcerptSource final : public ByteSource
{
public:
    explicit ExcerptSource(const std::unique_ptr<FileSource>& file) : file_(file) {}
    void paceBy(AnalysisPace* pace) noexcept { pace_ = pace; }
    std::int64_t size() const noexcept override { return file_ ? file_->size() : 0; }
    std::size_t read(std::int64_t offset, void* dst, std::size_t bytes) noexcept override
    {
        if (! file_)
            return 0;
        if (pace_)
            return browserRead(*file_, offset, dst, bytes, [this] { return pace_->proceed(); });
        return file_->read(offset, dst, bytes);
    }

private:
    const std::unique_ptr<FileSource>& file_;
    AnalysisPace* pace_ = nullptr; // only for work that stays on this worker
};
} // namespace

// One scanner can move between workers. Its decoder, partial FFT window, beat
// history and independent confidence checkpoints all advance together.
struct SongIndex::Analysis
{
    std::filesystem::path path;
    DriveIndex::Key stamp = 0, song = 0;
    std::uint32_t plays = 0;
    base::SongTags tags;
    std::unique_ptr<FileSource> file;
    ExcerptSource input {file};
    std::unique_ptr<decks::Mp3Listener> mono;
    std::unique_ptr<decks::SongReader> reader;
    std::unique_ptr<dsp::SongPeaks> peaks;
    dsp::SongGrid grid;
    std::unique_ptr<decks::SongBeats> beats;
    std::optional<decks::SongScan> scan;
    std::unique_ptr<Tonality> key;
    dsp::BeatGrid found;
    decks::SongMarkers markers;
    std::uint32_t serial = 0;
    double rate = 0, lastTempo = 0;
    std::uint8_t lastKey = 0;
    std::uint8_t early = 0; // retain a fallback while tempo settles
    using Check = Tonality::Check;
    using Listener = decks::Mp3Listener;
    Check second = Check::None;
    std::optional<AudioFileInfo> excerpt;
    std::int64_t frames = 0, pos = 0, check = 0;
    bool longBrowser = false;
    using Extension = Tonality::Extension;
    Extension extension = Extension::None;
    bool confirmScale = false;
    bool confirmHarmony = false;
    bool asked = false; // the store was looked in, so a scan that resumes does not ask again

    // Recall by content even if the song moved. Keep embedded tags and retry
    // the key if the saved analysis used an older detector.
    bool recall(const decks::SongStore& store, AnalysisPace& pace)
    {
        input.paceBy(&pace);
        const auto id = decks::songIdOf(input);
        input.paceBy(nullptr);
        const auto saved = id ? store.read(id.value()) : std::nullopt;
        asked = ! pace.interrupted;
        if (id)
            song = DriveIndex::content(id.value());
        if (! saved)
            return false;
        plays = saved->plays;
        if (! tags.tempo)
        {
            tags.tempo = saved->music.tempo;
            tags.estimatedTempo = saved->music.estimatedTempo;
            if (! tags.tempo && saved->analysed)
            {
                tags.tempo = base::SongTags::bpm(std::round(saved->grid.bpm(saved->sampleRate) * 10) / 10);
                tags.estimatedTempo = tags.tempo != 0;
            }
        }
        if (! tags.key)
        {
            tags.key = saved->music.key;
            tags.estimatedKey = saved->music.estimatedKey;
        }
        // A previous scan can have found just one field. Try the other detector
        // on the excerpt before declaring the unknown field final.
        return tags.tempo && tags.key;
    }

    bool begin(bool full = false)
    {
        auto probe = full ? probeAudio(input) : probeAnalysisAudio(input);
        if (! probe)
            return false;
        auto info = probe.value();
        rate = info.sampleRate;
        if (! std::isfinite(rate) || rate < 4000 || rate > decks::SongReader::kMaxRate)
            return false;
        const auto limit = static_cast<std::int64_t>(rate * 24);
        if (! full && ! info.frames && compressedContainer(info.container))
            info.frames = limit;
        frames = full ? info.frames : std::min(info.frames, limit);
        if (info.channels < 1 || frames <= 0 || (! full && frames < static_cast<std::int64_t>(rate)) ||
            (full && info.truncated))
            return false;
        // At 320 kbps, 3.6 MB covers 90 seconds even without a duration
        // header. Never count frames or build a seek index for a short scan.
        const bool longSong = probe->frames ? probe->seconds() >= 90.0 : info.dataBytes >= 3'600'000;
        longBrowser = ! full && ! tags.key && longSong;
        if (decks::SongScan::framesPerSample(rate) == 2)
            mono = Listener::open(input, info, longBrowser ? Listener::Range::Excerpt : Listener::Range::Song);
        if (! mono)
        {
            auto opened = decks::SongReader::openAgain(std::make_unique<ExcerptSource>(input), info);
            if (! opened)
                return false;
            reader = std::move(opened.value());
        }
        if (longBrowser && (mono || info.container == AudioContainer::Wav || info.container == AudioContainer::Aiff))
            excerpt = probe.value();
        if (full)
        {
            const auto width = decks::SongScan::framesPerColumn(frames, rate);
            peaks = std::make_unique<dsp::SongPeaks>(frames, width);
            beats = std::make_unique<decks::SongBeats>(grid, peaks->count(), width, rate);
            scan.emplace(*peaks, rate, beats.get());
        }
        else if (! tags.tempo)
        {
            const auto width = decks::SongScan::framesPerColumn(frames, rate);
            const auto columns = (frames + width - 1) / width;
            beats = std::make_unique<decks::SongBeats>(grid, columns, width, rate, decks::SongBeats::Mode::TempoOnly);
            scan.emplace(*beats, rate, width);
        }
        if (! tags.key)
            key = std::make_unique<Tonality>(mono ? rate / 2 : rate, longSong);
        if (! full)
            check = static_cast<std::int64_t>(rate * 9);
        else if (key && longSong)
            check = static_cast<std::int64_t>(rate * 15);
        return true;
    }

    bool changeSection()
    {
        // Look just past a sparse intro, farther into the arrangement for
        // conflicting readings. For VBR the byte position is approximate.
        int percent = 25;
        if (second == Check::Conflict)
            percent = 40;
        else if (second == Check::NoBass || second == Check::Harmony || second == Check::Diffuse)
            percent = 50;
        else if (second == Check::Ambiguous || second == Check::LowOnly)
            percent = 67;
        const bool longCheck = second == Check::Ambiguous || second == Check::Harmony || second == Check::Diffuse;
        const int seconds = second == Check::Thin ? 4 : longCheck ? 9 : 6;
        const auto part = [percent](std::int64_t size) {
            return (size / 100) * percent + (size % 100) * percent / 100;
        };
        if (mono)
        {
            mono.reset();
            excerpt->dataOffset += part(excerpt->dataBytes);
            mono = Listener::open(input, *excerpt, Listener::Range::Excerpt);
            if (! mono)
                return false;
        }
        else if (! reader->seek(part(excerpt->frames)))
            return false;
        excerpt.reset();
        key->restart();
        // pos counts work across both sections, independent of file position.
        frames = std::min(frames, pos + static_cast<std::int64_t>(rate * seconds));
        return true;
    }

    void finishKey(std::uint8_t choice)
    {
        tags.key = choice;
        tags.estimatedKey = true;
        key.reset();
    }

    // Never seek past audio the tempo detector still needs. For
    // sequential confirmation accumulate a fresh phrase in place.
    void confirmOpening(Check kind, std::uint8_t fallback)
    {
        lastKey = fallback;
        if (scan)
        {
            early = fallback;
            confirmHarmony = kind == Check::Harmony;
            key->restart();
        }
        else
            second = kind;
    }

    void checkKey(bool phrase)
    {
        // Only seekable excerpts support switching to a later section.
        const bool opening = phrase && excerpt;
        detail::OpeningVote vote;
        bool sparse = false;
        if (phrase)
        {
            // A held chord can be an intro in another key. Validate it
            // on fresh windows, keeping the chord if those are silent.
            // A single pitch provides no fallback for major vs minor.
            const auto chord = key->sustainedTriad();
            sparse = chord || key->singleTone();
            if (opening && sparse)
            {
                confirmOpening(Check::Sparse, chord);
                return;
            }
            // All long songs can use these pitch bands, including
            // sequential readers that cannot change sections.
            if (! sparse)
            {
                if (auto tonic = key->minorWithFourth())
                {
                    finishKey(tonic);
                    return;
                }
                vote = key->openingVote();
            }
            if (vote.support == detail::OpeningVote::Decisive)
            {
                finishKey(vote.key);
                return;
            }
        }
        // Keep both comparisons for fallback and confirmation. Do not
        // score a register twice when the 15 s vote is inconclusive.
        const auto bands = key->bands();
        if (phrase || confirmScale)
        {
            const auto scale = key->scaleMatch();
            if (phrase && ! sparse)
            {
                if (auto tonic = key->openingTonic(scale, bands))
                {
                    finishKey(tonic);
                    return;
                }
            }
            if (phrase && vote.support < detail::OpeningVote::Strong)
            {
                const auto& full = bands.full;
                if (auto supported = key->bassSupport(bands, scale))
                {
                    finishKey(supported);
                    return;
                }
                if (opening && ! scan)
                {
                    auto kind = key->coverageCheck(scale, bands);
                    if (kind != Check::None)
                    {
                        confirmOpening(kind, key->result(bands, false));
                        return;
                    }
                }
                if (scan)
                    extension = key->extensionFor(scale, bands);
                if (extension != Extension::None)
                {
                    if (extension == Extension::Fresh || extension == Extension::Modulation)
                    {
                        if (auto tonic = key->supportingTonic(bands, scale))
                        {
                            finishKey(tonic);
                            return;
                        }
                        lastKey = extension == Extension::Fresh ? scale.candidate : full.candidate;
                        key->restart();
                    }
                    else
                        lastKey = key->result(bands, false);
                    return;
                }
            }
            if (phrase)
            {
                const auto& full = bands.full;
                if (scan)
                {
                    early = key->checkBassChange(scale, full);
                    if (early)
                        return;
                }
                if (auto harmony = key->openingHarmony(scale, bands, vote))
                {
                    finishKey(harmony);
                    return;
                }
                // A bright intro with little bass can outline a passing
                // chord. Keep its scale unless a fresh phrase is decisive.
                if (scale.fit >= 0.60 && (scan || excerpt) && key->thinHarmony(scale, full, bool(scan)))
                {
                    confirmOpening(Check::Harmony, scale.candidate);
                    return;
                }
            }
            // If both scale readings were weak and tempo needs the last
            // three seconds, give the new chord extra weight.
            if (confirmScale && scan && scale.fit >= 0.60 && scale.fit < 0.70 && scale.margin < 0.05)
            {
                const auto& full = bands.full;
                if (full.key && key->followOpening(full.key, full))
                {
                    early = scale.candidate;
                    return;
                }
            }
            // Give a narrow scale lead another six seconds
            // only when tempo already needs those samples.
            // This also works on sequential decoders without seeking.
            confirmScale = phrase && scan && scale.fit >= 0.60 && scale.margin < 0.05;
            if (confirmScale)
                return;
            if (scale.fit >= 0.60 && scale.margin >= 0.01)
            {
                finishKey(scale.candidate);
                return;
            }
        }
        const auto tone = key->result(bands, true);
        const bool stable = tone && tone == lastKey;
        std::uint8_t choice = 0;
        if (opening)
        {
            choice = key->resolveOpening(lastKey, tone, bands);
            if (! choice)
            {
                // Never move the tempo detector past a gap. If it still
                // needs audio, use the same blocks to confirm a weak key.
                if (! scan)
                    second = key->recheck(lastKey, tone, bands);
                else if (stable && key->followOpening(tone, bands.full))
                    early = tone;
                if (second != Check::None || early)
                {
                    lastKey = tone ? tone : key->result(bands, false);
                    return;
                }
            }
        }
        if (choice || stable)
            finishKey(choice ? choice : tone);
        lastKey = tone;
    }

    bool advance(AnalysisPace& pace, std::atomic<float>* progress = nullptr)
    {
        if (! pace.proceed())
            return false;
        if (! mono && ! reader && ! begin())
            return true;
        std::array<std::int16_t, 4096> stereo;
        std::array<float, 1024> samples;
        const auto finishTempo = [this] {
            scan->finish();
            grid.read(found, serial);
            markers = beats->markers();
            double bpm = found.bpm(rate);
            if (const double pulse = peaks ? 0 : beats->isolatedBpm(); pulse > 0)
                bpm = pulse;
            tags.tempo = base::SongTags::bpm(std::round(bpm * 10) / 10);
            tags.estimatedTempo = tags.tempo != 0;
            scan.reset();
            beats.reset();
        };
        while (pos < frames)
        {
            if (! pace.proceed())
                return false;
            if (second != Check::None && excerpt)
            {
                if (! changeSection())
                    break;
                continue; // check playback pressure again before decoding
            }
            const auto want = std::min<std::int64_t>(2048, frames - pos);
            if (mono)
            {
                const auto n = mono->read((want + 1) / 2, samples.data());
                if (n <= 0)
                    break;
                if (scan)
                    scan->hear(pos / 2, samples.data(), n);
                if (key)
                    key->add(n, [&](auto i) { return samples[i]; });
                pos += n * 2;
                store::Pace::point(static_cast<std::size_t>(n) * 8);
            }
            else
            {
                // SongReader already paces its own reads.
                const auto n = reader->read(want, stereo.data());
                if (n <= 0)
                    break;
                if (scan)
                    scan->take(pos, stereo.data(), n);
                if (key)
                    key->add(n, [&](auto i) { return (stereo[i * 2] + stereo[i * 2 + 1]) / 65536.0f; });
                pos += n;
            }
            if (progress)
            {
                if (key && check && pos >= check)
                {
                    key->finishIntro();
                    check = 0;
                }
                progress->store(0.98f * static_cast<float>(pos) / static_cast<float>(frames), std::memory_order_relaxed);
                continue; // the manual job always finishes the waveform, even with a confident intro
            }
            // Settle each field independently. A tagged or uncertain key must not change
            // which tempo we report. Wait for two fresh readings at least six seconds apart.
            if (pos >= check && second == Check::None)
            {
                const bool atFifteen = check == static_cast<std::int64_t>(rate * 15);
                check += static_cast<std::int64_t>(rate * 6);
                if (scan && grid.read(found, serial))
                {
                    const double current = found.bpm(rate);
                    if (current > 0 && std::abs(current - lastTempo) <= 0.12)
                        finishTempo();
                    lastTempo = current;
                }
                if (key && ! early && extension == Extension::None)
                    checkKey(longBrowser && atFifteen);
                if (! scan && (! key || (early && ! key->pendingBassChange())))
                    break;
            }
        }
        if (scan)
            finishTempo();
        if (key)
        {
            // A failed seek, short read or weak second excerpt keeps the intro.
            if (extension != Extension::None)
                tags.key = pos >= frames ? key->finishExtension(extension, lastKey) : lastKey;
            else if (early)
                tags.key = pos >= static_cast<std::int64_t>(rate * 21)
                               ? key->finishOpening(early, confirmHarmony) : early;
            else if (second == Check::None)
                tags.key = excerpt && pos >= frames ? key->finishExcerpt() : key->result();
            else
                tags.key = pos < frames ? lastKey : key->confirm(second, lastKey);
            tags.estimatedKey = tags.key != 0;
        }
        return true;
    }
};

SongIndex::SongIndex(std::shared_ptr<const AnalysisLoad> load) : load_(std::move(load)) {}
SongIndex::~SongIndex() = default;

void SongIndex::setStore(std::shared_ptr<const decks::SongStore> store)
{
    std::lock_guard lock(mutex_);
    store_ = std::move(store);
}

std::shared_ptr<DriveIndex> SongIndex::drive() const
{
    std::lock_guard lock(mutex_);
    return store_ ? store_->index() : nullptr;
}

base::SongTags SongIndex::parse(std::string_view bpm, std::string_view key)
{
    base::SongTags out;
    out.key = parseKey(key);
    bpm = trim(bpm);
    if (! bpm.empty())
    {
        double value = 0;
        const auto parsed = std::from_chars(bpm.data(), bpm.data() + bpm.size(), value, std::chars_format::fixed);
        if (parsed.ec == std::errc{} && parsed.ptr == bpm.data() + bpm.size())
            out.tempo = base::SongTags::bpm(value);
    }
    return out;
}

void SongIndex::clear()
{
    std::lock_guard lock(mutex_);
    if (store_)
        store_->index()->resetFolders();
    paused_.reset();
    recent_.clear();
    cache_.clear();
    ++generation_;
}

base::SongTags SongIndex::read(const std::filesystem::path& file, bool analyse, const Cancel& stop)
{
    return lookup(file, analyse, stop, 0);
}

base::SongTags SongIndex::readHeader(const std::filesystem::path& file, DriveIndex::Key stamp, float seconds,
                                     const Cancel& stop)
{
    if (! stamp || ! (seconds > 0))
        return read(file, false, stop);
    const auto disk = drive();
    const auto tags = lookup(file, false, stop, stamp);
    if ((stop && stop()) || DriveIndex::key(file) != stamp)
        return {};
    // A warm tag hit can still be missing the duration. On a cold hit this
    // replaces separate appends for the tags and the length on the USB stick.
    if (disk)
        disk->update(stamp, {0, tags, 0, seconds});
    return tags;
}

base::SongTags SongIndex::lookup(const std::filesystem::path& file, bool analyse, const Cancel& stop,
                                 DriveIndex::Key header)
try
{
    if (file.empty() || (stop && stop()) || held())
        return {};
    const base::SongTags unavailable {.checked = analyse};
    const auto generation = generation_.load(std::memory_order_relaxed);
    const auto stamp = header ? header : DriveIndex::key(file);
    if (! stamp)
        return unavailable;
    const auto disk = drive();
    if (disk)
        disk->prepare();
    const auto prior = disk ? disk->find(stamp) : DriveIndex::Track {};
    if (prior.tags.complete())
        return prior.tags;
    base::SongTags tags;
    bool cached = false;
    std::unique_ptr<Analysis> scan;
    std::shared_ptr<const decks::SongStore> store;
    std::unique_lock slot(analysisMutex_, std::defer_lock);
    const bool acquired = analyse && slot.try_lock();
    {
        std::lock_guard lock(mutex_);
        if (generation != generation_)
            return {};
        if (paused_ && paused_->path == file && paused_->stamp != stamp)
            paused_.reset();
        if (auto it = cache_.find(file); it != cache_.end() &&
            it->second.stamp == stamp)
        {
            recent_.splice(recent_.begin(), recent_, it->second.use);
            tags = it->second.tags;
            // Playback or a PLAYS lookup can publish one field after the
            // file's first tag lookup. Resume analysis with the new inputs.
            if ((prior.tags.tempo || prior.tags.key) && tags != prior.tags)
            {
                tags = it->second.tags = prior.tags;
                if (paused_ && paused_->path == file)
                    paused_.reset();
            }
            if (! analyse || tags.complete())
                return tags;
            cached = true;
        }
        if (analyse)
        {
            // FILES and BROWSE share one decoder budget. Do not queue workers
            // behind an active scan, including one that just resumed.
            if (! acquired)
                return tags;
            if (paused_ && paused_->path == file)
                scan = std::move(paused_);
            else
                paused_.reset();
            store = store_;
        }
    }
    if (! cached && ! scan)
    {
        if (held() || (stop && stop()))
            return {};
        const auto info = readSongInfo(file, false);
        tags = parse(info.bpm, info.key);
        if (! tags.tempo && prior.tags.tempo)
            tags.tempo = prior.tags.tempo, tags.estimatedTempo = prior.tags.estimatedTempo;
        if (! tags.key && prior.tags.key)
            tags.key = prior.tags.key, tags.estimatedKey = prior.tags.estimatedKey;
    }
    if (analyse && ! tags.complete())
    {
        if (! scan)
        {
            scan = std::make_unique<Analysis>();
            scan->path = file;
            scan->stamp = stamp;
            scan->tags = tags;
        }
        AnalysisPace pace(load_.get(), stop, generation_, generation);
        if (pace.proceed())
        {
            auto opened = FileSource::open(file);
            if (! opened)
                return unavailable;
            scan->file = std::move(opened.value());
            const bool known = store && ! scan->asked && scan->recall(*store, pace);
            if (known || (! pace.interrupted && scan->advance(pace)))
            {
                tags = scan->tags;
                tags.checked = true;
            }
        }
        if (! tags.checked)
        {
            if (pace.interrupted && (! stop || ! stop()))
            {
                scan->file.reset();
                std::lock_guard lock(mutex_);
                if (generation == generation_)
                    paused_ = std::move(scan);
            }
            return {};
        }
    }
    if (stop && stop())
        return {};
    if (generation != generation_ || DriveIndex::key(file) != stamp)
        return {};
    if (! header && disk && (tags.tempo || tags.key || (scan && scan->plays)))
        disk->update(stamp, {scan ? scan->song : prior.song, tags, scan ? scan->plays : prior.plays});
    std::lock_guard lock(mutex_);
    if (generation != generation_)
        return {};
    return remember(file, stamp, tags, false);
}
catch (const std::exception&)
{
    // Finish the row so a bad file cannot keep the sort worker retrying forever.
    return {.checked = analyse};
}

bool SongIndex::restoreHistory(const std::filesystem::path& file, DriveIndex::Key stamp, const Cancel& stop)
try
{
    const auto generation = generation_.load(std::memory_order_relaxed);
    std::shared_ptr<const decks::SongStore> store;
    {
        std::lock_guard lock(mutex_);
        store = store_;
    }
    if (! store || ! stamp)
        return true;
    auto disk = store->index();
    disk->prepare();
    const auto prior = disk->find(stamp);
    if (prior.song)
        return true;
    AnalysisPace pace(load_.get(), stop, generation_, generation);
    if (! pace.proceed())
        return false;
    auto opened = FileSource::open(file);
    if (! opened)
        return true;
    Analysis work;
    work.file = std::move(opened.value());
    work.tags = prior.tags;
    work.recall(*store, pace);
    if (pace.interrupted || ! pace.proceed())
        return false;
    // PLAYS can be the first lookup of a renamed song. Before publishing
    // recalled estimates, give this file's own tags the same priority as read().
    if (work.tags != prior.tags)
    {
        work.input.paceBy(&pace);
        const auto info = readSongTags(work.input);
        if (pace.interrupted || ! pace.proceed())
            return false;
        const auto embedded = parse(info.bpm, info.key);
        if (embedded.tempo)
            work.tags.tempo = embedded.tempo, work.tags.estimatedTempo = false;
        if (embedded.key)
            work.tags.key = embedded.key, work.tags.estimatedKey = false;
    }
    if (work.song && DriveIndex::key(file) == stamp)
        disk->update(stamp, {work.song, work.tags, work.plays});
    return true;
}
catch (const std::exception&)
{
    return true; // unreadable row, continue with the next one
}

base::Result<base::SongTags> SongIndex::analyze(const std::filesystem::path& file, const std::string& alias,
                                               decks::SongStore* store, std::atomic<float>& progress,
                                               const Cancel& stop)
{
    using Result = base::Result<base::SongTags>;
    progress.store(0, std::memory_order_relaxed);
    const auto generation = generation_.load(std::memory_order_relaxed);
    AnalysisPace pace(load_.get(), stop, generation_, generation, true);
    std::unique_lock slot(analysisMutex_, std::defer_lock);
    while (! slot.try_lock())
    {
        if (! pace.proceed())
            return Result::failure("Analysis canceled");
        base::os::sleepForNs(5'000'000);
    }
    {
        std::lock_guard lock(mutex_);
        paused_.reset();
    }
    if (! pace.proceed())
        return Result::failure("Analysis canceled");
    constexpr auto reserve = SamplePool::kUnitReserve + (16ull << 20);
    if (const auto free = base::os::availableMemory(); free && free < reserve)
        return Result::failure("Not enough memory for analysis");
    const auto stamp = DriveIndex::key(file);
    if (! stamp)
        return Result::failure("Song not found");
    auto opened = FileSource::open(file);
    if (! opened)
        return opened.error();
    Analysis work;
    work.file = std::move(opened.value());
    work.input.paceBy(&pace);
    auto id = decks::songIdOf(work.input);
    if (! id)
        return id.error();
    if (! pace.proceed())
        return Result::failure("Analysis canceled");
    const auto info = readSongTags(work.input);
    const auto embedded = parse(info.bpm, info.key);
    if (! work.begin(true))
        return Result::failure("Cannot analyze this song");
    if (! work.advance(pace, &progress) || ! pace.proceed())
        return Result::failure("Analysis canceled");
    if (! work.pos || (work.mono ? work.mono->broken() : work.reader->broken()) ||
        work.frames - work.pos > static_cast<std::int64_t>(work.rate))
        return Result::failure("Could not read the entire song");
    if (DriveIndex::key(file) != stamp)
        return Result::failure("Song changed during analysis");

    auto tags = work.tags;
    tags.checked = true;
    if (store)
    {
        decks::SongData data;
        data.name = file.stem().string();
        data.path = alias;
        data.frames = work.frames;
        data.sampleRate = work.rate;
        data.framesPerColumn = work.peaks->framesPerColumn();
        data.grid = work.found;
        data.markers = work.markers;
        data.music = tags;
        auto disk = store->index();
        disk->prepare();
        const auto prior = disk->find(stamp);
        if (! data.music.tempo && prior.tags.estimatedTempo)
            data.music.tempo = prior.tags.tempo, data.music.estimatedTempo = true;
        if (! data.music.key && prior.tags.estimatedKey)
            data.music.key = prior.tags.key, data.music.estimatedKey = true;
        data.analysed = true;
        if (! pace.proceed())
            return Result::failure("Analysis canceled");
        if (auto saved = store->write(id.value(), data, work.peaks.get(), store->turn(),
                                      decks::SongStore::Save::Analysis); ! saved)
            return saved.error();
    }
    if (embedded.tempo)
    {
        tags.tempo = embedded.tempo;
        tags.estimatedTempo = false;
    }
    if (embedded.key)
    {
        tags.key = embedded.key;
        tags.estimatedKey = false;
    }
    if (auto disk = drive(); store && disk == store->index() && generation == generation_)
    {
        const auto saved = store->read(id.value());
        // The write can have preserved one field from an older complete
        // scan even when there was no index entry for this file yet.
        if (saved && saved->frames == work.frames)
        {
            if (! tags.tempo && saved->music.tempo)
                tags.tempo = saved->music.tempo, tags.estimatedTempo = true;
            if (! tags.key && saved->music.key)
                tags.key = saved->music.key, tags.estimatedKey = true;
        }
        const auto seconds = static_cast<float>(static_cast<double>(work.frames) / work.rate);
        disk->update(stamp, {DriveIndex::content(id.value()), tags, saved ? saved->plays : 0, seconds}, true);
        tags = disk->find(stamp).tags;
    }
    std::lock_guard lock(mutex_);
    if (generation_ != generation)
        return Result::failure("Library changed during analysis");
    progress.store(1, std::memory_order_relaxed);
    return remember(file, stamp, tags, true);
}

base::SongTags SongIndex::remember(const std::filesystem::path& file, DriveIndex::Key stamp,
                                   base::SongTags tags, bool full)
{
    // Updating the recency list also bounds the cost of eviction in large libraries.
    auto [it, inserted] = cache_.try_emplace(file);
    auto& entry = it->second;
    if (inserted)
    {
        recent_.push_front(&it->first);
        entry.use = recent_.begin();
    }
    else
    {
        // A tag-only lookup must not erase an estimate from a concurrent visible-row request.
        if (! full && entry.stamp == stamp && entry.tags.complete())
            return entry.tags;
        recent_.splice(recent_.begin(), recent_, entry.use);
    }
    entry.stamp = stamp;
    entry.tags = tags;
    if (cache_.size() > 4096)
    {
        const auto oldest = cache_.find(*recent_.back());
        recent_.pop_back();
        cache_.erase(oldest);
    }
    return tags;
}
} // namespace services::library
