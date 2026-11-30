#pragma once

#include <algorithm>
#include <array>

namespace hw {

enum class RebirthKind { Normal, Penalty, Special, Menu };

// PC 1.70, 4EDFD0 and 6F02A0. Rows are PLAYER, WHITE and BLACK in that order.
struct RebirthSettings {
    using Row = std::array<int, 4>;
    static constexpr Row unset{-1, -1, -1, -1};
    std::array<Row, 3> overrides{unset, unset, unset};
    int normal = 7, penalty = 12, menu = 15;

    int Duration(int target, RebirthKind kind, bool penalized) const {
        const Row& row = overrides[target];
        int value = row[static_cast<int>(kind)];
        if (value < 0 && kind == RebirthKind::Special) value = row[penalized ? 1 : 0];
        if (value < 0 && kind == RebirthKind::Menu) value = menu;
        return value >= 0 ? value : (penalized ? penalty : normal);
    }
};

// The match and its select screen share one whole-second countdown (6F0910, 6F0850, 6F0940).
class RebirthClock {
public:
    void Start(int seconds) {
        seconds_ = seconds;
        accumulator_ = float(seconds) + 0.9999f;
    }
    void Update(float dt) {
        if (accumulator_ < 1.0f) return;
        accumulator_ -= dt;
        // A long update in the rebuild can consume the entire remaining interval.
        seconds_ = std::max(0, int(accumulator_));
    }
    int Seconds() const { return seconds_; }

private:
    int seconds_ = 0;
    float accumulator_ = 0;
};

}  // namespace hw
