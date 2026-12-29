#pragma once

#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/io/File.h"

#include "LogCapture.h"
#include "TestSupport.h"
#include "game/addons/AddonVerbFacade.h"

namespace gdl::test {

struct RecordedVerbRun {
    std::optional<game::AddonVerbAnswer> answer;
    std::string output;
    std::string log;
};

inline RecordedVerbRun recordVerbRun(const std::vector<std::string>& words,
                                     std::vector<game::AddonVerbBinding> commands,
                                     game::ProgramStart start = game::ProgramStart::Sound,
                                     std::string_view gameVersion = "1.2.0-beta") {
    const std::filesystem::path file = scratchDirectory("addon-verb-output") / "output.txt";
    const std::vector<std::string_view> views(words.begin(), words.end());
    RecordedVerbRun recorded;
    {
        const std::unique_ptr<std::FILE, error_stream::FileCloser> output{
            error_stream::openForWriting(file)};
        REQUIRE(output != nullptr);
        const game::AddonVerbFacade facade(output.get(), std::string(gameVersion),
                                           std::move(commands));
        recorded.log = errorTextWhile([&] { recorded.answer = facade.run(views, start); });
    }
    recorded.output = readTextFile(file);
    return recorded;
}

} // namespace gdl::test
