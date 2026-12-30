#pragma once

#include <functional>

namespace lc1::app {
// Each executable links its own entry point and shares signal and error handling.
void run(int argc, char const *const *argv, std::function<bool()> const &stop_requested);
} // namespace lc1::app
