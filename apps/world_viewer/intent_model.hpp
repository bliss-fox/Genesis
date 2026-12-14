#pragma once
#include "intent_weights.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <string_view>

namespace pivot_model {

// The trainer appends one constant feature for the bias at each layer.
template<std::size_t N, std::size_t M, std::size_t K>
inline auto dense(const std::array<double, N>& x, const double (&w)[M][K]) {
    static_assert(K == N + 1);
    std::array<double, M> y;
    for (std::size_t i = 0; i < M; ++i)
        y[i] = std::inner_product(x.begin(), x.end(), w[i], w[i][N]);
    return y;
}

inline auto logits(double vertical_fraction, double distance_px, double efficiency, int preference) {
    const std::array x{vertical_fraction, distance_px/(distance_px+24), efficiency, double(preference)};
    auto hidden = dense(x, weights::hidden);
    for (double& value : hidden) value = std::tanh(value);
    return dense(hidden, weights::output);
}

// Pure CPU inference. No geometry, candidate IDs or writable application state.
inline std::string_view predict(double vertical_fraction, double distance_px,
                                double efficiency, int preference) {
    if (!(vertical_fraction >= 0 && vertical_fraction <= 1 &&
          std::isfinite(distance_px) && distance_px > 0 &&
          efficiency >= 0 && efficiency <= 1 && preference >= -1 && preference <= 1))
        return "abstain";
    constexpr std::string_view classes[]{"level", "free", "abstain"};
    const auto scores = logits(vertical_fraction, distance_px, efficiency, preference);
    return classes[std::max_element(scores.begin(), scores.end()) - scores.begin()];
}

} // namespace pivot_model
