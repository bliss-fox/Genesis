#pragma once
#include <nlohmann/json.hpp>
#include <utility>

namespace genesis::ui {
// Compare in the original numeric domain. In particular UINT64_MAX cannot
// stand in for the sentinel -1 in a hand-edited drawing or album.
inline bool integer_in(const nlohmann::json& value,int low,int high) {
    if (value.is_number_unsigned()) {
        const auto n=value.get<nlohmann::json::number_unsigned_t>();
        return std::cmp_greater_equal(n,low) && std::cmp_less_equal(n,high);
    }
    if (!value.is_number_integer()) return false;
    const auto n=value.get<nlohmann::json::number_integer_t>();
    return low<=n && n<=high;
}
} // namespace genesis::ui
