#include "ui/process_signals.hpp"

#include <QtGlobal>

#ifdef Q_OS_UNIX
#include <csignal>
#endif

namespace zinc::ui {

void install_process_signal_handlers() {
#ifdef Q_OS_UNIX
    struct sigaction action {};
    action.sa_handler = SIG_IGN;
    sigemptyset(&action.sa_mask);
    sigaction(SIGPIPE, &action, nullptr);
#endif
}

} // namespace zinc::ui
