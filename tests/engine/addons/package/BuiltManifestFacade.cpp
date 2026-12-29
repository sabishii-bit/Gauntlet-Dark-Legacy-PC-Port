#include "engine/addons/package/BuiltManifestFacade.h"

#include <utility>

#include "engine/addons/package/JsonShapeDecorator.h"
#include "engine/addons/package/ManifestFieldBuilder.h"
#include "engine/addons/package/ManifestHeadBuilder.h"
#include "engine/addons/package/PackageHeaderBuilder.h"
#include "engine/addons/package/PackagePartTable.h"
#include "engine/addons/package/PaletteBuilder.h"
#include "engine/addons/package/PartIndexBuilder.h"
#include "engine/addons/package/SettingsBuilder.h"
#include "engine/io/checked/CheckedBytesProxy.h"

namespace gdl::test {

namespace {

constexpr std::array kEntryRows{JsonKeyRow{.key = "kind", .required = true},
                                JsonKeyRow{.key = "name", .required = true},
                                JsonKeyRow{.key = "list", .required = true}};
constexpr JsonRecordShape kEntry{.rows = kEntryRows, .record = AddonWord::Provides};

void passEntries(JsonShapeDecorator& shape) {
    shape.beginList();
    while (shape.nextElement()) {
        shape.beginRecord(kEntry);
        while (shape.nextMember().has_value()) {
            shape.readString();
        }
    }
}

ManifestReading readingOf(const CheckedBytesProxy& text, const ManifestTables& tables) {
    ManifestReading reading;
    JsonShapeDecorator shape = JsonShapeDecorator::overPackageText(text);
    const ManifestFieldBuilder fields(text, tables.game, tables.expansions, tables.modules);
    const PaletteBuilder palette(text, tables.paletteKinds, tables.expansions);
    const SettingsBuilder settings(text);
    ManifestHeadBuilder(text, tables.headerFormat, tables.levels).build(shape, reading.manifest);
    while (const std::optional<usize> member = shape.nextMember()) {
        const ManifestKey key = ManifestKeyFlyweight::keyOfRow(*member);
        if (fields.take(key, shape, reading.manifest)) {
            continue;
        }
        if (key == ManifestKey::Palette) {
            palette.build(shape, reading.manifest);
            continue;
        }
        if (key == ManifestKey::Settings) {
            settings.build(shape, reading.manifest);
            continue;
        }
        reading.unread.push_back(key);
        if (key != ManifestKey::Provides) {
            return reading;
        }
        passEntries(shape);
    }
    shape.endDocument();
    reading.refusal = shape.refusal();
    return reading;
}

} // namespace

std::string ManifestReading::characters(const std::optional<JsonText>& text) const {
    return text.has_value() ? manifest.bytes.characters(*text) : "absent";
}

ManifestReading BuiltManifestFacade::read(std::string_view manifest, const ManifestTables& tables) {
    std::vector<u8> bytes(manifest.begin(), manifest.end());
    ManifestReading reading = readingOf(CheckedBytesProxy(bytes), tables);
    reading.manifest.bytes = ManifestBytes(std::move(bytes));
    return reading;
}

std::optional<PackageRefusal> BuiltManifestFacade::refusalOf(std::span<const u8> package,
                                                             const ManifestTables& tables) {
    const CheckedBytesProxy window(package);
    PackageHeader header;
    PackagePartTable table;
    std::optional<PackageRefusal> refusal =
        PackageHeaderBuilder(package.size(), package.size()).build(window, header);
    if (!refusal.has_value()) {
        refusal = PartIndexBuilder(package.size(), header).build(window, table);
    }
    if (refusal.has_value()) {
        return refusal;
    }
    const PackagePart& manifest = table.parts.front();
    return readingOf(window.slice(manifest.place, manifest.bytes), tables).refusal;
}

} // namespace gdl::test
