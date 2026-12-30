#include "main.hpp"

#include "lc1/error.hpp"

#include <spdlog/spdlog.h>

#include <csignal>
#include <cstdlib>
#include <exception>

namespace {

// Signal handlers only set a flag. Each event loop checks it at its next iteration.
std::sig_atomic_t volatile interrupted = 0;

void interrupt_handler(int /*unused*/)
{
    interrupted = 1;
}

} // namespace

int main(int argc, char **argv)
{
    try {
        spdlog::set_pattern("[%Y-%m-%d %H:%M:%S.%e] [%^%l%$] [thread %t] %v");
        spdlog::set_level(spdlog::level::info);
        std::signal(SIGINT, interrupt_handler);
        std::signal(SIGTERM, interrupt_handler);

        lc1::app::run(argc, argv, [] { return interrupted != 0; });
        spdlog::info("[app] run completed; shutting down");
    }
    catch (lc1::Error const &error) {
        spdlog::critical("[app] fatal: {}", error.diagnostic());
        // Keep the original throw site visible in Debug builds.
#ifndef NDEBUG
        throw;
#endif
        return EXIT_FAILURE;
    }
    catch (std::exception const &error) {
        spdlog::critical("[app] fatal: {}", error.what());
#ifndef NDEBUG
        throw;
#endif
        return EXIT_FAILURE;
    }

    spdlog::info("[app] stopped");
    return EXIT_SUCCESS;
}
