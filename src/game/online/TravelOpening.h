#pragma once

#include <optional>
#include <span>
#include <vector>

#include "engine/core/Types.h"

#include "game/netplay/MatchSession.h"
#include "game/online/StageOpeningBuilder.h"

namespace gdl::game {

class TravelOpening {
public:
    static constexpr usize kMaxBytes = 960;
    static std::optional<std::vector<u8>> encode(u64 epoch, u32 scene,
                                                 std::span<const PartyMember> continuing,
                                                 const PlayOptions& options, f32 stopTimeTotal,
                                                 const ExpansionStages::Arrival& arrival = {});

    static std::optional<StageOpeningBuilder::Opening> decode(std::span<const u8> bytes,
                                                              const MatchContext& context,
                                                              u8 joiningPeer, const LevelRef& level,
                                                              const MatchParty& profiles);

    static bool appendArrivals(std::vector<PartyMember>& members, const MatchParty& profiles);
    static std::optional<std::vector<u8>> record(const MatchContext& context,
                                                 const StageOpeningBuilder::Opening& opening);
    static std::optional<StageOpeningBuilder::Opening>
    replay(std::span<const u8> bytes, const MatchContext& context, const LevelRef& level);
};

}
