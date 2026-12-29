#pragma once

#include <array>
#include <optional>
#include <span>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

class SettingsBuilder {
public:
    explicit SettingsBuilder(const CheckedBytesProxy& text) noexcept;

    void build(JsonShapeDecorator& shape, PackageManifest& manifest) const;

private:
    struct OpenSetting {
        PackageSetting setting;
        std::span<const SettingKey> needs;
        std::array<bool, kSettingKeyCount> given{};
    };

    PackageSetting readSetting(JsonShapeDecorator& shape, const PackageManifest& manifest,
                               usize opening) const;
    static std::optional<SettingKey> firstLacking(const OpenSetting& open,
                                                  std::optional<SettingKey> end);
    void judgeKey(SettingKey key, JsonShapeDecorator& shape, const OpenSetting& open) const;
    void takeDetail(SettingKey key, JsonShapeDecorator& shape, PackageSetting& setting) const;

    void takeName(JsonShapeDecorator& shape, const PackageManifest& manifest,
                  PackageSetting& setting) const;
    void takeScope(JsonShapeDecorator& shape, const PackageManifest& manifest, usize opening,
                   PackageSetting& setting) const;
    void takeType(JsonShapeDecorator& shape, OpenSetting& open) const;
    void takeHigh(JsonShapeDecorator& shape, PackageSetting& setting) const;
    void takeChoices(JsonShapeDecorator& shape, PackageSetting& setting) const;
    void takeInitial(JsonShapeDecorator& shape, PackageSetting& setting) const;

    std::optional<s32> readNumber(JsonShapeDecorator& shape, const PackageSetting& setting) const;
    std::optional<usize> placeOfChoice(const PackageSetting& setting, const JsonText& text) const;

    void refuseField(JsonShapeDecorator& shape, const PackageSetting& setting,
                     SettingKey key) const;
    void refuseBounds(JsonShapeDecorator& shape, const PackageSetting& setting,
                      AddonWord reason) const;
    void refuseChoices(JsonShapeDecorator& shape, const PackageSetting& setting, usize place,
                       AddonWord reason) const;

    CheckedBytesProxy m_text;
};

} // namespace gdl
