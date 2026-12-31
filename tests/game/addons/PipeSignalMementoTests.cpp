#include <cstdio>

#include <catch2/catch_test_macros.hpp>

#include "ClosedPipeFactory.h"
#include "game/addons/PipeSignalMemento.h"

#ifndef _WIN32
#include <csignal>
#endif

using namespace gdl;
using game::PipeSignalMemento;

TEST_CASE("a write into a pipe that nobody reads fails and does not end the program",
          "[game][addons]") {
    const test::OutputFile output = test::ClosedPipeFactory::create(_IOFBF);
    const PipeSignalMemento pipeSignal;
    CHECK(std::fputs("a line\n", output.get()) >= 0);
    CHECK(std::fflush(output.get()) != 0);
}

#ifndef _WIN32
TEST_CASE("the signal of a closed pipe is ignored only as long as the memento lives",
          "[game][addons]") {
    const auto handlerInForce = [] {
        const auto handler = std::signal(SIGPIPE, SIG_DFL);
        std::signal(SIGPIPE, handler);
        return handler;
    };
    const auto before = std::signal(SIGPIPE, SIG_DFL);
    {
        const PipeSignalMemento outer;
        CHECK(handlerInForce() == SIG_IGN);
        {
            const PipeSignalMemento inner;
            CHECK(handlerInForce() == SIG_IGN);
        }
        CHECK(handlerInForce() == SIG_IGN);
    }
    CHECK(std::signal(SIGPIPE, before) == SIG_DFL);
}
#endif
