#include "ui/process_signals.hpp"

#include <QtGlobal>
#include <catch2/catch_test_macros.hpp>

#ifdef Q_OS_UNIX
#include <csignal>
#endif

TEST_CASE("process startup ignores SIGPIPE on Unix") {
#ifdef Q_OS_UNIX
    struct sigaction original {};
    REQUIRE(sigaction(SIGPIPE, nullptr, &original) == 0);

    zinc::ui::install_process_signal_handlers();

    struct sigaction current {};
    REQUIRE(sigaction(SIGPIPE, nullptr, &current) == 0);
    REQUIRE(current.sa_handler == SIG_IGN);

    REQUIRE(sigaction(SIGPIPE, &original, nullptr) == 0);
#else
    zinc::ui::install_process_signal_handlers();
    SUCCEED("No SIGPIPE handling needed on this platform");
#endif
}
