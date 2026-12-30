#include "game/addons/play/PaletteWarmCommand.h"

#include <string>

namespace gdl::game {

PaletteWarmCommand::PaletteWarmCommand(const AddonPlaySet& set, std::string_view stage,
                                       PaletteWarmStrategy& strategy) noexcept
    : m_set(set), m_stage(stage), m_strategy(strategy) {}

WarmedPalette PaletteWarmCommand::execute(std::span<const StagePaletteRow> rows) const {
    WarmedPalette palette;
    std::vector<StagePaletteRow> named;
    for (const StagePaletteRow& row : rows) {
        if (m_strategy.names(entryOf(row), manifestOf(row))) {
            named.push_back(row);
        } else {
            drop(row, AddonCode::OpenName, palette);
        }
    }
    for (const StagePaletteRow& row : named) {
        switch (m_strategy.warm(entryOf(row), manifestOf(row))) {
        case WarmAnswer::Ready: break;
        case WarmAnswer::NoName: drop(row, AddonCode::OpenName, palette); break;
        case WarmAnswer::LoadFailed: drop(row, AddonCode::OpenLoad, palette); break;
        }
    }
    return palette;
}

const PackageManifest& PaletteWarmCommand::manifestOf(const StagePaletteRow& row) const {
    return m_set.addons.at(row.addon)->package->manifest;
}

const PaletteEntry& PaletteWarmCommand::entryOf(const StagePaletteRow& row) const {
    return manifestOf(row).palette.at(row.paletteEntry);
}

void PaletteWarmCommand::drop(const StagePaletteRow& row, AddonCode code,
                              WarmedPalette& palette) const {
    palette.dropped.push_back(row);
    palette.findings.push_back(
        PlayFinding{.addon = m_set.addons.at(row.addon)->id,
                    .code = code,
                    .subject = manifestOf(row).bytes.characters(entryOf(row).name),
                    .level = std::string(m_stage)});
}

} // namespace gdl::game
