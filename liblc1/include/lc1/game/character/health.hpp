#pragma once

namespace lc1 {
// Maximum health belongs to the level or species. Changing it preserves prior damage.
struct Health {
    // A read-only value. The level or species supplies the current maximum.
    struct Reading {
        float const limit, loss;

        constexpr float maximum() const { return limit; }

        constexpr float current() const { return limit - loss; }

        constexpr float lost() const { return loss; }

        constexpr float percentage() const { return current() * 100.F / limit; }
    };

    constexpr Reading read(float maximum) const { return {maximum, lost}; }

    float lost = 0;

    constexpr float remaining(float maximum) const { return read(maximum).current(); }

    float damage(float amount, float maximum);
};
} // namespace lc1
