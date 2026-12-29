#pragma once

#include <optional>
#include <span>
#include <string_view>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

void refuseCount(JsonShapeDecorator& shape, ManifestKey list, usize opening, usize most);
void refuseDuplicateName(JsonShapeDecorator& shape, std::string_view list,
                         const JsonTextIterator& name);
std::optional<JsonText> readName(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                 std::string_view list, usize entry);
std::optional<JsonText> readText(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                 std::string_view key, usize longest);

class ManifestFieldBuilder {
public:
    ManifestFieldBuilder(const CheckedBytesProxy& text, const VersionNumbers& game,
                         std::span<const std::string_view> expansions,
                         std::span<const ApiModuleRow> modules) noexcept;

    bool take(ManifestKey key, JsonShapeDecorator& shape, PackageManifest& manifest) const;

private:
    std::optional<JsonText> readField(ManifestKey key, usize longest,
                                      JsonShapeDecorator& shape) const;
    void takeTitle(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeGame(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeExpansions(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeModules(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    bool offersModule(const JsonText& name, JsonShapeDecorator& shape, u16 api) const;

    CheckedBytesProxy m_text;
    VersionNumbers m_game;
    std::span<const std::string_view> m_expansions;
    std::span<const ApiModuleRow> m_modules;
};

} // namespace gdl
