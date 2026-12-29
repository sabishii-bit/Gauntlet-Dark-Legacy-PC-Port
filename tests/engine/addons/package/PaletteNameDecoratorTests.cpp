#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/DefinitionBuilder.h"
#include "engine/addons/package/PackageKind.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PaletteNameDecorator.h"
#include "engine/addons/package/RefusalObserver.h"
#include "engine/core/Types.h"

using namespace gdl;

namespace {

constexpr std::string_view kPartName = "shared/stages.json";
constexpr KindField kWhat{.key = "what", .form = KindFieldForm::PaletteName};
constexpr KindField kId{.key = "id", .form = KindFieldForm::Name};
const std::vector<std::string> kPalette{"walker", "crate"};

using Fault = std::optional<DefinitionFault>;

class AnsweringBuilder final : public DefinitionBuilder {
public:
    Fault open(DefinitionForm form, const DefinitionMember& member) override {
        return answer("open", static_cast<s64>(form), member);
    }
    Fault openLevel(const DefinitionLevel& level) override {
        return answer("level " + std::string(level.source) + " " + std::string(level.name));
    }
    Fault takeNumber(const DefinitionMember& member, s64 number) override {
        return answer("number", number, member);
    }
    Fault takePosition(const DefinitionMember& member,
                       const DefinitionPosition& position) override {
        return answer("position", position.at(2), member);
    }
    Fault takeWord(const DefinitionMember& member, usize word) override {
        return answer("word", static_cast<s64>(word), member);
    }
    Fault takeName(const DefinitionMember& member, std::string_view name) override {
        return answer("name " + std::string(name), 0, member);
    }
    Fault close(DefinitionForm form, const DefinitionMember& member) override {
        return answer("close", static_cast<s64>(form), member);
    }
    SaveEffect saveEffect() const override { return SaveEffect::Play; }

    std::vector<std::string> calls;

private:
    Fault answer(const std::string& call, s64 value, const DefinitionMember& member) {
        return answer(call + " " + std::to_string(value) + "@" + std::to_string(member.place));
    }
    Fault answer(std::string call) {
        calls.push_back(std::move(call));
        return DefinitionFault{.reason = AddonWord::Range, .field = calls.size()};
    }
};

PackageRefusal unknown(std::string_view name, u64 place) {
    return PackageRefusal{.code = AddonCode::DefinitionPalette,
                          .stage = IntakeStage::S6,
                          .part = std::string(kPartName),
                          .place = place,
                          .values = {RefusalValue::ofText(name)}};
}

} // namespace

TEST_CASE("the palette's decorator hands every call and every answer on", "[addons][package]") {
    AnsweringBuilder subject;
    RefusalObserver unknownNames = RefusalObserver::keepingAll();
    PaletteNameDecorator builder(subject, kPalette, kPartName, unknownNames);
    const DefinitionMember member{.index = 3, .place = 7, .field = kWhat};
    const auto numbered = [](usize call) {
        return DefinitionFault{.reason = AddonWord::Range, .field = call};
    };

    CHECK(builder.open(DefinitionForm::Entry, member) == numbered(1));
    CHECK(builder.openLevel({.source = "base", .name = "G1"}) == numbered(2));
    CHECK(builder.takeNumber(member, -4) == numbered(3));
    CHECK(builder.takePosition(member, {1, 2, 3}) == numbered(4));
    CHECK(builder.takeWord(member, 5) == numbered(5));
    CHECK(builder.takeName(member, "walker") == numbered(6));
    CHECK(builder.takeName(member, "ghost") == numbered(7));
    CHECK(builder.close(DefinitionForm::List, member) == numbered(8));
    CHECK(builder.saveEffect() == SaveEffect::Play);
    CHECK(unknownNames.refusals() == std::vector{unknown("ghost", 7)});
    CHECK(subject.calls == std::vector<std::string>{"open 3@7", "level base G1", "number -4@7",
                                                    "position 3@7", "word 5@7", "name walker 0@7",
                                                    "name ghost 0@7", "close 2@7"});
}

TEST_CASE("a name that the palette does not have is kept with its part and place",
          "[addons][package]") {
    AnsweringBuilder subject;
    RefusalObserver first = RefusalObserver::stoppingAtTheFirst();
    RefusalObserver all = RefusalObserver::keepingAll();
    for (RefusalObserver* observer : {&first, &all}) {
        PaletteNameDecorator builder(subject, kPalette, kPartName, *observer);
        builder.takeName({.index = 0, .place = 10, .field = kWhat}, "crate");
        builder.takeName({.index = 0, .place = 20, .field = kId}, "ghost");
        CHECK(observer->refusals().empty());
        builder.takeName({.index = 0, .place = 30, .field = kWhat}, "walkers");
        builder.takeName({.index = 0, .place = 40, .field = kWhat}, "crat");
    }
    CHECK(first.refusals() == std::vector{unknown("walkers", 30)});
    CHECK(all.refusals() == std::vector{unknown("walkers", 30), unknown("crat", 40)});
}
