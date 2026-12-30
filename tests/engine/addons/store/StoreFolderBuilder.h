#pragma once

#include <filesystem>
#include <map>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {

inline constexpr u32 kSampleDay = 20'815;

struct SamplePackage {
    std::string addon;
    u16 version = 0;
    std::vector<u8> bytes;
    std::string id;

    static SamplePackage of(std::string_view addon, u16 version = 0);

    std::string fileName() const;
};

struct SampleMember {
    std::string name;
    std::string json;
};

struct SampleEntry {
    explicit SampleEntry(const SamplePackage& package);

    std::string id;
    std::string addon;
    u16 version;
    usize bytes;
    std::string state = "installed";
    bool enabled = false;
    bool adopted = false;
    bool removing = false;
    u32 added = kSampleDay;
    u32 used = kSampleDay;
    std::vector<SampleMember> settings;
    std::string problem;
    std::string lastRun;
    std::vector<SampleMember> carried;
};

class StoreFolderBuilder {
public:
    explicit StoreFolderBuilder(std::filesystem::path root);

    StoreFolderBuilder& installed(const SamplePackage& package);
    StoreFolderBuilder& switchedOn(const SamplePackage& package);
    StoreFolderBuilder& received(const SamplePackage& package);
    StoreFolderBuilder& tombstone(const SamplePackage& package);

    StoreFolderBuilder& entry(const SampleEntry& entry);
    StoreFolderBuilder& earlierEntry(const SampleEntry& entry);
    StoreFolderBuilder& package(std::string_view folder, const SamplePackage& package);
    StoreFolderBuilder& file(std::string_view name, std::string_view text);
    StoreFolderBuilder& withoutIndex();
    StoreFolderBuilder& withoutFolder(std::string_view folder);

    void build() const;

    static std::string indexText(std::span<const SampleEntry> entries);

private:
    std::filesystem::path m_root;
    std::vector<SampleEntry> m_entries;
    std::vector<SampleEntry> m_earlierEntries;
    std::map<std::string, std::vector<u8>> m_files;
    std::set<std::string> m_folders;
    bool m_hasIndex = true;
};

} // namespace gdl::test
