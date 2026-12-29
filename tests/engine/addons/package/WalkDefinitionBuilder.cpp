#include "engine/addons/package/WalkDefinitionBuilder.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>

#include "engine/addons/package/PackageLimits.h"

namespace gdl::test {

namespace {

constexpr std::string_view kBegin = R"({"format":1,"levels":{)";
constexpr std::string_view kEnd = "}}";
constexpr std::string_view kEndOfAStage = "]";
constexpr std::string_view kBeginOfAWalker = R"({"id":")";
constexpr std::string_view kEndOfAWalker = R"(","what":"walker","point":[0,0,0]})";
constexpr usize kWalkersOfAStage = 256;
constexpr usize kNumberDigits = 5;
constexpr usize kShortestName = 26;
constexpr usize kWalkerBytes = kBeginOfAWalker.size() + kShortestName + kEndOfAWalker.size();

std::string beginOfAStage(usize stage) {
    return (stage == 0 ? "" : ",") + (R"("base:L)" + std::to_string(100 + stage)) + R"(":[)";
}

usize bytesBefore(usize walker) {
    return walker % kWalkersOfAStage == 0
               ? beginOfAStage(walker / kWalkersOfAStage).size() + kEndOfAStage.size()
               : 1;
}

std::string nameOf(usize walker, usize length) {
    const std::string number = std::to_string(10'000 + walker);
    return std::string(length - kNumberDigits, 'w') + number;
}

} // namespace

std::string WalkDefinitionBuilder::ofBytes(usize bytes) {
    usize walkers = 0;
    usize written = kBegin.size() + kEnd.size();
    while (written + bytesBefore(walkers) + kWalkerBytes <= bytes) {
        written += bytesBefore(walkers) + kWalkerBytes;
        ++walkers;
    }
    std::string definition(kBegin);
    definition.reserve(bytes);
    for (usize walker = 0; walker < walkers; ++walker) {
        if (walker % kWalkersOfAStage == 0) {
            definition += walker == 0 ? "" : kEndOfAStage;
            definition += beginOfAStage(walker / kWalkersOfAStage);
        } else {
            definition += ',';
        }
        const usize added = std::min(bytes - written, PackageLimits::kLongestName - kShortestName);
        written += added;
        definition += kBeginOfAWalker;
        definition += nameOf(walker, kShortestName + added);
        definition += kEndOfAWalker;
    }
    definition += kEndOfAStage;
    definition += kEnd;
    if (definition.size() != bytes) {
        throw std::logic_error("no walk has this number of bytes");
    }
    return definition;
}

} // namespace gdl::test
