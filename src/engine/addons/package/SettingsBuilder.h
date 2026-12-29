#pragma once

#include <array>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/JsonTextIterator.h"
#include "engine/addons/package/ManifestKeyFlyweight.h"
#include "engine/addons/package/PackageManifest.h"
#include "engine/core/Types.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl {

struct SettingTypeRow {
    std::string_view word;
    SettingType type = SettingType::Boolean;
    u16 firstLevel = 0;
    std::span<const SettingKey> needs;
};

struct SettingScopeRow {
    std::string_view word;
    SettingScope scope = SettingScope::Room;
    u16 firstLevel = 0;
};

class SettingsBuilder {
public:
    explicit SettingsBuilder(const CheckedBytesProxy& text) noexcept;

    static std::span<const SettingTypeRow> types() noexcept;
    static std::span<const SettingScopeRow> scopes() noexcept;

    static std::string_view wordOf(SettingScope scope);
    static std::string_view wordOf(SettingType type);

    void build(JsonShapeDecorator& shape, PackageManifest& manifest) const;

private:
    struct EarlierSettings {
        usize opening = 0;
        usize ofTheRoom = 0;
        std::vector<JsonText> names;
    };

    struct OpenSetting {
        PackageSetting setting;
        std::span<const SettingKey> needs;
        std::array<bool, kSettingKeyCount> given{};
        std::array<bool, kSettingKeyCount> sound{};
    };

    void takeSetting(JsonShapeDecorator& shape, EarlierSettings& earlier,
                     PackageManifest& manifest) const;
    void refuseLacking(JsonShapeDecorator& shape, OpenSetting& open, SettingKey end,
                       usize depth) const;
    void takeMember(SettingKey key, JsonShapeDecorator& shape, EarlierSettings& earlier,
                    OpenSetting& open) const;

    void takeName(JsonShapeDecorator& shape, EarlierSettings& earlier,
                  PackageSetting& setting) const;
    void takeScope(JsonShapeDecorator& shape, EarlierSettings& earlier,
                   PackageSetting& setting) const;
    void takeType(JsonShapeDecorator& shape, OpenSetting& open) const;
    void takeHigh(JsonShapeDecorator& shape, OpenSetting& open) const;
    void takeChoices(JsonShapeDecorator& shape, PackageSetting& setting) const;
    void takeChoice(JsonShapeDecorator& shape, PackageSetting& setting) const;
    void takeInitial(JsonShapeDecorator& shape, OpenSetting& open) const;
    void takeInitialNumber(JsonShapeDecorator& shape, OpenSetting& open) const;
    void takeInitialChoice(JsonShapeDecorator& shape, OpenSetting& open) const;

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
