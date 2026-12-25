#include "game/rollback/StageOpeningJsonAdapter.h"

#include <array>
#include <bit>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <vector>

#include <nlohmann/json.hpp>

#include "engine/core/Types.h"

#include "game/characters/CharacterProfile.h"
#include "game/online/NativeOnlinePlay.h"

namespace gdl::test {
using namespace game;

namespace {
using Json = nlohmann::json;

void check(bool condition) {
    if (!condition) {
        throw std::runtime_error("Invalid stage opening");
    }
}

constexpr std::string_view kHex = "0123456789abcdef";

std::string encodeProfile(const CharacterSave& save) {
    auto profile = CharacterProfile::capture(save);
    check(profile.has_value());
    profile->progress.gold = save.progress().gold;
    const auto packet = CharacterProfilePacket::encode(*profile);
    check(packet.has_value());
    std::string hex;
    for (const u8 byte : *packet) {
        hex += kHex[byte >> 4];
        hex += kHex[byte & 15];
    }
    return hex;
}

CharacterSave decodeProfile(std::string_view hex) {
    check(hex.size() >= 2 * CharacterProfilePacket::kMinBytes &&
          hex.size() <= 2 * CharacterProfilePacket::kMaxBytes && hex.size() % 2 == 0);
    std::vector<u8> packet;
    for (usize i = 0; i < hex.size(); i += 2) {
        const auto high = kHex.find(hex[i]);
        const auto low = kHex.find(hex[i + 1]);
        check(high != std::string_view::npos && low != std::string_view::npos);
        packet.push_back(static_cast<u8>(high * 16 + low));
    }
    const auto profile = CharacterProfilePacket::decode(packet);
    check(profile.has_value());
    return profile->gameplayCopy();
}

f32 floating(const Json& node) {
    const auto value = std::bit_cast<f32>(node.get<u32>());
    check(std::isfinite(value));
    return value;
}

Json vectorBits(const Vec3& v) {
    return Json::array({std::bit_cast<u32>(v.x), std::bit_cast<u32>(v.y), std::bit_cast<u32>(v.z)});
}

Vec3 vectorOf(const Json& v) {
    check(v.is_array() && v.size() == 3);
    return {floating(v.at(0)), floating(v.at(1)), floating(v.at(2))};
}

Json memberJson(const PartyMember& member) {
    const auto& [seat, save, slot, fallen, turbo, heard, results] = member;
    Json checkpoint;
    if (results) {
        const auto& [gold, experience, kills] = *results;
        checkpoint = Json::array({gold, experience, kills});
    }
    return {{"seat", seat},
            {"profile", encodeProfile(save)},
            {"slot", slot ? Json(*slot) : Json(nullptr)},
            {"fallen", fallen},
            {"turbo", std::bit_cast<u32>(turbo)},
            {"heard", heard},
            {"checkpoint", checkpoint}};
}

PartyMember memberOf(const Json& data) {
    PartyMember member;
    member.player = data.at("seat").get<s32>();
    member.save = decodeProfile(data.at("profile").get<std::string>());
    if (!data.at("slot").is_null()) {
        member.slot = data.at("slot").get<usize>();
    }
    member.fallen = data.at("fallen").get<bool>();
    member.turbo = floating(data.at("turbo"));
    member.helpHeard = data.at("heard").get<std::vector<s32>>();
    if (const auto& cp = data.at("checkpoint"); !cp.is_null()) {
        member.resultsCheckpoint =
            LevelResults::Checkpoint{cp.at(0).get<s32>(), cp.at(1).get<s32>(), cp.at(2).get<s32>()};
    }
    return member;
}

Json optionsJson(const PlayOptions& options) {
    const auto& [position, yaw, welcome, items, world, arriving, beaten, scroll, count, cheats,
                 arrivalCamera] = options;
    // Authored arrival cameras are local to campaign play, outside stock stage openings.
    check(!arrivalCamera);
    Json dropped = Json::array();
    for (const auto& [name, location] : items) {
        dropped.push_back({{"name", name}, {"position", vectorBits(location)}});
    }
    Json seats = Json::array();
    for (const auto& [god, noTarget, noclip] : cheats) {
        seats.push_back(Json::array({god, noTarget, noclip}));
    }
    return {{"position", position ? vectorBits(*position) : Json(nullptr)},
            {"yaw", yaw ? Json(std::bit_cast<u32>(*yaw)) : Json(nullptr)},
            {"welcome", welcome ? Json(*welcome) : Json(nullptr)},
            {"items", dropped},
            {"world", world},
            {"arriving", arriving},
            {"beaten", beaten ? Json::array({beaten->realm, beaten->level}) : Json(nullptr)},
            {"scroll", scroll},
            {"count", count ? Json(*count) : Json(nullptr)},
            {"cheats", seats}};
}

PlayOptions optionsOf(const Json& data) {
    PlayOptions options;
    if (!data.at("position").is_null()) {
        options.position = vectorOf(data.at("position"));
    }
    if (!data.at("yaw").is_null()) {
        options.yaw = floating(data.at("yaw"));
    }
    if (!data.at("welcome").is_null()) {
        options.welcome = data.at("welcome").get<bool>();
    }
    for (const auto& item : data.at("items")) {
        options.items.push_back(
            {item.at("name").get<std::string>(), vectorOf(item.at("position"))});
    }
    options.arrivalWorld = data.at("world").get<u32>();
    options.arriving = data.at("arriving").get<bool>();
    if (const auto& prior = data.at("beaten"); !prior.is_null()) {
        options.beaten = LevelBeaten{prior.at(0).get<s32>(), prior.at(1).get<s32>()};
    }
    options.gatewayScroll = data.at("scroll").get<bool>();
    if (!data.at("count").is_null()) {
        options.partyCount = data.at("count").get<s32>();
    }
    const auto& seats = data.at("cheats");
    check(seats.size() == options.consoleCheats.size());
    for (usize i = 0; i < seats.size(); ++i) {
        const auto& seat = seats.at(i);
        options.consoleCheats[i] = {seat.at(0).get<bool>(), seat.at(1).get<bool>(),
                                    seat.at(2).get<bool>()};
    }
    return options;
}
}

std::string StageOpeningJsonAdapter::encode(const LevelCatalog& catalog, const Opening& opening) {
    const auto id = NativeOnlinePlay::sceneId(catalog, opening.stage);
    check(id && !opening.members.empty() && opening.members.size() <= PlayOptions::kSeats);
    Json members = Json::array();
    for (const auto& member : opening.members) {
        members.push_back(memberJson(member));
    }
    return Json{{"schema", 1},
                {"scene", *id},
                {"members", members},
                {"options", optionsJson(opening.options)},
                {"stop_time", std::bit_cast<u32>(opening.stopTimeTotal)}}
        .dump();
}

StageOpeningJsonAdapter::Opening StageOpeningJsonAdapter::decode(const LevelCatalog& catalog,
                                                                 std::string_view bytes) {
    const auto data = Json::parse(bytes);
    check(data.at("schema") == 1);
    const auto stage = NativeOnlinePlay::levelOf(catalog, data.at("scene").get<u32>());
    check(stage.has_value());
    Opening opening;
    opening.stage = *stage;
    const auto& members = data.at("members");
    check(members.is_array() && !members.empty() && members.size() <= PlayOptions::kSeats);
    std::array<bool, PlayOptions::kSeats> used{};
    for (const auto& node : members) {
        const auto& member = opening.members.emplace_back(memberOf(node));
        const auto seat = static_cast<usize>(member.player);
        check(seat < used.size() && !used[seat]);
        used[seat] = true;
    }
    opening.options = optionsOf(data.at("options"));
    opening.stopTimeTotal = floating(data.at("stop_time"));
    check(Json::parse(encode(catalog, opening)) == data);
    return opening;
}
}
