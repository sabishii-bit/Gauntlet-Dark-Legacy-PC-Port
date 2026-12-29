#include "engine/addons/package/ManifestFieldBuilder.h"

#include <string>

#include "engine/addons/package/ManifestHeadBuilder.h"
#include "engine/addons/package/NameRuleChain.h"

namespace gdl {

namespace {

std::string spelled(const VersionNumbers& version) {
    std::string text;
    for (const u16 number : version) {
        if (!text.empty()) {
            text.push_back('.');
        }
        text.append(std::to_string(number));
    }
    return text;
}

std::optional<usize> placeInTable(std::span<const std::string_view> words,
                                  const JsonTextIterator& text) {
    usize place = 0;
    for (const std::string_view word : words) {
        if (spells(text, word)) {
            return place;
        }
        ++place;
    }
    return std::nullopt;
}

std::optional<ApiModuleRow> rowOfModule(std::span<const ApiModuleRow> modules,
                                        const JsonTextIterator& text) {
    for (const ApiModuleRow& row : modules) {
        if (spells(text, row.name)) {
            return row;
        }
    }
    return std::nullopt;
}

void refuseDuplicateName(JsonShapeDecorator& shape, std::string_view list,
                         const JsonTextIterator& name) {
    shape.refuse(PackageRefusal{.code = AddonCode::ManifestDuplicateName,
                                .place = shape.place(),
                                .values = {RefusalValue::ofText(list), quotedText(name)}});
}

} // namespace

void refuseCount(JsonShapeDecorator& shape, const CountFault& fault) {
    shape.refuse(PackageRefusal{.code = AddonCode::ManifestCount,
                                .place = fault.opening,
                                .values = {RefusalValue::ofText(fault.list),
                                           RefusalValue::ofInteger(fault.found),
                                           RefusalValue::ofInteger(fault.most)}});
}

std::optional<JsonText> readName(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                 std::string_view list) {
    const std::optional<JsonText> name = shape.readString();
    if (!name.has_value()) {
        return std::nullopt;
    }
    if (!isWellFormedName(
            WrittenText(text.slice((*name).place, (*name).length), (*name).characters))) {
        shape.refuse(PackageRefusal{.code = AddonCode::ManifestName,
                                    .place = shape.place(),
                                    .values = {RefusalValue::ofText(list),
                                               RefusalValue::ofInteger(shape.elementNumber())}});
        return std::nullopt;
    }
    return name;
}

std::optional<JsonText> readNewName(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                    std::string_view list, std::vector<JsonText>& taken) {
    const std::optional<JsonText> name = readName(shape, text, list);
    if (!name.has_value()) {
        return std::nullopt;
    }
    const JsonTextIterator characters(text, *name);
    for (const JsonText& earlier : taken) {
        if (isSame(characters, JsonTextIterator(text, earlier))) {
            refuseDuplicateName(shape, list, characters);
            return std::nullopt;
        }
    }
    taken.push_back(*name);
    return name;
}

RefusalValue nameValue(const CheckedBytesProxy& text, const JsonText& name) {
    return name.length == 0 ? RefusalValue{} : quotedText(JsonTextIterator(text, name));
}

std::optional<JsonText> readText(JsonShapeDecorator& shape, const CheckedBytesProxy& text,
                                 std::string_view key, usize longest) {
    const std::optional<JsonText> read = shape.readString();
    if (!read.has_value()) {
        return std::nullopt;
    }
    const WrittenText written(text.slice((*read).place, (*read).length), (*read).characters);
    if (const std::optional<AddonWord> fault = textFault(written, longest)) {
        shape.refuse(
            PackageRefusal{.code = AddonCode::ManifestText,
                           .place = shape.place(),
                           .values = {RefusalValue::ofText(key), RefusalValue::ofWord(*fault)}});
        return std::nullopt;
    }
    return read;
}

ManifestFieldBuilder::ManifestFieldBuilder(const CheckedBytesProxy& text,
                                           const VersionNumbers& game,
                                           std::span<const std::string_view> expansions,
                                           std::span<const ApiModuleRow> modules) noexcept
    : m_text(text), m_game(game), m_expansions(expansions), m_modules(modules) {}

bool ManifestFieldBuilder::take(ManifestKey key, JsonShapeDecorator& shape,
                                PackageManifest& manifest) const {
    switch (key) {
    case ManifestKey::Title: takeTitle(shape, manifest); return true;
    case ManifestKey::Author:
        manifest.author = readField(key, PackageLimits::kLongestAuthor, shape);
        return true;
    case ManifestKey::Summary:
        manifest.summary = readField(key, PackageLimits::kLongestSummary, shape);
        return true;
    case ManifestKey::License:
        manifest.license = readField(key, PackageLimits::kLongestLicense, shape);
        return true;
    case ManifestKey::Game: takeGame(shape, manifest); return true;
    case ManifestKey::Expansions: takeExpansions(shape, manifest); return true;
    case ManifestKey::Uses: takeModules(shape, manifest); return true;
    default: return false;
    }
}

std::optional<JsonText> ManifestFieldBuilder::readField(ManifestKey key, usize longest,
                                                        JsonShapeDecorator& shape) const {
    return readText(shape, m_text, ManifestKeyFlyweight::spelling(key), longest);
}

void ManifestFieldBuilder::takeTitle(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (const std::optional<JsonText> title =
            readField(ManifestKey::Title, PackageLimits::kLongestTitle, shape)) {
        manifest.title = *title;
    }
}

void ManifestFieldBuilder::takeGame(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (!shape.beginRecord(ManifestKeyFlyweight::gameRecord())) {
        return;
    }
    while (shape.nextMember().has_value()) {
        const std::optional<PlacedVersion> lowest = readVersion(shape, kLowestGameKey);
        if (!lowest.has_value()) {
            return;
        }
        if (m_game < (*lowest).numbers) {
            shape.refuse(PackageRefusal{.code = AddonCode::GameTooOld,
                                        .place = (*lowest).place,
                                        .values = {RefusalValue::ofText(spelled((*lowest).numbers)),
                                                   RefusalValue::ofText(spelled(m_game))}});
            return;
        }
        manifest.lowestGame = (*lowest).numbers;
    }
}

void ManifestFieldBuilder::takeExpansions(JsonShapeDecorator& shape,
                                          PackageManifest& manifest) const {
    if (!shape.beginSet()) {
        return;
    }
    const usize set = shape.depth();
    while (shape.nextElement()) {
        takeExpansion(shape, manifest);
        shape.passOver(set);
    }
}

void ManifestFieldBuilder::takeExpansion(JsonShapeDecorator& shape,
                                         PackageManifest& manifest) const {
    const std::optional<JsonText> word = shape.readString();
    if (!word.has_value()) {
        return;
    }
    const std::optional<usize> place = placeInTable(m_expansions, JsonTextIterator(m_text, *word));
    if (!place.has_value()) {
        shape.refuse(PackageRefusal{.code = AddonCode::ManifestExpansion, .place = shape.place()});
        return;
    }
    if (shape.takeInOrder()) {
        manifest.expansions.at(*place) = true;
    }
}

void ManifestFieldBuilder::takeModules(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    if (!shape.beginSet()) {
        return;
    }
    const usize set = shape.depth();
    CountFault count{.list = ManifestKeyFlyweight::spelling(ManifestKey::Uses),
                     .opening = shape.place(),
                     .most = manifest.modules.size()};
    while (shape.nextElement()) {
        ++count.found;
        if (count.found > count.most) {
            refuseCount(shape, count);
            return;
        }
        takeModule(shape, manifest);
        shape.passOver(set);
    }
}

void ManifestFieldBuilder::takeModule(JsonShapeDecorator& shape, PackageManifest& manifest) const {
    const std::optional<JsonText> name = shape.readString();
    if (!name.has_value() || !offersModule(*name, shape, manifest.api) || !shape.takeInOrder()) {
        return;
    }
    manifest.modules.at(manifest.moduleCount) = *name;
    ++manifest.moduleCount;
}

bool ManifestFieldBuilder::offersModule(const JsonText& name, JsonShapeDecorator& shape,
                                        u16 api) const {
    const JsonTextIterator characters(m_text, name);
    const std::optional<ApiModuleRow> row = rowOfModule(m_modules, characters);
    if (row.has_value() && (*row).firstLevel <= api) {
        return true;
    }
    shape.refuse(PackageRefusal{
        .code = AddonCode::ManifestModule,
        .place = shape.place(),
        .values = {quotedText(characters),
                   row.has_value() ? RefusalValue::ofInteger((*row).firstLevel) : RefusalValue{}}});
    return false;
}

} // namespace gdl
