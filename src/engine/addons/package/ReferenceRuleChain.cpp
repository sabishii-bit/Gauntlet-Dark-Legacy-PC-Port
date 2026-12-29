#include "engine/addons/package/ReferenceRuleChain.h"

#include "engine/addons/package/PackageLimits.h"

namespace gdl {

namespace {

struct ScannedPart {
    usize end = 0;
    bool sound = false;
};

bool isLowerCaseOrDigit(u8 character) {
    return (character >= 'a' && character <= 'z') || (character >= '0' && character <= '9');
}

bool mayStandInASegment(u8 character) {
    return isLowerCaseOrDigit(character) || character == '-' || character == '_';
}

bool mayStandInAnObject(u8 character) {
    return (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') ||
           character == '_';
}

ScannedPart scanSource(const CheckedBytesProxy& written, std::string_view source) {
    usize at = 0;
    for (const char expected : source) {
        if (at == written.size() || written.u8At(at) != static_cast<u8>(expected)) {
            return ScannedPart{.end = at};
        }
        ++at;
    }
    return ScannedPart{.end = at, .sound = at < written.size() && written.u8At(at) == ':'};
}

ScannedPart scanKnownSource(const CheckedBytesProxy& written,
                            std::span<const std::string_view> expansions) {
    ScannedPart farthest = scanSource(written, kBaseSource);
    for (const std::string_view expansion : expansions) {
        const ScannedPart scanned = scanSource(written, expansion);
        if (!farthest.sound && (scanned.sound || scanned.end > farthest.end)) {
            farthest = scanned;
        }
    }
    return farthest;
}

ScannedPart scanScope(const CheckedBytesProxy& written, usize begin) {
    usize segments = 1;
    bool segmentBegins = true;
    for (usize at = begin; at < written.size(); ++at) {
        const u8 character = written.u8At(at);
        if (character == '#') {
            return ScannedPart{.end = at, .sound = !segmentBegins};
        }
        const bool separates =
            character == '/' && !segmentBegins && segments < PackageLimits::kMostScopeSegments;
        const bool continues =
            segmentBegins ? isLowerCaseOrDigit(character) : mayStandInASegment(character);
        if (at - begin == PackageLimits::kLongestReferenceScope || (!separates && !continues)) {
            return ScannedPart{.end = at};
        }
        segments += separates ? 1 : 0;
        segmentBegins = separates;
    }
    return ScannedPart{.end = written.size()};
}

ScannedPart scanObject(const CheckedBytesProxy& written, usize begin, usize longest) {
    for (usize at = begin; at < written.size(); ++at) {
        if (at - begin == longest || !mayStandInAnObject(written.u8At(at))) {
            return ScannedPart{.end = at};
        }
    }
    return ScannedPart{.end = written.size(), .sound = written.size() > begin};
}

JsonText partOf(const JsonText& text, usize begin, usize end) {
    return JsonText{.place = text.place + static_cast<u32>(begin),
                    .length = static_cast<u32>(end - begin),
                    .characters = static_cast<u16>(end - begin)};
}

bool isOneOf(std::span<const std::string_view> words, const JsonTextIterator& source) {
    bool found = false;
    for (const std::string_view word : words) {
        found = found || spells(source, word);
    }
    return found;
}

bool isDeclared(const ReferenceSources& sources, const JsonTextIterator& source) {
    bool declared = spells(source, kBaseSource);
    usize place = 0;
    for (const std::string_view expansion : sources.expansions) {
        declared = declared || (sources.declared.at(place) && spells(source, expansion));
        ++place;
    }
    return declared;
}

std::optional<ReferenceFault> scopeFault(const CheckedBytesProxy& document,
                                         const PaletteReference& reference,
                                         std::span<const PaletteScopeRow> allowed) {
    const JsonTextIterator source(document, reference.source);
    const JsonTextIterator scope(document, reference.scope);
    usize at = 0;
    for (const PaletteScopeRow& row : allowed) {
        if (!spells(source, row.source)) {
            continue;
        }
        if (spells(scope, row.scope)) {
            return std::nullopt;
        }
        at = usize{reference.source.length} + 1;
    }
    return ReferenceFault{.rule = ReferenceRule::Source, .at = at};
}

} // namespace

LevelKeyRuling judgeLevelKey(const CheckedBytesProxy& document, const JsonText& text,
                             std::span<const std::string_view> allowed,
                             const ReferenceSources& sources) {
    const CheckedBytesProxy written = document.slice(text.place, text.length);
    LevelKeyRuling ruling;
    const ScannedPart source = scanKnownSource(written, sources.expansions);
    const ScannedPart level =
        source.sound ? scanObject(written, source.end + 1, PackageLimits::kLongestLevelName)
                     : source;
    if (!level.sound) {
        ruling.fault = ReferenceFault{.rule = ReferenceRule::Spelling, .at = level.end};
        return ruling;
    }
    ruling.key = LevelKey{.source = partOf(text, 0, source.end),
                          .level = partOf(text, source.end + 1, level.end)};
    const JsonTextIterator named(document, ruling.key.source);
    if (!isOneOf(allowed, named)) {
        ruling.fault = ReferenceFault{.rule = ReferenceRule::Source};
    } else if (!isDeclared(sources, named)) {
        ruling.fault = ReferenceFault{.rule = ReferenceRule::Expansion};
    }
    return ruling;
}

PaletteReferenceRuling judgePaletteReference(const CheckedBytesProxy& document,
                                             const JsonText& text,
                                             std::span<const PaletteScopeRow> allowed,
                                             const ReferenceSources& sources) {
    const CheckedBytesProxy written = document.slice(text.place, text.length);
    PaletteReferenceRuling ruling;
    const ScannedPart source = scanKnownSource(written, sources.expansions);
    const ScannedPart scope = source.sound ? scanScope(written, source.end + 1) : source;
    const ScannedPart object =
        scope.sound ? scanObject(written, scope.end + 1, PackageLimits::kLongestReferenceObject)
                    : scope;
    if (!object.sound) {
        ruling.fault = ReferenceFault{.rule = ReferenceRule::Spelling, .at = object.end};
        return ruling;
    }
    ruling.reference = PaletteReference{.source = partOf(text, 0, source.end),
                                        .scope = partOf(text, source.end + 1, scope.end),
                                        .object = partOf(text, scope.end + 1, object.end)};
    ruling.fault = scopeFault(document, ruling.reference, allowed);
    if (!ruling.fault.has_value() &&
        !isDeclared(sources, JsonTextIterator(document, ruling.reference.source))) {
        ruling.fault = ReferenceFault{.rule = ReferenceRule::Expansion};
    }
    return ruling;
}

} // namespace gdl
