#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <functional>
#include <new>
#include <optional>
#include <span>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <cerrno>

#include <unistd.h>
#endif

#include <catch2/catch_test_macros.hpp>

#include "engine/addons/PackageIdTextAdapter.h"
#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AcceptedPackage.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageLimits.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/packing/HostileFolderBuilder.h"
#include "engine/addons/store/FolderSnapshotBuilder.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreFolderFacade.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/addons/store/StoredPackageRuleChain.h"
#include "engine/core/Types.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SharedFileReadAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "ReadDenied.h"
#include "game/addons/SampleTextFlyweight.h"
#include "game/addons/StoredLabelsBuilder.h"

using namespace gdl;
using namespace std::chrono_literals;
using test::HostilePackageBuilder;
using test::SamplePackage;
using test::SampleTextFlyweight;
using test::StoreCallKind;

namespace {

using Bytes = std::vector<u8>;
using CallKinds = std::vector<StoreCallKind>;

#ifdef _WIN32
constexpr SystemRefusal kHeld{.number = 32};
constexpr SystemRefusal kBroken{.number = 23};
#else
constexpr SystemRefusal kHeld{.number = EACCES};
constexpr SystemRefusal kBroken{.number = EIO};
#endif

constexpr usize kEndless = 1'000;
constexpr std::string_view kStoreName = "store";
constexpr std::array kEveryDepth{IntakeDepth::Manifest, IntakeDepth::Definitions,
                                 IntakeDepth::Full};

SamplePackage packageOf(std::string_view addon, Bytes bytes) {
    SamplePackage package{
        .addon = std::string(addon), .version = 0, .bytes = std::move(bytes), .id = {}};
    package.id =
        test::PlainIdentityBuilder::hexText(test::PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

Bytes noise(usize bytes) {
    Bytes body;
    u32 seed = 7;
    for (usize place = 0; place < bytes; ++place) {
        seed = seed * 1'664'525U + 1'013'904'223U;
        body.push_back(static_cast<u8>(seed >> 24U));
    }
    return body;
}

SamplePackage packageWithStages(std::string_view stages) {
    return packageOf("evening-walk",
                     HostilePackageBuilder()
                         .part(SampleTextFlyweight::kManifestName, SampleTextFlyweight::kWalk)
                         .part(SampleTextFlyweight::kStagesName, stages)
                         .build()
                         .bytes);
}

struct AskedQuestion {
    IntakeDepth depth = IntakeDepth::Manifest;
    PackageId expectedId;

    bool operator==(const AskedQuestion&) const = default;
};

class StoredSample {
public:
    explicit StoredSample(SamplePackage package = SamplePackage::of("lantern"),
                          StoredState state = StoredState::Installed)
        : m_package(std::move(package)), m_scratch("stored-package-proof"),
          m_disk(m_system, m_scratch.path() / kStoreName),
          m_entry(PackageIdTextAdapter::fromText(m_package.id).value(),
                  StoredAddonId::fromText(m_package.addon).value()),
          m_judge(game::StoredLabelsBuilder::judgeOf("1.2.0")) {
        m_entry.fileBytes = m_package.bytes.size();
        m_entry.state = state;
    }

    StoredSample& lay() { return lay(m_package); }
    StoredSample& lay(const SamplePackage& stored) {
        return layAs(folder() + "/" + m_package.fileName(), stored.bytes);
    }
    StoredSample& layAs(std::string_view name, std::span<const u8> bytes) {
        test::StoreFolderBuilder(root())
            .file(name, std::string(bytes.begin(), bytes.end()))
            .build();
        return *this;
    }
    StoredSample& layNothing() {
        test::StoreFolderBuilder(root()).build();
        return *this;
    }

    StoredPackageProof prove(IntakeDepth depth = IntakeDepth::Full) {
        const StoredPackageRuleChain rules(
            StoreFolderFacade(m_disk, root()),
            [this](PackageSource& source, IntakeDepth asked, const PackageId& id) {
                m_questions.push_back({.depth = asked, .expectedId = id});
                return m_judge(source, asked, id);
            },
            RefusalRetryStrategy(m_clock, RefusalPatience::TriesAgain));
        return rules.prove(m_entry, depth, m_stop.get_token());
    }

    PackageRefusal refusal(IntakeDepth depth = IntakeDepth::Full) {
        StoredPackageProof proof = prove(depth);
        CHECK_FALSE(proof.proven.has_value());
        REQUIRE(proof.refusal.has_value());
        return *std::move(proof.refusal);
    }

    CallKinds calls() const {
        CallKinds kinds;
        for (const test::StoreCall& call : m_disk.calls()) {
            kinds.push_back(call.kind);
        }
        return kinds;
    }

    std::string folder() const {
        return m_entry.state == StoredState::Installed ? "packages" : "received";
    }
    std::filesystem::path name() const {
        return std::filesystem::path(folder()) / m_package.fileName();
    }
    std::filesystem::path file() const { return root() / name(); }
    const SamplePackage& package() const { return m_package; }
    test::HostileFolderBuilder& scratch() { return m_scratch; }
    test::RecordingFileSystemProxy& disk() { return m_disk; }
    test::StoreClockProxy& clock() { return m_clock; }
    std::stop_source& stop() { return m_stop; }
    StoreEntry& entry() { return m_entry; }
    PackageJudge& judge() { return m_judge; }
    const std::vector<AskedQuestion>& questions() const { return m_questions; }
    std::filesystem::path root() const { return m_scratch.path() / kStoreName; }

private:
    SamplePackage m_package;
    test::HostileFolderBuilder m_scratch;
    PlatformStoreFileSystemAdapter m_system;
    test::RecordingFileSystemProxy m_disk;
    test::StoreClockProxy m_clock;
    std::stop_source m_stop;
    StoreEntry m_entry;
    PackageJudge m_judge;
    std::vector<AskedQuestion> m_questions;
};

PackageRefusal withNumber(AddonCode code, SystemRefusal refusal) {
    return {.code = code, .values = {RefusalValue::ofInteger(refusal.number)}};
}

PackageRefusal ofTheReader(AddonCode code) {
    return {.code = code, .values = {RefusalValue::ofWord(AddonWord::S0)}};
}

FileLook standing(FilePresence presence) {
    return {.presence = presence, .length = 0, .refusal = std::nullopt};
}

Bytes wholeFile(const ReadableStoreFile& file) {
    Bytes bytes(file.length());
    REQUIRE(file.readAt(0, bytes).outcome == FileReadOutcome::Whole);
    return bytes;
}

} // namespace

TEST_CASE("a sound package is proven in the folder of its state, at each depth, in one pass",
          "[addons][store]") {
    for (const StoredState state : {StoredState::Installed, StoredState::Received}) {
        for (const IntakeDepth depth : kEveryDepth) {
            StoredSample sample(SamplePackage::of("lantern"), state);
            sample.lay();
            const test::FolderSnapshot before = test::FolderSnapshotBuilder::build(sample.root());

            const StoredPackageProof proof = sample.prove(depth);
            CHECK_FALSE(proof.refusal.has_value());
            REQUIRE(proof.proven.has_value());
            const ProvenPackage& proven = proof.proven.value();
            CHECK((proven.package->identity.id == sample.entry().id));
            CHECK(proven.labels.title == "Lantern Room");
            CHECK((sample.questions() ==
                   std::vector<AskedQuestion>{{.depth = depth, .expectedId = sample.entry().id}}));
            CHECK((sample.calls() == CallKinds{StoreCallKind::List, StoreCallKind::Open,
                                               StoreCallKind::Read, StoreCallKind::Read}));
            CHECK(sample.disk().calls().front().name == sample.folder());
            CHECK(sample.disk().calls().at(1).name == sample.name());
            CHECK((test::FolderSnapshotBuilder::build(sample.root()) == before));
        }
    }
}

TEST_CASE("what was proven is handed over as the open file, whatever becomes of its name",
          "[addons][store]") {
    StoredSample sample;
    const StoredPackageProof proof = sample.lay().prove();
    REQUIRE(proof.proven.has_value());
    REQUIRE(std::filesystem::remove(sample.file()));
    CHECK((wholeFile(*proof.proven->file) == sample.package().bytes));
}

TEST_CASE("one changed byte makes a package corrupt, wherever it lies", "[addons][store]") {
    const SamplePackage sound = SamplePackage::of("lantern");
    for (const usize place : {usize{0}, sound.bytes.size() / 2, sound.bytes.size() - 1}) {
        INFO("byte " << place);
        SamplePackage changed = sound;
        changed.bytes.at(place) ^= 1U;
        for (const StoredState state : {StoredState::Installed, StoredState::Received}) {
            StoredSample sample(sound, state);
            CHECK((sample.lay(changed).refusal() ==
                   PackageRefusal{.code = AddonCode::PackageCorrupt}));
            CHECK(std::filesystem::exists(sample.file()));
        }
    }
}

TEST_CASE("a file of many chunks is hashed to its last byte, also when intake refuses it early",
          "[addons][store]") {
    const SamplePackage unsound = packageOf("noise", noise(2 * PackageLimits::kChunkBytes + 9));
    StoredSample whole(unsound);
    CHECK(whole.lay().refusal(IntakeDepth::Manifest).code == AddonCode::ContainerMagic);

    SamplePackage changed = unsound;
    changed.bytes.back() ^= 1U;
    StoredSample touched(unsound);
    CHECK((touched.lay(changed).refusal(IntakeDepth::Manifest) ==
           PackageRefusal{.code = AddonCode::PackageCorrupt}));
}

TEST_CASE("a file of another length is corrupt before a byte of it is read", "[addons][store]") {
    SamplePackage longer = SamplePackage::of("lantern");
    longer.bytes.push_back(0);
    SamplePackage shorter = SamplePackage::of("lantern");
    shorter.bytes.pop_back();
    for (const SamplePackage& stored : {longer, shorter}) {
        StoredSample sample;
        CHECK((sample.lay(stored).refusal() == PackageRefusal{.code = AddonCode::PackageCorrupt}));
        CHECK((sample.calls() == CallKinds{StoreCallKind::List, StoreCallKind::Open}));
        CHECK(sample.questions().empty());
    }
}

TEST_CASE("another sound package under the name is corrupt", "[addons][store]") {
    const SamplePackage other = SamplePackage::of("lantern", 1);
    StoredSample sample;
    REQUIRE(other.bytes.size() == sample.package().bytes.size());
    CHECK((sample.lay(other).refusal() == PackageRefusal{.code = AddonCode::PackageCorrupt}));
}

TEST_CASE("a sound package that says it is another add-on than its entry is corrupt",
          "[addons][store]") {
    SamplePackage renamed = SamplePackage::of("lantern");
    renamed.addon = "meadow";
    StoredSample sample(renamed);
    CHECK((sample.lay().refusal() == PackageRefusal{.code = AddonCode::PackageCorrupt}));
}

TEST_CASE("a package is missing without its file or without the folder of its state",
          "[addons][store]") {
    const PackageRefusal missing{.code = AddonCode::PackageMissing};
    StoredSample nothing;
    CHECK((nothing.layNothing().refusal() == missing));

    StoredSample inTheOther;
    inTheOther.layAs("received/" + inTheOther.package().fileName(), inTheOther.package().bytes);
    CHECK((inTheOther.refusal() == missing));

    StoredSample withoutFolder;
    test::StoreFolderBuilder(withoutFolder.root()).withoutFolder("packages").build();
    CHECK((withoutFolder.refusal() == missing));

    StoredSample withoutStore;
    CHECK((withoutStore.refusal() == missing));

    for (const StoredSample* sample : {&nothing, &inTheOther, &withoutFolder, &withoutStore}) {
        CHECK((sample->calls() == CallKinds{StoreCallKind::List}));
    }
}

TEST_CASE("a file whose name differs only in the case of a letter is not the package",
          "[addons][store]") {
    StoredSample sample;
    std::string shouted = sample.package().fileName();
    shouted.front() = 'L';
    sample.layAs("packages/" + shouted, sample.package().bytes);

    CHECK((sample.refusal() == PackageRefusal{.code = AddonCode::PackageMissing}));
    CHECK((sample.calls() == CallKinds{StoreCallKind::List}));
}

TEST_CASE("a file that goes between the look and the opening is missing", "[addons][store]") {
    StoredSample sample;
    sample.lay();
    sample.disk().refuse({.kind = StoreCallKind::Open}, kHeld);
    sample.clock().meetAtEachWait(
        [&](std::chrono::milliseconds) { std::filesystem::remove(sample.file()); });
    CHECK((sample.refusal() == PackageRefusal{.code = AddonCode::PackageMissing}));
}

TEST_CASE("a folder or a link under the name of a package is no package and is never opened",
          "[addons][store]") {
    const PackageRefusal notRegular{.code = AddonCode::PackageNotRegular};
    StoredSample folder;
    folder.layNothing();
    REQUIRE(std::filesystem::create_directory(folder.file()));
    CHECK((folder.refusal() == notRegular));
    CHECK((folder.calls() == CallKinds{StoreCallKind::List}));

    for (const FilePresence presence : {FilePresence::Link, FilePresence::Other}) {
        StoredSample told;
        told.lay().disk().answerLook(told.name(), standing(presence));
        CHECK((told.refusal() == notRegular));
        CHECK((told.calls() == CallKinds{StoreCallKind::List}));
    }

    StoredSample link;
    link.layNothing();
    link.scratch().file("elsewhere.gwad",
                        std::string(link.package().bytes.begin(), link.package().bytes.end()));
    const std::string name = std::string(kStoreName) + "/" + link.name().generic_string();
    if (link.scratch().symbolicLink(name, link.scratch().path() / "elsewhere.gwad")) {
        CHECK((link.refusal() == notRegular));
        CHECK((link.calls() == CallKinds{StoreCallKind::List}));
    }
}

TEST_CASE("a package that is not on this device is told so and never opened", "[addons][store]") {
    StoredSample sample;
    sample.lay().disk().answerLook(sample.name(), standing(FilePresence::NotLocal));
    CHECK((sample.refusal() == PackageRefusal{.code = AddonCode::PackageNotLocal}));
    CHECK((sample.calls() == CallKinds{StoreCallKind::List}));
}

TEST_CASE("a package that another program holds is tried again and is then unreadable",
          "[addons][store]") {
    const PackageRefusal unreadable = withNumber(AddonCode::PackageUnreadable, kHeld);
    for (const StoreCallKind kind :
         {StoreCallKind::List, StoreCallKind::Open, StoreCallKind::Read}) {
        StoredSample held;
        held.lay().disk().refuse({.kind = kind}, kHeld, kEndless);
        CHECK((held.refusal() == unreadable));
        CHECK(held.clock().elapsed() == 8s);

        StoredSample freed;
        freed.lay().disk().refuse({.kind = kind}, kHeld, 3);
        CHECK(freed.prove().proven.has_value());
        CHECK(freed.clock().elapsed() == 600ms);
    }
}

TEST_CASE("a file that is really held is unreadable and stays as it is", "[addons][store]") {
#ifndef _WIN32
    if (geteuid() == 0) {
        SKIP("permissions do not bind this user");
    }
#endif
    StoredSample sample;
    sample.lay();
    {
        const test::ReadDenied keeper(sample.file());
        CHECK((sample.refusal() == withNumber(AddonCode::PackageUnreadable, kHeld)));
    }
    CHECK(sample.prove().proven.has_value());
}

TEST_CASE("a package behind a broken disk or an unreadable folder is unreadable at once",
          "[addons][store]") {
    const PackageRefusal unreadable = withNumber(AddonCode::PackageUnreadable, kBroken);
    for (const StoreCallKind kind :
         {StoreCallKind::List, StoreCallKind::Open, StoreCallKind::Read}) {
        StoredSample sample;
        sample.lay().disk().refuse({.kind = kind}, kBroken);
        CHECK((sample.refusal() == unreadable));
        CHECK(sample.clock().pauses().empty());
    }

    StoredSample behindALink;
    behindALink.lay().disk().answerLook("packages", standing(FilePresence::Link));
    CHECK((behindALink.refusal() == PackageRefusal{.code = AddonCode::PackageUnreadable}));
}

TEST_CASE("a refusal by intake keeps its own code and all that it tells", "[addons][store]") {
    const SamplePackage unsound = packageWithStages(
        SampleTextFlyweight::changed(SampleTextFlyweight::kStages, "base:G1", "dc:G1"));
    StoredSample sample(unsound);
    PackageMemoryAdapter image(unsound.bytes);
    const JudgedPackage judged = sample.judge()(image, IntakeDepth::Full, sample.entry().id);
    REQUIRE(judged.result.refusal.has_value());

    const PackageRefusal refusal = sample.lay().refusal(IntakeDepth::Full);
    CHECK((refusal == judged.result.refusal.value()));
    CHECK_FALSE(refusal.part.empty());
    CHECK(sample.prove(IntakeDepth::Manifest).proven.has_value());
}

TEST_CASE("intake's words for a file become the store's words for a package", "[addons][store]") {
    const std::array<std::pair<PackageRefusal, PackageRefusal>, 5> words{
        std::pair{withNumber(AddonCode::FileChanged, kBroken),
                  PackageRefusal{.code = AddonCode::PackageChanged}},
        std::pair{withNumber(AddonCode::FileIdentity, kBroken),
                  PackageRefusal{.code = AddonCode::PackageCorrupt}},
        std::pair{withNumber(AddonCode::FileUnreadable, kBroken),
                  withNumber(AddonCode::PackageUnreadable, kBroken)},
        std::pair{ofTheReader(AddonCode::IntakeMemory), ofTheReader(AddonCode::IntakeMemory)},
        std::pair{withNumber(AddonCode::ApiNewer, kBroken),
                  withNumber(AddonCode::ApiNewer, kBroken)}};
    for (const auto& [ofIntake, ofTheStore] : words) {
        StoredSample sample;
        sample.lay().judge() = [&](PackageSource&, IntakeDepth, const PackageId&) {
            return JudgedPackage{.result = {.refusal = ofIntake}};
        };
        CHECK((sample.refusal() == ofTheStore));
    }
}

TEST_CASE("nothing that is thrown leaves the proof, and half an answer proves nothing",
          "[addons][store]") {
    const std::array<std::pair<std::function<JudgedPackage()>, AddonCode>, 4> judges{
        std::pair{[]() -> JudgedPackage { throw std::bad_alloc(); }, AddonCode::IntakeMemory},
        std::pair{[]() -> JudgedPackage { throw std::runtime_error("broken"); },
                  AddonCode::IntakeInternal},
        std::pair{[] { return JudgedPackage{}; }, AddonCode::IntakeInternal},
        std::pair{[] { return JudgedPackage{.result = {.accepted = AcceptedPackage{}}}; },
                  AddonCode::IntakeInternal}};
    for (const auto& [answer, code] : judges) {
        StoredSample sample;
        sample.lay().judge() = [&](PackageSource&, IntakeDepth, const PackageId&) {
            return answer();
        };
        CHECK((sample.refusal() == ofTheReader(code)));
    }
}

TEST_CASE("a request to stop ends the proof without an answer, whatever was found",
          "[addons][store]") {
    const auto saysNothing = [](const StoredPackageProof& proof) {
        return !proof.proven.has_value() && !proof.refusal.has_value();
    };
    StoredSample before;
    before.stop().request_stop();
    CHECK(saysNothing(before.lay().prove()));

    StoredSample whileWaiting;
    whileWaiting.lay().disk().refuse({.kind = StoreCallKind::Open}, kHeld, kEndless);
    whileWaiting.clock().meetAtEachWait([&](std::chrono::milliseconds) {
        whileWaiting.stop().request_stop();
        whileWaiting.clock().stop();
    });
    CHECK(saysNothing(whileWaiting.prove()));
    CHECK(whileWaiting.clock().pauses().size() == 1);

    StoredSample whileReading(packageOf("noise", noise(4 * PackageLimits::kChunkBytes)));
    const PackageJudge judge = whileReading.judge();
    whileReading.lay().judge() = [&](PackageSource& source, IntakeDepth depth,
                                     const PackageId& id) {
        Bytes window(PackageLimits::kChunkBytes);
        CHECK(source.read(window).bytes == window.size());
        whileReading.stop().request_stop();
        return judge(source, depth, id);
    };
    CHECK(saysNothing(whileReading.prove()));
    CHECK(std::ranges::count(whileReading.calls(), StoreCallKind::Read) == 1);
}

TEST_CASE("a stored package is opened in its place without a judge and with no byte read",
          "[addons][store]") {
    StoredSample sample;
    const StoreFolderFacade folder(sample.lay().disk(), sample.root());
    const RefusalRetryStrategy retries(sample.clock(), RefusalPatience::TriesAgain);
    const StoredPackageOpening opened =
        StoredPackageRuleChain::openInPlace(folder, sample.entry(), retries);
    CHECK_FALSE(opened.refusal.has_value());
    REQUIRE(opened.file != nullptr);
    CHECK((sample.calls() == CallKinds{StoreCallKind::List, StoreCallKind::Open}));
    CHECK((wholeFile(*opened.file) == sample.package().bytes));

    ++sample.entry().fileBytes;
    const StoredPackageOpening other =
        StoredPackageRuleChain::openInPlace(folder, sample.entry(), retries);
    CHECK(other.file == nullptr);
    CHECK((other.refusal == PackageRefusal{.code = AddonCode::PackageCorrupt}));
}

#ifndef _WIN32
TEST_CASE("a file that is cut while it is read is a changed package", "[addons][store]") {
    StoredSample sample;
    const PackageJudge judge = sample.judge();
    sample.lay().judge() = [&](PackageSource& source, IntakeDepth depth, const PackageId& id) {
        std::filesystem::resize_file(sample.file(), 20);
        return judge(source, depth, id);
    };
    CHECK((sample.refusal() == PackageRefusal{.code = AddonCode::PackageChanged}));
}
#endif
