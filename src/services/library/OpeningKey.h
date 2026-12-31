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

inline std::uint8_t openingKey(const OpeningBands& bands) noexcept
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

    // A soft vote can still be decisive. Require the winning key to
    // have at least six times the energy of all alternatives combined,
    // and the normalized vector to lie within 0.5 of a one-hot vote.
    // Responses are squared so we can normalize after the filter bank.
    const auto best = std::max_element(scores.begin(), scores.end());
    const float peak = *best;
    *best = 0;
    const float rest = std::inner_product(scores.begin(), scores.end(), scores.begin(), 0.0f);
    const float norm = static_cast<float>(std::max(energy, 1.0));
    const float delta = peak - norm;
    if (6.0f * rest <= peak * peak && rest + delta * delta <= 0.25f * norm * norm)
    {
        const auto index = static_cast<int>(best - scores.begin());
        return base::SongTags::camelot(index / 2, index % 2 != 0);
    }
    return 0;
}
}
