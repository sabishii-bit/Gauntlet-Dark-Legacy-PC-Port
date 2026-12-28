#include <array>
#include <filesystem>
#include <format>
#include <memory>
#include <string>
#include <utility>

#include "engine/core/Types.h"

#include "game/enemies/Enemies.h"
#include "game/enemies/EnemyKinds.h"

namespace gdl::game {

bool Enemies::warmKind(s32 kind) {
    return cachedStock(kind) != nullptr;
}

bool Enemies::loadKind(s32 kind) {
    if (stockOf(kind) != nullptr) {
        return true;
    }
    Stock* const stock = cachedStock(kind);
    if (stock == nullptr) {
        return false;
    }
    stock->textures.restoreClock({});
    m_simulation.stocks.push_back(stock);
    return true;
}

Enemies::Stock* Enemies::cachedStock(s32 kind) {
    if (m_device == nullptr || kind < 0 || kind >= kEnemyKindCount) {
        return nullptr;
    }
    for (const auto& cached : m_stockCache) {
        if (cached->kind == kind) {
            return cached.get();
        }
    }
    const EnemyKind& info = enemyKind(kind);
    auto stock = std::make_unique<Stock>();
    stock->kind = kind;
    const std::filesystem::path directory = m_root / "MONSTERS" / std::string(info.name);
    bool loaded = false;
    if (m_archiveLoader) {
        auto imported = m_archiveLoader(kind);
        if (!imported) {
            return nullptr;
        }
        stock->archive = std::move(*imported);
        loaded = stock->archive.loaded();
    } else {
        const bool bodiless = kind == kItKind && !std::filesystem::exists(directory);
        loaded = !bodiless && stock->archive.load(directory);
    }
    if (!loaded) {
        if (m_archiveLoader) {
            return nullptr;
        }
        if (kind != kItKind) {
            return nullptr;
        }
        stock->unseen.name = info.prefix;
        TreeSequenceInfo stance;
        stance.name = "READY";
        stance.frames = 1;
        stance.frameRate = 30;
        stance.repeats = true;
        stock->unseen.sequences.push_back(stance);
        stock->trees.fill(&stock->unseen);
        return m_stockCache.emplace_back(std::move(stock)).get();
    }
    stock->textures.bind(stock->archive.trees.textureAnimations(), stock->archive.textures,
                         *m_device);
    for (s32 tier = 1; tier <= 3; ++tier) {
        const auto tree = stock->archive.trees.find(std::format("{}{}", info.prefix, tier));
        if (!tree.has_value()) {
            continue;
        }
        const TreeInfo& treeInfo = stock->archive.trees.tree(*tree);
        if (stock->bodies[static_cast<usize>(tier - 1)].bind(treeInfo, stock->archive.models,
                                                             stock->archive.textures, *m_device)) {
            stock->trees[static_cast<usize>(tier - 1)] = &treeInfo;
        }
    }
    const std::array<const char*, 3> suffixes{"A", "B", "S"};
    for (usize v = 0; v < suffixes.size(); ++v) {
        const auto tree = stock->archive.trees.find(std::format("{}{}", info.prefix, suffixes[v]));
        if (!tree.has_value()) {
            continue;
        }
        const TreeInfo& treeInfo = stock->archive.trees.tree(*tree);
        if (stock->variantBodies[v].bind(treeInfo, stock->archive.models, stock->archive.textures,
                                         *m_device)) {
            stock->variantTrees[v] = &treeInfo;
        }
    }
    if (const auto arrow = stock->archive.trees.find(std::format("{}_ARROW", info.prefix));
        arrow.has_value()) {
        stock->arrow.bind(stock->archive.trees.tree(*arrow), stock->archive.models,
                          stock->archive.textures, *m_device);
    }
    if (const auto bomb = stock->archive.trees.find(std::format("{}_BOMB", info.prefix));
        bomb.has_value()) {
        stock->bomb.bind(stock->archive.trees.tree(*bomb), stock->archive.models,
                         stock->archive.textures, *m_device);
    }
    if (const auto ball = stock->archive.trees.find(std::format("{}_FBALL", info.prefix));
        ball.has_value()) {
        stock->fireball.bind(stock->archive.trees.tree(*ball), stock->archive.models,
                             stock->archive.textures, *m_device);
    }
    if (!hasEnemyTrait(kind, enemy_trait::kNoShadow)) {
        for (usize i = 0; i < stock->shadows.size(); ++i) {
            stock->shadows[i].bind(*m_device, stock->archive, std::format("SHADOW{}L1", i + 1));
        }
    }
    if (kind == kDeathKind) {
        for (usize i = 0; i < stock->deathStatues.size(); ++i) {
            if (const auto tree = stock->archive.trees.find(std::format("DEATHSTATUE{}", i + 1))) {
                stock->deathStatueTrees[i] = &stock->archive.trees.tree(*tree);
                stock->deathStatues[i].bind(stock->archive.trees.tree(*tree), stock->archive.models,
                                            stock->archive.textures, *m_device);
            }
        }
    }
    return m_stockCache.emplace_back(std::move(stock)).get();
}

} // namespace gdl::game
