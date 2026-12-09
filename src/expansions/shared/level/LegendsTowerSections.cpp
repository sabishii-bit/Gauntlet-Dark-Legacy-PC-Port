#include "expansions/shared/level/LegendsTowerSections.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace gdl::game {
namespace {

/** How far beyond the party the wizard stands, the first that has floor in clear sight of the
 * party: the base tower's marks stand theirs seven to twenty-three units past the entrance each
 * answers, most near fourteen. */
constexpr std::array<f32, 4> kWizardAhead{14, 10, 6, 3};
/** How far behind the party a view without an eye of its own looks from, the first with clear
 * sight of the party and the wizard: the base tower's promotion cameras stand thirty-three to
 * forty-five units back. */
constexpr std::array<f32, 4> kEyeBack{36, 28, 20, 14};
/** How high that view stands for each unit back: the base tower's stand about half as high as
 * they stand back. */
constexpr f32 kEyeRise = 0.5f;
/** The height of a standing figure's chest, where sight of it is judged and the view aims. */
constexpr f32 kChest = 3;
/** How far above and below a point the floor under the wizard is looked for. */
constexpr f32 kFloorAbove = 6;
constexpr f32 kFloorBelow = 12;
/** Nearer its eye than this an entrance gives no direction: the way it faces does. */
constexpr f32 kLeastSpan = 1;

Vec3 flat(Vec3 value) {
    value.y = 0;
    return value;
}

/** The way out along the section from behind its entrance: from its own eye, else from the
 * tower's middle, where its wings radiate from. */
Vec3 outwardOf(const LegendsTowerSection& section) {
    const Vec3 away = flat(section.entrance.position - section.eye.value_or(Vec3{0}));
    if (glm::dot(away, away) < kLeastSpan * kLeastSpan) {
        return {std::sin(section.entrance.facingRadians), 0,
                std::cos(section.entrance.facingRadians)};
    }
    return glm::normalize(away);
}

} // namespace

std::vector<LegendsTowerSection>
legendsN64TowerSections(std::span<const formats::LegendsMapStart> starts,
                        std::span<const Vec3> wings) {
    std::vector<LegendsTowerSection> sections;
    if (starts.empty()) {
        return sections;
    }
    sections.reserve(wings.size() + 1);
    sections.push_back({starts.front(), std::nullopt});
    for (const Vec3& wing : wings) {
        formats::LegendsMapStart entrance;
        entrance.position = wing;
        entrance.facingRadians = std::atan2(wing.x, wing.z);
        sections.push_back({entrance, std::nullopt});
    }
    return sections;
}

std::vector<LegendsTowerSection>
legendsDreamcastTowerSections(std::span<const formats::LegendsMapStart> starts,
                              std::span<const WorldLocator> cameras) {
    std::vector<LegendsTowerSection> sections;
    auto start = starts.begin();
    for (const WorldLocator& camera : cameras) {
        if (start == starts.end()) {
            break;
        }
        if (camera.kind == LocatorKind::CameraStart) {
            sections.push_back({*start++, camera.position});
        }
    }
    return sections;
}

std::optional<ImportedPromotionStage>
legendsPromotionStage(std::span<const LegendsTowerSection> sections, const Vec3& party,
                      const WorldCollision& collision) {
    if (sections.empty()) {
        return std::nullopt;
    }
    const auto& section = *std::ranges::min_element(sections, {}, [&](const auto& candidate) {
        const Vec3 apart = flat(candidate.entrance.position - party);
        return glm::dot(apart, apart);
    });
    const Vec3 outward = outwardOf(section);
    const Vec3 chest{0, kChest, 0};
    const auto clear = [&](const Vec3& from, const Vec3& to) {
        return !collision.pickSurface(from, to).has_value();
    };

    // Without floor in sight the wizard stands close by the party, at its height.
    Vec3 wizard = party + outward * kWizardAhead.back();
    for (const f32 ahead : kWizardAhead) {
        const Vec3 over = party + outward * ahead;
        if (const auto floor = collision.floorAt(over, kFloorAbove, kFloorBelow)) {
            const Vec3 stood{over.x, floor->y, over.z};
            if (clear(party + chest, stood + chest)) {
                wizard = stood;
                break;
            }
        }
    }

    const auto behind = [&](f32 back) {
        return party - outward * back + Vec3{0, back * kEyeRise, 0};
    };
    Vec3 eye = section.eye.value_or(behind(kEyeBack.back()));
    if (!section.eye) {
        for (const f32 back : kEyeBack) {
            const Vec3 candidate = behind(back);
            if (clear(candidate, party + chest) && clear(candidate, wizard + chest)) {
                eye = candidate;
                break;
            }
        }
    }

    ImportedPromotionStage stage;
    stage.apparition = wizard;
    // The wizard turns back to the party it came out before.
    stage.yaw = std::atan2(-outward.x, -outward.z);
    const Vec3 aim = (party + wizard) * 0.5f + chest - eye;
    stage.view.position = eye;
    stage.view.yaw = std::atan2(aim.x, aim.z);
    stage.view.pitch = std::atan2(-aim.y, std::hypot(aim.x, aim.z));
    return stage;
}

} // namespace gdl::game
