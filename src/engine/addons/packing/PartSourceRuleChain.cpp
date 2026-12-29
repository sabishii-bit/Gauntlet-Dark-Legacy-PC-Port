#include "engine/addons/packing/PartSourceRuleChain.h"

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/FileNameTextAdapter.h"
#include "engine/addons/Finding.h"
#include "engine/addons/FindingPlaceAdapter.h"
#include "engine/addons/package/AddonCode.h"
#include "engine/addons/package/PackageRefusal.h"
#include "engine/addons/package/PackageTextAdapter.h"
#include "engine/addons/packing/ProjectFolderIterator.h"
#include "engine/core/Types.h"

namespace gdl {

namespace {

constexpr std::array<std::string_view, 2> kPartFolders{"local/", "shared/"};
constexpr std::array<std::string_view, 7> kPartSuffixes{".qoi",  ".qoa", ".pcm", ".json",
                                                        ".luau", ".png", ".wav"};
constexpr std::array<std::string_view, 22> kDeviceNames{
    "con",  "prn",  "aux",  "nul",  "com1", "com2", "com3", "com4", "com5", "com6", "com7",
    "com8", "com9", "lpt1", "lpt2", "lpt3", "lpt4", "lpt5", "lpt6", "lpt7", "lpt8", "lpt9"};

bool isADevice(std::string_view segment) {
    return std::ranges::contains(kDeviceNames, segment.substr(0, segment.find('.')));
}

bool endsInADot(std::string_view segment) {
    return segment.ends_with('.');
}

template <typename Rule> bool anySegment(std::string_view name, Rule breaks) {
    while (true) {
        const usize slash = name.find('/');
        if (breaks(name.substr(0, slash))) {
            return true;
        }
        if (slash == std::string_view::npos) {
            return false;
        }
        name.remove_prefix(slash + 1);
    }
}

std::optional<AddonWord> portabilityFault(std::string_view name) {
    if (anySegment(name, isADevice)) {
        return AddonWord::Device;
    }
    if (anySegment(name, endsInADot)) {
        return AddonWord::Dot;
    }
    return std::nullopt;
}

char lowerCase(char letter) {
    return letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter;
}

bool equalsInSomeCase(std::string_view name, std::string_view other) {
    return std::ranges::equal(name, other, {}, lowerCase, lowerCase);
}

bool mayBecomeAPart(std::string_view name) {
    return std::ranges::any_of(kPartFolders,
                               [&](std::string_view folder) { return name.starts_with(folder); }) &&
           std::ranges::any_of(kPartSuffixes,
                               [&](std::string_view suffix) { return name.ends_with(suffix); });
}

RefusalValue textValue(std::string text) {
    return RefusalValue{.form = RefusalValueForm::Text, .text = std::move(text)};
}

RefusalValue quotedValue(std::string_view authorsText) {
    PackageTextAdapter quoted;
    for (const char character : authorsText) {
        quoted.take(static_cast<u8>(character));
    }
    return textValue(quoted.text());
}

RefusalValue pathValue(std::string_view name) {
    return textValue(FileNameTextAdapter::fromBytes(name));
}

} // namespace

PartSourceRuleChain::PartSourceRuleChain(const ProjectFolderListing& listing,
                                         std::string_view folderPath)
    : m_listing(listing), m_folderPath(folderPath) {}

PartSource PartSourceRuleChain::sourceOf(const NamedPart& part) const {
    const std::string manifest =
        FindingPlaceAdapter::fileInFolder(m_folderPath, kProjectManifestName);
    if (const std::optional<AddonWord> fault = portabilityFault(part.name)) {
        return {.finding = Finding{
                    .path = manifest,
                    .place = part.place,
                    .code = AddonCode::PackUnportableName,
                    .values = {pathValue(part.name),
                               RefusalValue{.form = RefusalValueForm::Word, .word = *fault}}}};
    }
    if (const ProjectFile* file = exactFile(part.name)) {
        return {.file = file};
    }
    if (const ProjectFile* file = fileInAnotherCase(part.name)) {
        return {.finding = findingOnFile(*file, AddonCode::PackNameCase)};
    }
    if (isBehindALink(part.name)) {
        return {};
    }
    return {.finding = Finding{.path = manifest,
                               .place = part.place,
                               .code = AddonCode::ManifestPartMissing,
                               .values = {quotedValue(part.entry), quotedValue(part.name)}}};
}

std::vector<Finding>
PartSourceRuleChain::unnamedFiles(std::span<const std::string> partNames) const {
    return unusedFiles(partNames, AddonCode::PackUnnamedFile);
}

std::vector<Finding>
PartSourceRuleChain::leftOutFiles(std::span<const std::string> partNames) const {
    return unusedFiles(partNames, AddonCode::PackLeftOut);
}

const ProjectFile* PartSourceRuleChain::exactFile(std::string_view name) const {
    const auto found = std::ranges::lower_bound(m_listing.files, name, {}, &ProjectFile::name);
    return found != m_listing.files.end() && found->name == name ? &*found : nullptr;
}

const ProjectFile* PartSourceRuleChain::fileInAnotherCase(std::string_view name) const {
    const auto found = std::ranges::find_if(m_listing.files, [&](const ProjectFile& file) {
        return equalsInSomeCase(file.name, name);
    });
    return found != m_listing.files.end() ? &*found : nullptr;
}

bool PartSourceRuleChain::isBehindALink(std::string_view name) const {
    return std::ranges::any_of(m_listing.links, [&](const std::string& link) {
        return name == link || name.starts_with(link + '/');
    });
}

bool PartSourceRuleChain::isNamed(const ProjectFile& file,
                                  std::span<const std::string> partNames) const {
    return std::ranges::any_of(partNames, [&](const std::string& name) {
        return name == file.name ||
               (equalsInSomeCase(name, file.name) && exactFile(name) == nullptr);
    });
}

Finding PartSourceRuleChain::findingOnFile(const ProjectFile& file, AddonCode code) const {
    return Finding{.path = FindingPlaceAdapter::fileInFolder(
                       m_folderPath, FileNameTextAdapter::fromBytes(file.name)),
                   .code = code,
                   .values = {pathValue(file.name)}};
}

std::vector<Finding> PartSourceRuleChain::unusedFiles(std::span<const std::string> partNames,
                                                      AddonCode code) const {
    std::vector<Finding> findings;
    for (const ProjectFile& file : m_listing.files) {
        const AddonCode codeOfFile =
            mayBecomeAPart(file.name) ? AddonCode::PackUnnamedFile : AddonCode::PackLeftOut;
        if (codeOfFile == code && file.name != kProjectManifestName && !isNamed(file, partNames)) {
            findings.push_back(findingOnFile(file, code));
        }
    }
    return findings;
}

} // namespace gdl
