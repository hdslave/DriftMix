#pragma once

#include "base/SongTags.h"
#include "services/library/OpeningKeyWeights.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numeric>

namespace services::library::detail
{
// A second opinion at the 15 s checkpoint. Use the relative pitches of
// all registers together, before reducing each register to one winner.
// No state, additional spectra or decoded audio are needed.
using PitchClasses = std::array<double, 12>;
using OpeningBands = std::array<const PitchClasses*, 12>;

// Compare pitch classes heard in both bass octaves. Omit the sixth,
// which can be raised in minor. Require a tonic and a seventh in
// addition to a clear lead over the original and opposite shifts.
inline std::uint8_t bassChange(int root, const PitchClasses& low, const PitchClasses& high) noexcept
{
    if (root < 0 || root >= 12)
        return 0;
    PitchClasses shared {};
    for (std::size_t i = 0; i < shared.size(); ++i)
        shared[i] = std::sqrt(low[i] * high[i]);
    const double total = std::accumulate(shared.begin(), shared.end(), 0.0);
    const auto support = [&](int tonic) {
        double sum = 0;
        for (int interval : {0, 2, 3, 5, 7, 10})
            sum += shared[(tonic + interval) % 12];
        return sum;
    };
    const int down = (root + 11) % 12, up = (root + 1) % 12;
    const auto below = support(down), above = support(up);
    const int best = below > above ? down : up;
    const auto lead = std::max(below, above) - std::max(support(root), std::min(below, above));
    if (! (lead > 0.04 * total && shared[best] > 0.08 * total && shared[(best + 10) % 12] > 0.05 * total))
        return 0;
    return base::SongTags::camelot(best, true);
}

struct OpeningVote
{
    std::uint8_t key = 0;
    enum Support { Weak, ClearPeak, Strong, Decisive };
    Support support = Weak;
};

// Compare against the strongest rival separately. Several weak
// alternatives spread across different keys are less ambiguous than
// one competing tonic with the same total energy.
inline OpeningVote openingWinner(const std::array<float, 24>& scores, float norm) noexcept
{
    const auto best = std::max_element(scores.begin(), scores.end());
    const float peak = *best;
    if (! (norm > 0 && peak >= 0.60f * norm))
        return {};
    float rest = 0;
    for (auto it = scores.begin(); it != scores.end(); ++it)
    {
        if (it == best)
            continue;
        const float score = *it;
        if (2 * score > peak)
            return {};
        rest += score * score;
    }
    // Bound the squared error relative to a unit vote in the winning
    // key. Negative responses also count towards this error.
    const float delta = peak - norm;
    const float error = rest + delta * delta;
    if (! (3 * error <= norm * norm))
        return {};
    const auto index = static_cast<int>(best - scores.begin());
    // A strong response can settle a tie after the independent tonic
    // checks. Only the most concentrated votes skip those checks.
    auto support = peak >= 0.65f * norm ? OpeningVote::ClearPeak : OpeningVote::Weak;
    if (6 * error <= norm * norm)
        support = 8 * error <= norm * norm ? OpeningVote::Decisive : OpeningVote::Strong;
    return {base::SongTags::camelot(index / 2, index % 2 != 0), support};
}

inline OpeningVote openingKey(const OpeningBands& bands) noexcept
{
    // Centre each histogram and limit the gain of quiet or flat bands.
    // Duplicate each octave to score all transpositions without wrapping.
    std::array<std::array<float, 24>, 12> pitches;
    double energy = 0;
    for (std::size_t i = 0; i < bands.size(); ++i)
    {
        const auto& band = *bands[i];
        const double sum = std::accumulate(band.begin(), band.end(), 0.0);
        const double mean = sum / 12;
        double variance = 0;
        for (auto value : band)
            variance += (value - mean) * (value - mean);
        const double scale = 1 / std::max({1.0, 0.15 * sum, std::sqrt(variance)});
        energy += variance * scale * scale;
        for (std::size_t j = 0; j < band.size(); ++j)
            pitches[i][j] = pitches[i][j + 12] = static_cast<float>((band[j] - mean) * scale);
    }

    // Each filter has one set of interval weights for all twelve tonics.
    // Its positive response votes separately for major and minor.
    std::array<float, 24> scores {};
    for (const auto& filter : kOpeningFilters)
    {
        std::array<float, 12> response {};
        for (std::size_t i = 0; i < bands.size(); ++i)
            for (std::size_t j = 0; j < response.size(); ++j)
            {
                const auto weight = static_cast<float>(filter.weights[i][j]);
                for (std::size_t root = 0; root < response.size(); ++root)
                    response[root] += weight * pitches[i][j + root];
            }
        for (std::size_t root = 0; root < response.size(); ++root)
        {
            const float vote = std::max(response[root], 0.0f);
            scores[2 * root] += vote * vote * filter.major;
            scores[2 * root + 1] += vote * vote * filter.minor;
        }
    }

    // The filter response is quadratic, so normalize just once.
    return openingWinner(scores, static_cast<float>(std::max(energy, 1.0)));
}
}
