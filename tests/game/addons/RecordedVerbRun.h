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

template <class Act>
RecordedVerbRun recordVerbs(const std::vector<game::AddonVerbBinding>& commands,
                            std::string_view gameVersion, Act act) {
    const std::filesystem::path file = scratchDirectory("addon-verb-output") / "output.txt";
    RecordedVerbRun recorded;
    {
        const std::unique_ptr<std::FILE, error_stream::FileCloser> output{
            error_stream::openForWriting(file)};
        REQUIRE(output != nullptr);
        const game::AddonVerbFacade facade(output.get(), std::string(gameVersion), commands);
        recorded.log = errorTextWhile([&] { recorded.answer = act(facade); });
    }
    recorded.output = readTextFile(file);
    return recorded;
}

inline RecordedVerbRun recordVerbRun(const std::vector<std::string>& words,
                                     const std::vector<game::AddonVerbBinding>& commands,
                                     game::ProgramStart start = game::ProgramStart::Sound,
                                     std::string_view gameVersion = "1.2.0-beta") {
    const std::vector<std::string_view> views(words.begin(), words.end());
    return recordVerbs(commands, gameVersion, [&](const game::AddonVerbFacade& facade) {
        return facade.run(views, start);
    });
}

inline RecordedVerbRun recordRefusedWord(std::string_view word, game::ProgramStart start) {
    return recordVerbs({}, "1.2.0-beta", [&](const game::AddonVerbFacade& facade) {
        return facade.refuseWord(word, start);
    });
}

} // namespace gdl::test
