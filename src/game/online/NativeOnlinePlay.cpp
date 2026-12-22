#include "game/online/NativeOnlinePlay.h"

#include <algorithm>
#include <exception>
#include <optional>
#include <span>
#include <utility>

#include "engine/core/Log.h"
#include "engine/core/Types.h"

#include "game/characters/CharacterProfile.h"
#include "game/netplay/OnlineParty.h"
#include "game/netplay/RollbackExchange.h"
#include "game/online/LivePresentation.h"
#include "game/online/NativeOnlinePlayData.h"
#include "game/online/TravelOpening.h"

namespace gdl::game {
namespace {
std::string_view failureDescription(NativeOnlinePlay::Failure failure) {
    switch (failure) {
    case NativeOnlinePlay::Failure::None: return {};
    case NativeOnlinePlay::Failure::Session: return "Online session ended";
    case NativeOnlinePlay::Failure::Scene: return "Native simulation could not safely continue";
    case NativeOnlinePlay::Failure::Assets: return "Required stage assets could not be loaded";
    case NativeOnlinePlay::Failure::Input: return "Online input could not be admitted";
    case NativeOnlinePlay::Failure::Presentation: return "Online transition could not be presented";
    case NativeOnlinePlay::Failure::Party: return "Online character progress disagrees";
    }
    return "Online scene stopped";
}
std::string_view inputAdmissionDescription(RollbackInputs::Admission result) {
    switch (result) {
    case RollbackInputs::Admission::Accepted: return "accepted";
    case RollbackInputs::Admission::Duplicate: return "duplicate";
    case RollbackInputs::Admission::Stale: return "stale";
    case RollbackInputs::Admission::Invalid: return "invalid";
    case RollbackInputs::Admission::WrongPeer: return "wrong peer";
    case RollbackInputs::Admission::WrongEpoch: return "wrong epoch";
    case RollbackInputs::Admission::WrongGrant: return "wrong seat grant";
    case RollbackInputs::Admission::TooEarly: return "ahead of input window";
    case RollbackInputs::Admission::Conflict: return "conflicting input";
    }
    return "unknown";
}

}

std::optional<MatchParty> NativeOnlinePlay::Data::profilesOf(std::span<const PartyMember> members,
                                                             const MatchOwners& owners) {
    MatchParty profiles;
    for (const auto& member : members) {
        if (member.player < 0 || member.player >= static_cast<s32>(profiles.size())) {
            return std::nullopt;
        }
        const auto seat = static_cast<usize>(member.player);
        if (owners[seat] == 0 || profiles[seat]) {
            return std::nullopt;
        }
        profiles[seat] = CharacterProfile::capture(member.save);
        if (!profiles[seat]) {
            return std::nullopt;
        }
    }
    for (usize seat = 0; seat < profiles.size(); ++seat) {
        if (profiles[seat].has_value() != (owners[seat] != 0)) {
            return std::nullopt;
        }
    }
    return profiles;
}

bool NativeOnlinePlay::Data::sameProfiles(const MatchParty& local, const MatchParty& received) {
    for (usize seat = 0; seat < local.size(); ++seat) {
        if (local[seat].has_value() != received[seat].has_value()) {
            return false;
        }
        if (local[seat]) {
            const auto a = CharacterProfilePacket::encode(*local[seat]);
            const auto b = CharacterProfilePacket::encode(*received[seat]);
            if (!a || !b || *a != *b) {
                return false;
            }
        }
    }
    return true;
}

void NativeOnlinePlay::Data::Level::unbind() {
    detach();
    scene.endRecordedAudio();
}

void NativeOnlinePlay::Data::Level::detach() {
    if (match != nullptr && boundEpoch != 0) {
        match->detachNativeInputs(boundEpoch);
    }
    match = nullptr;
    boundEpoch = 0;
    driver.clear();
}

NativeOnlinePlay::Data::Level::~Level() {
    if (auto* native = world.imported()) {
        native->stopSounds();
    }
    unbind();
    scene.close();
}

bool NativeOnlinePlay::Data::Level::bind(MatchSession& matchSession) {
    chain.active = {};
    chain.active.context = matchSession.context();
    chain.active.consoleRevision = matchSession.consoleRevision();
    chain.active.consolePermissions = matchSession.consolePermissions();
    return bindDriver(matchSession) && attach(matchSession);
}

bool NativeOnlinePlay::Data::Level::bindDriver(MatchSession& matchSession) {
    const auto& agreed = matchSession.context();
    return scene.beginRecordedAudio(agreed.epoch) &&
           driver.bind(scene, agreed, matchSession.localPeer(),
                       NativeRollbackDriver::AudioMode::Required);
}

bool NativeOnlinePlay::Data::Level::rebindDriver(MatchSession& matchSession) {
    const auto& agreed = matchSession.context();
    return scene.restartRecordedAudio(agreed.epoch) &&
           driver.rebind(scene, agreed, matchSession.localPeer(),
                         NativeRollbackDriver::AudioMode::Required);
}

bool NativeOnlinePlay::Data::Level::attach(MatchSession& matchSession) {
    matchSession.setRetainedTicks(chain.retained);
    const auto& agreed = matchSession.context();
    if (!matchSession.attachNativeInputs(
            agreed.epoch,
            [this](const RollbackExchange::Message& message, std::optional<u8> transit) {
                const auto admitted = [](RollbackInputs::Admission result) {
                    return result == RollbackInputs::Admission::Accepted ||
                           result == RollbackInputs::Admission::Duplicate ||
                           result == RollbackInputs::Admission::Stale;
                };
                if (!message.commands.empty()) {
                    const auto result = driver.submit(message.origin, message.commands);
                    if (!admitted(result)) {
                        log::error("Native input refused: reason={} epoch={} origin={} "
                                   "next={} confirmed={} sender_next={} commands={}",
                                   inputAdmissionDescription(result), message.epoch, message.origin,
                                   driver.nextTick(), driver.confirmedTick(), message.nextTick,
                                   message.commands.size());
                        return false;
                    }
                }
                if (transit) {
                    const auto result = driver.observePeerTick(message.origin, message.epoch,
                                                               message.nextTick, *transit);
                    if (!admitted(result)) {
                        log::error("Native progress refused: reason={} epoch={} origin={} "
                                   "next={} confirmed={} sender_next={} transit_ticks={}",
                                   inputAdmissionDescription(result), message.epoch, message.origin,
                                   driver.nextTick(), driver.confirmedTick(), message.nextTick,
                                   *transit);
                        return false;
                    }
                }
                return true;
            })) {
        return false;
    }
    match = &matchSession;
    boundEpoch = agreed.epoch;
    return true;
}

void NativeOnlinePlay::Data::SeatRumble::vibrate(s32 seat, s32 frames, ControlFeedback cue) {
    if (seat < 0 || seat >= static_cast<s32>(InputCommand::kSeats) ||
        m_data.appHaptics == nullptr) {
        return;
    }
    const auto local = m_data.selection->device(*m_data.session, static_cast<u8>(seat));
    const u32 held = m_data.pausedDevices | m_data.towerShop.devices();
    if (local && (held & (1U << static_cast<u32>(*local))) == 0) {
        m_data.appHaptics->vibrate(*local, frames, cue);
    }
}

void NativeOnlinePlay::Data::SeatRumble::stopRumble() {
    if (m_data.appHaptics != nullptr) {
        m_data.appHaptics->stopRumble();
    }
}

void NativeOnlinePlay::Data::quiet() {
    if (level) {
        level->scene.pauseGameplaySounds();
    }
    if (appHaptics != nullptr) {
        appHaptics->stopRumble();
    }
    advanced = false;
}

void NativeOnlinePlay::Data::close() {
    quiet();
    entry.close();
    completion.close();
    shop.close();
    saveShopTrades();
    towerShop.close(stageScene());
    catchUp.reset();
    follower.reset();
    feeds.clear();
    requested = false;
    verdictDeadline = {};
    level.reset();
    parent.reset();
    boundary.reset();
    joining.reset();
    terminal.reset();
    current.reset();
    secretParent.reset();
    shopSetup.reset();
    stages.clear();
    services = {};
    setup.reset();
    shown = {};
    device = nullptr;
    session = nullptr;
    selection = nullptr;
    appHaptics = nullptr;
    unlocks = nullptr;
    store = nullptr;
    options = {};
    arrival = {};
    phase = Phase::Closed;
    failure = Failure::None;
    failureDetail.clear();
    outcome = NativeRollbackDriver::Status::Held;
    epoch = entryEpoch = completionEpoch = 0;
    pausedDevices = 0;
    releasingDevices = 0;
    consoleCaptured = false;
    menuOver = false;
    consoleReplies.clear();
    consoleCheats = {};
    advanced = afterShop = saveAfterShop = shopFinished = false;
}

NativeOnlinePlay::Phase NativeOnlinePlay::Data::fail(Failure reason) {
    if (phase == Phase::Failed) {
        return phase;
    }
    if (session != nullptr) {
        failureDetail = session->failureDetail();
        if (failureDetail.empty()) {
            failureDetail = session->match().failureDetail();
        }
    }
    if (failureDetail.empty()) {
        failureDetail = failureDescription(reason);
    }
    log::error("Online stage stopped at epoch {}: {}", epoch, failureDetail);
    quiet();
    entry.close();
    completion.close();
    shop.close();
    saveShopTrades();
    towerShop.close(stageScene());
    catchUp.reset();
    failure = reason;
    phase = Phase::Failed;
    if (session != nullptr) {
        session->leave();
    }
    return phase;
}

NativeOnlinePlay::NativeOnlinePlay() : m_data(std::make_unique<Data>()) {}
NativeOnlinePlay::~NativeOnlinePlay() {
    close();
}

std::optional<u32> NativeOnlinePlay::sceneId(const LevelCatalog& catalog, const LevelRef& level) {
    if (level.realmId == -1) {
        return ExpansionStages::sceneId(level);
    }
    if (level.isTower()) {
        return level.name == "L1" && (level == LevelRef::tower() || catalog.byName("L1") == level)
                   ? std::optional<u32>{14 * 256 + 1}
                   : std::nullopt;
    }
    if (level.realmId < 0 || level.realmId >= 255 || level.index < 0 || level.index >= 255 ||
        catalog.byName(level.name) != level) {
        return std::nullopt;
    }
    return static_cast<u32>((level.realmId + 1) * 256 + level.index + 1);
}
std::optional<LevelRef> NativeOnlinePlay::levelOf(const LevelCatalog& catalog, u32 scene) {
    if (scene >= 0xfe00) {
        return ExpansionStages::levelOf(scene);
    }
    if (scene == 14 * 256 + 1) {
        return LevelRef::tower();
    }
    if (scene == 0 || scene > 65535 || scene % 256 == 0) {
        return std::nullopt;
    }
    const auto realmId = static_cast<s32>(scene / 256) - 1;
    const auto index = static_cast<usize>(scene % 256 - 1);
    for (const auto& realm : catalog.realms()) {
        if (realm.id == realmId && realm.id != LevelRef::kTowerRealm &&
            index < realm.levels.size()) {
            const auto level = catalog.byName(realm.levels[index]);
            if (level && sceneId(catalog, *level) == scene) {
                return level;
            }
        }
    }
    return std::nullopt;
}
bool NativeOnlinePlay::open(RenderDevice& device, const GameServices& services,
                            OnlineSession& session, OnlineParty& selection,
                            std::unique_ptr<NativePlaySetup> setup, const Links& links) {
    auto& data = *m_data;
    const auto& match = session.match();
    const bool joining =
        session.joiningStage() && MatchContext::admitsMembers(match.context().transition);
    const bool starting = !session.host() && match.phase() == MatchSession::Phase::Loading &&
                          (match.context().transition == MatchTransition::Start || joining);
    if (data.phase != Phase::Closed || !setup || !match.nativeInputs() ||
        setup->digest() != session.confirmedNativeSetup() ||
        session.phase() != OnlineSession::Phase::Active ||
        (match.phase() != MatchSession::Phase::Lobby && !starting) || services.levels == nullptr ||
        !services.levels->loaded() || !levelOf(*services.levels, setup->scene()) ||
        session.party() == nullptr) {
        return false;
    }
    const auto profiles = Data::profilesOf(setup->party(), match.context().owners);
    MatchOwners owners{};
    for (usize seat = 0; seat < owners.size(); ++seat) {
        owners[seat] = (*session.party())[seat] ? 1 : 0;
    }
    const auto bootstrap = Data::profilesOf(setup->party(), owners);
    if (!bootstrap || !Data::sameProfiles(*bootstrap, *session.party()) ||
        (starting && (!profiles || match.context().scene != setup->scene())) ||
        !selection.inputs(session, {})) {
        return false;
    }
    if (joining && match.context().transition == MatchTransition::Regroup) {
        if (!data.follower || !data.follower->acknowledged || !data.level || !data.setup ||
            data.follower->context.epoch != match.context().sourceEpoch ||
            data.level->driver.confirmedTick() != match.context().sourceTick ||
            data.follower->context.scene != match.context().scene) {
            return false;
        }
        setup->adoptTimer(*data.setup);
        data.current = data.level->opening.stage;
        data.options = data.level->opening.options;
    } else if (joining) {
        data.level.reset();
        const auto destination = levelOf(*services.levels, match.context().scene);
        if (!destination) {
            return false;
        }
        data.joining = TravelOpening::decode(session.joiningOpening(), match.context(),
                                             match.localPeer(), *destination, *session.party());
        if (!data.joining) {
            return false;
        }
    }
    data.follower.reset();
    if (session.host() && !session.match().prepare(setup->scene())) {
        return false;
    }
    data.device = &device;
    data.session = &session;
    data.selection = &selection;
    if (data.joining) {
        data.options = data.joining->options;
        data.arrival = data.joining->arrival;
        data.consoleCheats = data.options.consoleCheats;
        setup->stopTimeTotal() = data.joining->stopTimeTotal;
    } else if (!joining) {
        data.options = setup->options();
    }
    data.setup = std::move(setup);
    data.services = services;
    data.shown = data.setup->config();
    data.services.config = &data.shown;
    data.appHaptics = links.haptics;
    data.unlocks = links.unlocks;
    data.store = links.store;
    data.stages.bind(device, data.services,
                     {.haptics = &data.seatRumble,
                      .stopTimeTotal = &data.setup->stopTimeTotal(),
                      .hudStyles = links.hudStyles,
                      .soundtracks = links.soundtracks});
    data.stages.installExpansions(session.room()->settings.expansions);
    data.phase = Phase::Loading;
    return true;
}
void NativeOnlinePlay::close() {
    m_data->close();
}
NativeOnlinePlay::Phase NativeOnlinePlay::update(const SessionInputs::Frame& devices, bool read) {
    auto& data = *m_data;
    try {
        const auto result = data.updateFrame(devices, read);
        if (data.session != nullptr && result != Phase::Failed && !data.session->flush()) {
            return data.fail(Failure::Session);
        }
        return phase();
    } catch (const std::exception& error) {
        log::error("Native online stage failed: {}", error.what());
        return data.fail(Failure::Scene);
    }
}
bool NativeOnlinePlay::pause(s32 device) {
    auto& data = *m_data;
    if (data.session == nullptr || data.towerShop.visiting() ||
        (data.phase != Phase::Playing && data.phase != Phase::Loading &&
         data.phase != Phase::Shopping) ||
        device < -1 || device >= static_cast<s32>(InputCommand::kSeats)) {
        return false;
    }
    u32 mask = 0;
    for (const auto seat : data.session->seats()) {
        const auto local = data.selection->device(*data.session, seat);
        if (local && (device == -1 || *local == device)) {
            if (data.level && data.level->boundEpoch != 0 &&
                !data.level->driver.clearPendingInput(seat)) {
                data.fail(Failure::Scene);
                return false;
            }
            mask |= 1U << static_cast<u32>(*local);
        }
    }
    data.pausedDevices |= mask;
    data.releasingDevices &= ~mask;
    if (mask != 0 && data.appHaptics != nullptr) {
        data.appHaptics->stopRumble();
    }
    return mask != 0;
}
bool NativeOnlinePlay::resume(s32 device) {
    if (device < -1 || device >= static_cast<s32>(InputCommand::kSeats)) {
        return false;
    }
    const u32 mask = device == -1 ? m_data->pausedDevices : (1U << static_cast<u32>(device));
    const u32 captured = m_data->pausedDevices & mask;
    m_data->pausedDevices &= ~mask;
    m_data->releasingDevices |= captured;
    return captured != 0;
}
u32 NativeOnlinePlay::pausedDevices() const {
    return m_data->pausedDevices;
}
u32 NativeOnlinePlay::releasingDevices() const {
    return m_data->releasingDevices;
}
void NativeOnlinePlay::setMenuOver(bool over) {
    m_data->menuOver = over;
}
s32 NativeOnlinePlay::hintScrollOwner() const {
    return m_data->level ? m_data->level->scene.hintScrollOwner() : -1;
}
bool NativeOnlinePlay::hintScrollShown() const {
    return m_data->level && m_data->level->scene.hintScrollShown();
}
void NativeOnlinePlay::followSettings(const GameConfig& local) {
    followLivePresentation(m_data->shown, local);
}
const GameConfig& NativeOnlinePlay::presentedConfig() const {
    return m_data->shown;
}
const NativePlaySetup* NativeOnlinePlay::setup() const {
    return m_data->setup.get();
}

void NativeOnlinePlay::render(RenderDevice& device, const Mat4& projection, f32 width, f32 height,
                              [[maybe_unused]] f64 seconds, f32 frameBlend) {
    auto& data = *m_data;
    if (data.phase == Phase::Closed || data.phase == Phase::Failed) {
        return;
    }
    if (data.phase == Phase::Loading && data.completion.visible()) {
        data.completion.render(device, projection, width, height);
    } else if (data.shop.isOpen()) {
        data.shop.render(device, projection, width, height);
    } else if (data.phase == Phase::Loading && data.entry.visible()) {
        data.entry.render(device, projection, width, height);
    } else if (data.level && data.towerShop.visiting()) {
        data.towerShop.render(device, projection, width, height);
    } else if (data.level) {
        data.level->scene.setMenuOver(data.menuOver);
        data.level->scene.render(device, projection, width, height, false,
                                 data.advanced ? std::clamp(frameBlend, 0.0f, 1.0f) : 1.0f);
    }
}
NativeOnlinePlay::Phase NativeOnlinePlay::phase() const {
    return m_data->phase == Phase::Playing && m_data->pausedDevices != 0 ? Phase::Paused
                                                                         : m_data->phase;
}
NativeOnlinePlay::Failure NativeOnlinePlay::failure() const {
    return m_data->failure;
}
std::string_view NativeOnlinePlay::failureDetail() const {
    return m_data->failureDetail;
}
NativeRollbackDriver::Status NativeOnlinePlay::outcome() const {
    return m_data->outcome;
}
const PlayScene* NativeOnlinePlay::scene() const {
    return m_data->level ? &m_data->level->scene : nullptr;
}
const LevelWorld* NativeOnlinePlay::world() const {
    return m_data->level ? &m_data->level->world : nullptr;
}

const StageOpeningBuilder::Opening* NativeOnlinePlay::stageOpening() const {
    return m_data->level ? &m_data->level->opening : nullptr;
}

const SecretReturnCommand* NativeOnlinePlay::stageReturn() const {
    return m_data->level && m_data->level->resumed ? &*m_data->level->resumed : nullptr;
}

const EpochInputJournal* NativeOnlinePlay::stageJournal() const {
    return m_data->level ? &m_data->level->driver.journal() : nullptr;
}

std::optional<NativeStateDigest::Digest>
NativeOnlinePlay::stageDigest(PlayScene::NativeDigestProfile* profile) {
    if (!m_data->level) {
        return std::nullopt;
    }
    const auto sceneDigest = m_data->level->scene.nativeAgreementDigest(profile);
    if (!sceneDigest) {
        return std::nullopt;
    }
    const auto& driver = m_data->level->driver;
    return NativeRollbackDriver::agreementDigest(*sceneDigest, driver.control());
}

void NativeOnlinePlay::consoleCapture(bool captured) {
    auto& data = *m_data;
    if (captured && !data.consoleCaptured && data.level && data.level->boundEpoch != 0) {
        for (const auto seat : data.session->seats()) {
            if (!data.level->driver.clearPendingInput(seat)) {
                data.fail(Failure::Input);
                return;
            }
        }
    }
    data.consoleCaptured = captured;
}
void NativeOnlinePlay::consoleView(bool hideHud, const std::optional<WorldCamera>& camera) {
    if (m_data->level) {
        m_data->level->scene.setHudHidden(hideHud);
        m_data->level->scene.setViewOverride(camera);
    }
}
void NativeOnlinePlay::consoleSelect(const std::optional<SceneSelection>& selection) {
    if (m_data->level) {
        m_data->level->scene.select(selection);
    }
}
std::optional<SceneSelection> NativeOnlinePlay::consolePick(Vec2 cursor) {
    return m_data->level && !m_data->towerShop.visiting() ? m_data->level->scene.pick(cursor)
                                                          : std::nullopt;
}
std::vector<std::string> NativeOnlinePlay::takeConsoleReplies() {
    return std::exchange(m_data->consoleReplies, {});
}
u64 NativeOnlinePlay::simulatedTick() const {
    const auto next = m_data->level ? m_data->level->driver.nextTick() : 0;
    return next > 0 ? next - 1 : 0;
}
u64 NativeOnlinePlay::confirmedTick() const {
    return m_data->level ? m_data->level->driver.confirmedTick() : 0;
}
std::optional<u64> NativeOnlinePlay::repairThrough() const {
    if (!m_data->catchUp || !m_data->catchUp->candidate) {
        return std::nullopt;
    }
    return m_data->catchUp->previous() ? 0 : m_data->catchUp->candidate->driver.confirmedTick();
}
NativeRollbackDriver::Statistics NativeOnlinePlay::rollbackStatistics() const {
    return m_data->level ? m_data->level->driver.statistics() : NativeRollbackDriver::Statistics{};
}
OnlineLevelEntry::Phase NativeOnlinePlay::entryPhase() const {
    return m_data->entry.phase();
}
bool NativeOnlinePlay::entryVisible() const {
    return m_data->entry.visible() || m_data->completion.visible();
}
const OnlineCompletion& NativeOnlinePlay::completion() const {
    return m_data->completion;
}
const AfterLevelScene* NativeOnlinePlay::shopScene() const {
    return m_data->shop.isOpen() ? &m_data->shop : nullptr;
}
const AfterLevelScene* NativeOnlinePlay::towerShopScene() const {
    return m_data->towerShop.screen();
}
}
