#pragma once

#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct CountFault {
    std::string_view list;
    usize opening = 0;
    usize found = 0;
    usize most = 0;
};

void refuseCount(JsonShapeDecorator& shape, const CountFault& fault);
std::optional<JsonText> readName(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                 std::string_view list);
std::optional<JsonText> readNewName(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                    std::string_view list, std::vector<JsonText>& taken);
RefusalValue nameValue(const CheckedBytesProxy& text, const JsonText& name);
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
    void takeExpansion(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeModules(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    void takeModule(JsonShapeDecorator& shape, PackageManifest& manifest) const;
    bool offersModule(const JsonText& name, JsonShapeDecorator& shape, u16 api) const;

    CheckedBytesProxy m_text;
    VersionNumbers m_game;
    std::span<const std::string_view> m_expansions;
    std::span<const ApiModuleRow> m_modules;
};

} // namespace gdl
