#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace gdl::test {

class SpawnLineCorpusFactory {
public:
    static std::vector<std::string> lines();
    static std::string answerTo(std::string_view line);
};

} // namespace gdl::test
