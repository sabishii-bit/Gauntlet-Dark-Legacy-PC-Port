#include "engine/addons/store/StoreFolderBuilder.h"

#include <filesystem>
#include <format>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "engine/addons/package/HostilePackageBuilder.h"
#include "engine/addons/package/PlainIdentityBuilder.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

#include "TestSupport.h"

namespace gdl::test {

namespace {

constexpr usize kDigitsOfAFileName = 16;
constexpr std::string_view kEntryIndent = "      ";

std::string manifestText(std::string_view addon, u16 version) {
    return std::format(
        R"({{"format":1,"id":"{}","version":[1,0,{}],"api":1,"draft":1,"title":"Lantern Room",)"
        R"("uses":[],"provides":[{{"kind":"room-preset","name":"rules","auto-aim":true}}]}})",
        addon, version);
}

std::string inQuotes(std::string_view text) {
    return std::format(R"("{}")", text);
}

std::string arrayText(std::span<const std::string> elements) {
    std::string text;
    for (const std::string& element : elements) {
        text += text.empty() ? "[" : ",";
        text += std::format("\n{}  {}", kEntryIndent, element);
    }
    return text.empty() ? "[]" : std::format("{}\n{}]", text, kEntryIndent);
}

std::string versionText(u16 first, u16 last) {
    const std::vector<std::string> numbers{std::to_string(first), "0", std::to_string(last)};
    return arrayText(numbers);
}

std::string objectText(std::span<const SampleMember> members) {
    std::string text;
    for (const SampleMember& member : members) {
        text += text.empty() ? "{" : ",";
        text += std::format("\n{}  {}: {}", kEntryIndent, inQuotes(member.name), member.json);
    }
    return text.empty() ? "{}" : std::format("{}\n{}}}", text, kEntryIndent);
}

std::string entryText(const SampleEntry& entry) {
    const std::vector<std::string> kinds{inQuotes("room-preset")};
    const std::vector<SampleMember> preset{{.name = "auto-aim", .json = "true"}};
    std::vector<SampleMember> members{{"id", inQuotes(entry.id)},
                                      {"addon", inQuotes(entry.addon)},
                                      {"version", versionText(1, entry.version)},
                                      {"api", "1"},
                                      {"draft", "1"},
                                      {"gameMin", versionText(0, 0)},
                                      {"intake", "1"},
                                      {"class", inQuotes("shared")},
                                      {"kinds", arrayText(kinds)},
                                      {"size", std::to_string(entry.bytes)},
                                      {"title", inQuotes("Lantern Room")},
                                      {"author", inQuotes("")},
                                      {"summary", inQuotes("")},
                                      {"license", inQuotes("")},
                                      {"save", inQuotes("play")},
                                      {"state", inQuotes(entry.state)},
                                      {"enabled", std::format("{}", entry.enabled)},
                                      {"adopted", std::format("{}", entry.adopted)},
                                      {"removing", std::format("{}", entry.removing)},
                                      {"added", std::to_string(entry.added)},
                                      {"used", std::to_string(entry.used)},
                                      {"settings", objectText(entry.settings)},
                                      {"problem", inQuotes(entry.problem)},
                                      {"lastRun", inQuotes(entry.lastRun)},
                                      {"preset", objectText(preset)}};
    members.insert(members.end(), entry.carried.begin(), entry.carried.end());
    std::string text;
    for (const SampleMember& member : members) {
        text += text.empty() ? "" : ",";
        text += std::format("\n{}{}: {}", kEntryIndent, inQuotes(member.name), member.json);
    }
    return std::format("\n    {{{}\n    }}", text);
}

std::vector<u8> bytesOf(std::string_view text) {
    return {text.begin(), text.end()};
}

bool liesBelow(const std::filesystem::path& path, const std::filesystem::path& folder) {
    const std::filesystem::path below =
        path.lexically_normal().lexically_relative(folder.lexically_normal());
    return !below.empty() && *below.begin() != "." && *below.begin() != "..";
}

} // namespace

SamplePackage SamplePackage::of(std::string_view addon, u16 version) {
    HostilePackageBuilder builder;
    builder.part("addon.json", manifestText(addon, version));
    SamplePackage package{
        .addon = std::string(addon), .version = version, .bytes = builder.build().bytes, .id = {}};
    package.id = PlainIdentityBuilder::hexText(PlainIdentityBuilder(package.bytes).build().id);
    return package;
}

std::string SamplePackage::fileName() const {
    return std::format("{}-{}.gwad", addon, id.substr(0, kDigitsOfAFileName));
}

SampleEntry::SampleEntry(const SamplePackage& package)
    : id(package.id), addon(package.addon), version(package.version), bytes(package.bytes.size()) {}

StoreFolderBuilder::StoreFolderBuilder(std::filesystem::path root)
    : m_root(std::move(root)), m_files{{"lock", {}}},
      m_folders{"incoming", "packages", "received"} {}

StoreFolderBuilder& StoreFolderBuilder::installed(const SamplePackage& package) {
    return entry(SampleEntry(package)).package("packages", package);
}

StoreFolderBuilder& StoreFolderBuilder::switchedOn(const SamplePackage& package) {
    SampleEntry switchedOn(package);
    switchedOn.enabled = true;
    return entry(switchedOn).package("packages", package);
}

StoreFolderBuilder& StoreFolderBuilder::received(const SamplePackage& package) {
    SampleEntry received(package);
    received.state = "received";
    return entry(received).package("received", package);
}

StoreFolderBuilder& StoreFolderBuilder::tombstone(const SamplePackage& package) {
    SampleEntry removed(package);
    removed.removing = true;
    return entry(removed).package("packages", package);
}

StoreFolderBuilder& StoreFolderBuilder::entry(const SampleEntry& entry) {
    m_entries.push_back(entry);
    return *this;
}

StoreFolderBuilder& StoreFolderBuilder::earlierEntry(const SampleEntry& entry) {
    m_earlierEntries.push_back(entry);
    return *this;
}

StoreFolderBuilder& StoreFolderBuilder::package(std::string_view folder,
                                                const SamplePackage& package) {
    m_files[std::format("{}/{}", folder, package.fileName())] = package.bytes;
    return *this;
}

StoreFolderBuilder& StoreFolderBuilder::file(std::string_view name, std::string_view text) {
    m_files[std::string(name)] = bytesOf(text);
    return *this;
}

StoreFolderBuilder& StoreFolderBuilder::withoutIndex() {
    m_hasIndex = false;
    return *this;
}

StoreFolderBuilder& StoreFolderBuilder::withoutFolder(std::string_view folder) {
    m_folders.erase(std::string(folder));
    return *this;
}

void StoreFolderBuilder::build() const {
    if (!liesBelow(m_root, scratchRoot())) {
        throw std::invalid_argument("a store for a test lies in the scratch folder of its run");
    }
    if (std::filesystem::exists(m_root) && !std::filesystem::is_empty(m_root)) {
        throw std::invalid_argument("a store for a test begins in an empty folder");
    }
    for (const auto& [name, bytes] : m_files) {
        if (!liesBelow(m_root / paths::fromUtf8(name), m_root)) {
            throw std::invalid_argument("each file of a store for a test lies in its folder");
        }
    }
    for (const std::string& folder : m_folders) {
        std::filesystem::create_directories(m_root / folder);
    }
    std::map<std::string, std::vector<u8>> files = m_files;
    if (m_hasIndex) {
        files.try_emplace("index.json", bytesOf(indexText(m_entries)));
    }
    if (!m_earlierEntries.empty()) {
        files.try_emplace("index.json.previous", bytesOf(indexText(m_earlierEntries)));
    }
    for (const auto& [name, bytes] : files) {
        const std::filesystem::path path = m_root / paths::fromUtf8(name);
        std::filesystem::create_directories(path.parent_path());
        writeFile(path, bytes);
    }
}

std::string StoreFolderBuilder::indexText(std::span<const SampleEntry> entries) {
    std::string packages;
    for (const SampleEntry& entry : entries) {
        packages += packages.empty() ? "[" : ",";
        packages += entryText(entry);
    }
    return std::format("{{\n  \"schema\": 1,\n  \"minGame\": [\n    1,\n    1,\n    3\n  ],\n"
                       "  \"packages\": {}\n}}\n",
                       packages.empty() ? "[]" : packages + "\n  ]");
}

} // namespace gdl::test
