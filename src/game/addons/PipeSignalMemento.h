#pragma once

#include "engine/core/SpecialMembers.h"

namespace gdl::game {

class PipeSignalMemento {
public:
    PipeSignalMemento();
    ~PipeSignalMemento();
    GDL_NON_COPYABLE_NON_MOVABLE(PipeSignalMemento);

private:
    using SignalHandler = void (*)(int);

    static SignalHandler ignoreClosedPipes();
    static void restorePipeSignal(SignalHandler previous);

    SignalHandler m_previous;
};

} // namespace gdl::game
