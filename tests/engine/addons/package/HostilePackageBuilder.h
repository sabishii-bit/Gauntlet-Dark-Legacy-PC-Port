#pragma once

#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl::test {

struct HostilePackageRecord {
    usize nameLengthOffset = 0;
    usize nameOffset = 0;
    usize sizeOffset = 0;
    usize bodyOffset = 0;
    usize bodyBytes = 0;
};

struct HostilePackage {
    std::vector<u8> bytes;
    usize magicOffset = 0;
    usize formatOffset = 0;
    usize partCountOffset = 0;
    usize indexBytesOffset = 0;
    std::vector<HostilePackageRecord> records;
    usize slackOffset = 0;
    usize trailingOffset = 0;

    void replaceBody(usize record, std::span<const u8> body);
    void correctIndexSizes();
};

class HostilePackageBuilder {
public:
    static HostilePackageBuilder stableExample();
    static HostilePackageBuilder draftExample();

    HostilePackageBuilder& part(std::string_view name, std::span<const u8> body);
    HostilePackageBuilder& part(std::string_view name, std::string_view body);

    HostilePackageBuilder& magic(std::span<const u8> bytes);
    HostilePackageBuilder& format(u16 number);
    HostilePackageBuilder& bigEndianFormat(u16 number);
    HostilePackageBuilder& claimPartCount(u16 count);
    HostilePackageBuilder& claimIndexBytes(u32 count);
    HostilePackageBuilder& claimNameLength(usize record, u8 length);
    HostilePackageBuilder& claimSize(usize record, u32 size);
    HostilePackageBuilder& slackAfterRecords(std::span<const u8> bytes);
    HostilePackageBuilder& trailingAfterBodies(std::span<const u8> bytes);
    HostilePackageBuilder& cutAt(usize offset);

    HostilePackage build() const;

private:
    struct Part {
        std::string name;
        std::vector<u8> body;
        std::optional<u8> claimedNameLength;
        std::optional<u32> claimedSize;
    };

    usize trueIndexBytes() const;

    std::vector<u8> m_magic{'G', 'D', 'L', 'P', 'A', 'C', 'K', 0};
    u16 m_format = 1;
    std::optional<u16> m_claimedPartCount;
    std::optional<u32> m_claimedIndexBytes;
    std::vector<Part> m_parts;
    std::vector<u8> m_slack;
    std::vector<u8> m_trailing;
    std::optional<usize> m_cut;
};

} // namespace gdl::test
