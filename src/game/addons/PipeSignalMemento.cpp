#include "game/addons/PipeSignalMemento.h"

#ifndef _WIN32
#include <csignal>
#endif

namespace gdl::game {

PipeSignalMemento::PipeSignalMemento() : m_previous(ignoreClosedPipes()) {}

PipeSignalMemento::~PipeSignalMemento() {
    restorePipeSignal(m_previous);
}

#ifdef _WIN32
PipeSignalMemento::SignalHandler PipeSignalMemento::ignoreClosedPipes() {
    return nullptr;
}

void PipeSignalMemento::restorePipeSignal(SignalHandler /*previous*/) {}
#else
PipeSignalMemento::SignalHandler PipeSignalMemento::ignoreClosedPipes() {
    return std::signal(SIGPIPE, SIG_IGN);
}

void PipeSignalMemento::restorePipeSignal(SignalHandler previous) {
    if (previous != SIG_ERR) {
        std::signal(SIGPIPE, previous);
    }
}
#endif

} // namespace gdl::game
