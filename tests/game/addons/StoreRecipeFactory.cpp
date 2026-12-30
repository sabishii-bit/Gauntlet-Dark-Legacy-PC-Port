#include "StoreRecipeFactory.h"

#include <filesystem>
#include <format>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/PackageMemoryAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/IntakeRequest.h"
#include "engine/addons/package/PackageIdentity.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageSource.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/addons/package/ScriptedSourceProxy.h"
#include "engine/addons/store/PackageJudge.h"
#include "engine/addons/store/PlatformStoreFileSystemAdapter.h"
#include "engine/addons/store/RecordingFileSystemProxy.h"
#include "engine/addons/store/RecoveredStoreFixture.h"
#include "engine/addons/store/RefusalRetryStrategy.h"
#include "engine/addons/store/StoreClockProxy.h"
#include "engine/addons/store/StoreEntryBuilder.h"
#include "engine/addons/store/StoreFolderBuilder.h"
#include "engine/addons/store/StoreIndexMemento.h"
#include "engine/addons/store/StoreIndexTextBuilder.h"
#include "engine/addons/store/StoreLimits.h"
#include "engine/addons/store/StorePathRuleChain.h"
#include "engine/addons/store/StoreRootRuleChain.h"
#include "engine/addons/store/StoredNameAdapter.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/FileLockAdapter.h"
#include "engine/platform/FilePresenceAdapter.h"
#include "engine/platform/SystemRefusal.h"

#include "FileRecipeFactory.h"
#include "SampleTextFlyweight.h"
#include "game/addons/StoredLabelsBuilder.h"

namespace gdl::test {

namespace {

using Bytes = std::vector<u8>;
using Files = std::map<std::string, Bytes>;
using Edit = std::function<void(StoreEntry&)>;

constexpr std::string_view kGameVersion = "1.2.0-beta";
constexpr std::string_view kLanternRoom =
    R"({"format":1,"id":"lantern-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Lantern Room","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":true}]})";
constexpr std::string_view kQuietRoom =
    R"({"format":1,"id":"quiet-room","version":[1,0,0],"api":1,"draft":1,)"
    R"("title":"Quiet Room","uses":[],)"
    R"("provides":[{"kind":"room-preset","name":"rules","auto-aim":false}]})";
constexpr std::string_view kWalkFile = "packages/evening-walk-a107acd483bcb190.gwad";
constexpr std::string_view kPartOfTheTarget = "copy.gwad.part";
constexpr std::string_view kDamagedProblem = "package.corrupt";
constexpr u32 kDayOfTheLantern = 20'812;
constexpr u32 kFirstDayOfTheQuietRoom = 20'785;
constexpr u32 kLastDayOfTheQuietRoom = 20'806;
constexpr u32 kDayAfterTheLatest = StoreLimits::kLatestDay + 1;
constexpr u64 kBytesOnAFullDrive = 1'048'576;
constexpr usize kBytesLostWhileReading = 100;
constexpr usize kLettersOfALongFolder = 200;
constexpr usize kLettersOfALongTitle = 49;

struct WatchedDisk {
    explicit WatchedDisk(const std::filesystem::path& root) : watched(real, root) {}

    PlatformStoreFileSystemAdapter real;
    RecordingFileSystemProxy watched;
};

std::shared_ptr<RecordingFileSystemProxy> diskBelow(const std::filesystem::path& root) {
    const auto disk = std::make_shared<WatchedDisk>(root);
    return {disk, &disk->watched};
}

PackageJudge gamesJudge() {
    return game::StoredLabelsBuilder::judgeOf(std::string(kGameVersion));
}

Bytes packageOf(std::string_view manifest) {
    return HostilePackageBuilder().part(SampleTextFlyweight::kManifestName, manifest).build().bytes;
}

Bytes eveningWalk() {
    return FileRecipeFactory::create("evening-walk-package").bytes.value();
}

Bytes laterEveningWalk() {
    HostilePackageBuilder builder;
    builder
        .part(SampleTextFlyweight::kManifestName,
              SampleTextFlyweight::changed(SampleTextFlyweight::kWalk, "[1,0,0]", "[1,1,0]"))
        .part(SampleTextFlyweight::kStagesName, SampleTextFlyweight::kStages);
    return builder.build().bytes;
}

Bytes lanternRoom() {
    return packageOf(kLanternRoom);
}

Bytes quietRoom() {
    return packageOf(kQuietRoom);
}

StoreEntry entryOf(const Bytes& package) {
    PackageMemoryAdapter source(package);
    const JudgedPackage judged = gamesJudge()(
        source, IntakeDepth::Full, PackageId{.bytes = PlainIdentityBuilder(package).build().id});
    return StoreEntryBuilder::buildInstalled({.package = judged.result.accepted.value(),
                                              .labels = judged.labels.value(),
                                              .fileBytes = package.size(),
                                              .today = kSampleDay})
        .value();
}

void switchOn(StoreEntry& entry) {
    entry.enabled = true;
}

void receive(StoreEntry& entry) {
    entry.state = StoredState::Received;
}

std::string placeOf(const StoreEntry& entry) {
    const StoreFolder folder =
        entry.state == StoredState::Installed ? StoreFolder::Packages : StoreFolder::Received;
    return std::format(
        "{}/{}", StoredNameAdapter::textOf(folder),
        StoredNameAdapter::textOf(StoredNameAdapter::packageName(entry.addon, entry.id)));
}

std::filesystem::path inStore(std::string_view name) {
    return std::filesystem::path(kStoreRootName) / name;
}

bool always() {
    return true;
}

class StoreScene {
public:
    explicit StoreScene(const std::filesystem::path& root)
        : m_root(root), m_installation(root), m_disk(diskBelow(root)) {
        m_clock->setDay(kSampleDay);
        for (const auto& [name, bytes] : std::initializer_list<std::pair<std::string_view, Bytes>>{
                 {"evening-walk.gwad", eveningWalk()},
                 {"evening-walk-2.gwad", laterEveningWalk()},
                 {"lantern-room.gwad", lanternRoom()},
                 {"quiet-room.gwad", quietRoom()},
                 {"api-newer.gwad",
                  FileRecipeFactory::create("manifest-with-level-2").bytes.value()},
                 {"definition-palette.gwad",
                  FileRecipeFactory::create("definition-that-places-walkers").bytes.value()}}) {
            beside(name, bytes);
        }
    }

    StoreScene& store() {
        m_hasStore = true;
        return *this;
    }
    StoreScene& holds(const Bytes& package, const Edit& edit = {}) {
        StoreEntry entry = entryOf(package);
        if (edit) {
            edit(entry);
        }
        m_files[placeOf(entry)] = package;
        m_index.entries.push_back(std::move(entry));
        return store();
    }
    StoreScene& lists(const Bytes& package) {
        m_index.entries.push_back(entryOf(package));
        return store();
    }
    StoreScene& file(std::string_view name, const Bytes& bytes) {
        m_files[std::string(name)] = bytes;
        return store();
    }
    StoreScene& indexWith(std::string_view sound, std::string_view hostile) {
        m_indexText = SampleTextFlyweight::changed(StoreIndexTextBuilder::build(m_index).value(),
                                                   sound, hostile);
        return *this;
    }
    StoreScene& withoutIndex() {
        m_hasIndex = false;
        return *this;
    }
    StoreScene& withoutPackages() {
        m_hasPackages = false;
        m_files.clear();
        return *this;
    }
    StoreScene& isHeld() {
        m_isHeld = true;
        return *this;
    }
    StoreScene& beside(std::string_view name, const Bytes& bytes) {
        const std::filesystem::path path = m_root / name;
        std::filesystem::create_directories(path.parent_path());
        writeFile(path, bytes);
        return *this;
    }
    StoreScene& installedIn(std::string_view folder, bool arisesOnThisSystem = true) {
        m_installation = m_root / folder;
        m_arisesOnThisSystem = arisesOnThisSystem;
        return *this;
    }
    StoreScene& judgedBy(PackageJudge judge) {
        m_judge = std::move(judge);
        return *this;
    }

    RecordingFileSystemProxy& disk() const { return *m_disk; }
    StoreClockProxy& clock() const { return *m_clock; }

    StoreRecipe build() const {
        if (m_hasStore) {
            buildStore();
        }
        StoreRecipe recipe{.installation = m_installation,
                           .services = {.fileSystem = m_disk,
                                        .clock = m_clock,
                                        .judge = m_judge,
                                        .patience = RefusalPatience::TriesAgain},
                           .disk = m_disk,
                           .arisesOnThisSystem = m_arisesOnThisSystem};
        if (m_isHeld) {
            recipe.heldLock = FileLockAdapter::tryLock(m_root / inStore("lock")).lock;
        }
        return recipe;
    }

private:
    void buildStore() const {
        StoreFolderBuilder folder(m_root / kStoreRootName);
        folder.withoutIndex();
        if (m_hasIndex) {
            folder.file("index.json",
                        m_indexText.value_or(StoreIndexTextBuilder::build(m_index).value()));
        }
        if (!m_hasPackages) {
            folder.withoutFolder("packages");
        }
        for (const auto& [name, bytes] : m_files) {
            folder.file(name, std::string(bytes.begin(), bytes.end()));
        }
        folder.build();
    }

    std::filesystem::path m_root;
    std::filesystem::path m_installation;
    std::shared_ptr<RecordingFileSystemProxy> m_disk;
    std::shared_ptr<StoreClockProxy> m_clock = std::make_shared<StoreClockProxy>();
    PackageJudge m_judge = nullptr;
    StoreIndexMemento m_index;
    std::optional<std::string> m_indexText;
    Files m_files;
    bool m_hasStore = false;
    bool m_hasIndex = true;
    bool m_hasPackages = true;
    bool m_isHeld = false;
    bool m_arisesOnThisSystem = true;
};

void threeAddonsAndAStranger(StoreScene& scene) {
    scene.holds(eveningWalk(), switchOn)
        .holds(lanternRoom(),
               [](StoreEntry& entry) {
                   receive(entry);
                   entry.addedDay = kDayOfTheLantern;
                   entry.usedDay = kDayOfTheLantern;
               })
        .holds(quietRoom(),
               [](StoreEntry& entry) {
                   entry.addedDay = kFirstDayOfTheQuietRoom;
                   entry.usedDay = kLastDayOfTheQuietRoom;
               })
        .file("packages/notes.txt", {'n', 'o', 't', 'e'});
}

Bytes withOneByteChanged(Bytes package) {
    package.back() ^= 1;
    return package;
}

void aProblemInEachEntry(StoreScene& scene) {
    scene
        .holds(eveningWalk(),
               [](StoreEntry& entry) {
                   switchOn(entry);
                   entry.problem = kDamagedProblem;
                   entry.lastRun = kDamagedProblem;
               })
        .holds(lanternRoom(),
               [](StoreEntry& entry) {
                   switchOn(entry);
                   receive(entry);
                   entry.adopted = true;
               })
        .holds(quietRoom())
        .file(kWalkFile, withOneByteChanged(eveningWalk()));
}

void asManyAddonsAsFit(StoreScene& scene) {
    for (usize number = 0; number < StoreLimits::kMostEntries; ++number) {
        scene.holds(SamplePackage::of(std::format("lamp-{:03}", number)).bytes,
                    number % 2 == 0 ? Edit{} : Edit{receive});
    }
}

JudgedPackage judgeOfALaterDraft(PackageSource& /*source*/, IntakeDepth /*depth*/,
                                 const PackageId& /*expectedId*/) {
    constexpr u64 kPlaceOfTheDraft = 66;
    return {.result = {.refusal = PackageRefusal{
                           .code = AddonCode::ApiDraft,
                           .part = std::string(SampleTextFlyweight::kManifestName),
                           .place = kPlaceOfTheDraft,
                           .values = {RefusalValue::ofInteger(1), RefusalValue::ofInteger(1),
                                      RefusalValue::ofInteger(2)}}}};
}

JudgedPackage judgeOfAnExchangedCopy(PackageSource& /*source*/, IntakeDepth depth,
                                     const PackageId& expectedId) {
    const Bytes exchanged = laterEveningWalk();
    PackageMemoryAdapter source(exchanged);
    return gamesJudge()(source, depth, expectedId);
}

JudgedPackage judgeOfAChangingFile(PackageSource& source, IntakeDepth depth,
                                   const PackageId& expectedId) {
    const Bytes sound = eveningWalk();
    const Bytes left(sound.begin(), sound.end() - kBytesLostWhileReading);
    ScriptedSourceProxy changing(left);
    changing.claimFileBytes(source.fileBytes().bytes);
    return gamesJudge()(changing, depth, expectedId);
}

JudgedPackage judgeOfAnEndlessTitle(PackageSource& source, IntakeDepth depth,
                                    const PackageId& expectedId) {
    JudgedPackage judged = gamesJudge()(source, depth, expectedId);
    if (judged.labels) {
        judged.labels->title.assign(kLettersOfALongTitle, 'a');
    }
    return judged;
}

const std::map<std::string_view, std::function<void(StoreScene&)>>& scenes() {
    using Scene = StoreScene;
    using enum StoreCallKind;
    static const std::map<std::string_view, std::function<void(StoreScene&)>> kScenes{
        {"no-store", [](Scene&) {}},
        {"empty-store", [](Scene& scene) { scene.store(); }},
        {"empty-store-on-a-full-drive",
         [](Scene& scene) { scene.store().disk().answerFreeBytes(kBytesOnAFullDrive); }},
        {"empty-store-whose-new-copy-is-exchanged",
         [](Scene& scene) { scene.store().judgedBy(judgeOfAnExchangedCopy); }},
        {"empty-store-with-a-broken-entry",
         [](Scene& scene) {
             scene.lists(lanternRoom()).indexWith(R"("lantern-room")", R"("Lantern-Room")");
         }},
        {"empty-store-with-another-file-at-the-name-of-evening-walk",
         [](Scene& scene) { scene.file(kWalkFile, {'n', 'o', 't', 'e'}); }},
        {"installation-beside-a-folder-of-letters",
         [](Scene& scene) {
             scene.installedIn("game")
                 .beside("game/readme.txt", {'n', 'o', 't', 'e'})
                 .beside("letters/letter.txt", {'n', 'o', 't', 'e'});
         }},
        {"installation-under-a-path-that-is-too-long",
         [](Scene& scene) {
             scene.installedIn(std::string(kLettersOfALongFolder, 'a'),
                               kSystemPathMeasure == PathMeasure::WholePath);
         }},
        {"installation-with-a-folder-of-data",
         [](Scene& scene) { scene.beside("data/levels.txt", {'n', 'o', 't', 'e'}); }},
        {"store-of-a-later-schema",
         [](Scene& scene) {
             scene.holds(eveningWalk()).indexWith(R"("schema": 1)", R"("schema": 2)");
         }},
        {"store-of-two-installed-one-received-and-one-unknown-file", &threeAddonsAndAStranger},
        {"store-with-256-entries", &asManyAddonsAsFit},
        {"store-with-a-broken-entry",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .lists(lanternRoom())
                 .indexWith(R"("lantern-room")", R"("Lantern-Room")");
         }},
        {"store-with-a-problem-in-each-entry", &aProblemInEachEntry},
        {"store-with-both-versions-of-evening-walk",
         [](Scene& scene) { scene.holds(eveningWalk(), switchOn).holds(laterEveningWalk()); }},
        {"store-with-evening-walk", [](Scene& scene) { scene.holds(eveningWalk()); }},
        {"store-with-evening-walk-and-a-file-at-the-target",
         [](Scene& scene) {
             scene.holds(eveningWalk()).beside("copy.gwad", {'n', 'o', 't', 'e'});
         }},
        {"store-with-evening-walk-and-a-link-for-its-packages",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .answerLook(inStore("packages"), recovered::lookWith(FilePresence::Link));
         }},
        {"store-with-evening-walk-and-a-target-that-cannot-be-written",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .refuseWhile({.kind = Create, .name = kPartOfTheTarget}, recovered::kDenied,
                              always);
         }},
        {"store-with-evening-walk-and-an-exchanged-lock",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .refuseWhile({.kind = CompareLock}, recovered::kDenied, always);
         }},
        {"store-with-evening-walk-and-an-index-elsewhere",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .answerLook(inStore("index.json"), recovered::lookWith(FilePresence::NotLocal));
         }},
        {"store-with-evening-walk-and-an-unreadable-index",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .refuseWhile({.kind = Open, .name = inStore("index.json")}, recovered::kDenied,
                              always);
         }},
        {"store-with-evening-walk-and-an-unwritable-lock",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .refuseWhile({.kind = TakeLock}, recovered::kDenied, always)
                 .refuseWhile({.kind = ProbeLock}, recovered::kDenied, always);
         }},
        {"store-with-evening-walk-and-no-locks",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .answerLock(FileLockOutcome::CannotLock, SystemRefusal{.number = 1});
         }},
        {"store-with-evening-walk-as-a-link",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .answerLook(inStore(kWalkFile), recovered::lookWith(FilePresence::Link));
         }},
        {"store-with-evening-walk-changing-as-it-is-read",
         [](Scene& scene) { scene.holds(eveningWalk()).judgedBy(judgeOfAChangingFile); }},
        {"store-with-evening-walk-damaged",
         [](Scene& scene) {
             scene.holds(eveningWalk()).file(kWalkFile, withOneByteChanged(eveningWalk()));
         }},
        {"store-with-evening-walk-elsewhere",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .answerLook(inStore(kWalkFile), recovered::lookWith(FilePresence::NotLocal));
         }},
        {"store-with-evening-walk-held-by-another-program",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .refuseWhile({.kind = Remove, .name = inStore(kWalkFile)},
                              recovered::refusalOf(RefusalMeaning::Held), always);
         }},
        {"store-with-evening-walk-of-an-earlier-draft",
         [](Scene& scene) { scene.holds(eveningWalk()).judgedBy(judgeOfALaterDraft); }},
        {"store-with-evening-walk-on", [](Scene& scene) { scene.holds(eveningWalk(), switchOn); }},
        {"store-with-evening-walk-on-held-by-a-game",
         [](Scene& scene) { scene.holds(eveningWalk(), switchOn).isHeld(); }},
        {"store-with-evening-walk-that-cannot-be-listed",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .judgedBy(judgeOfAnEndlessTitle)
                 .clock()
                 .setDay(kDayAfterTheLatest);
         }},
        {"store-with-evening-walk-unreadable",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .disk()
                 .refuseWhile({.kind = Open, .name = inStore(kWalkFile)}, recovered::kDenied,
                              always);
         }},
        {"store-with-evening-walk-unreadable-and-no-index",
         [](Scene& scene) {
             scene.holds(eveningWalk())
                 .withoutIndex()
                 .disk()
                 .refuseWhile({.kind = Open, .name = inStore(kWalkFile)}, recovered::kDenied,
                              always);
         }},
        {"store-with-evening-walk-without-its-folder",
         [](Scene& scene) { scene.holds(eveningWalk()).withoutPackages(); }},
        {"store-with-lantern-room-on-and-quiet-room",
         [](Scene& scene) { scene.holds(lanternRoom(), switchOn).holds(quietRoom()); }},
        {"store-with-lantern-room-received",
         [](Scene& scene) { scene.holds(lanternRoom(), receive); }}};
    return kScenes;
}

} // namespace

StoreRecipe StoreRecipeFactory::create(std::string_view input, const std::filesystem::path& root) {
    const auto found = scenes().find(input);
    if (found == scenes().end()) {
        throw std::invalid_argument("no recipe for " + std::string(input));
    }
    StoreScene scene(root);
    found->second(scene);
    return scene.build();
}

std::vector<std::string_view> StoreRecipeFactory::inputs() {
    std::vector<std::string_view> inputs;
    for (const auto& [input, arrange] : scenes()) {
        inputs.push_back(input);
    }
    return inputs;
}

} // namespace gdl::test
