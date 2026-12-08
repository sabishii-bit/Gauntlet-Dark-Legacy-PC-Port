#pragma once

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "engine/core/Types.h"

namespace gdl {

/** Settings another program writes as `[section]` and `key = value` lines, read leniently. */
class IniFile {
public:
    /** The most bytes a file may hold, as the program that writes it holds it to; a larger one
     * is not read. */
    static constexpr usize kMaxBytes = usize{64} * 1024;

    /** One `key = value` line as read, in the section opened last before it: the empty name
     * before the first. Each part is trimmed of spaces and tabs and keeps its own case. */
    struct Entry {
        std::string section;
        std::string key;
        std::string value;
    };

    /** Reads `text` by the shared grammar. A UTF-8 byte order mark at the start is passed over,
     * once, and LF and CRLF both end a line; a carriage return elsewhere is text. Each line is
     * trimmed of spaces and tabs; a blank one, or one beginning with `;` or `#`, is passed over;
     * `[name]` opens the section `name`, trimmed; otherwise the text before the first `=` is a
     * key and the rest its value, both trimmed. Anything else, such as a line with no `=`, an
     * empty key or an empty section name, is malformed and passed over. */
    static IniFile parse(std::string_view text);
    /** The file at `path`, or nothing when it is absent, a link, under a folder that is a link,
     * unreadable or over kMaxBytes. No more than one byte past kMaxBytes is ever read, whatever
     * the file grows to meanwhile. */
    static std::optional<IniFile> read(const std::filesystem::path& path);

    /** The trimmed value of `key` in `section`, names compared ignoring ASCII case: the last the
     * text gives, or nothing when it gives none. The view is into this object and lasts while it
     * stays where it is. */
    std::optional<std::string_view> value(std::string_view section, std::string_view key) const;
    /** Every key read, in the text's order, a repeated one each time it is given. */
    std::span<const Entry> entries() const { return m_entries; }
    /** Lines that were neither a section, a key, a comment nor blank. */
    usize malformedLines() const { return m_malformed; }

private:
    std::vector<Entry> m_entries;
    usize m_malformed = 0;
};

/** `true` or `false` in any ASCII case; anything else is no boolean. */
std::optional<bool> iniBool(std::string_view value);

/** Whether `left` and `right` are the same text ignoring ASCII letter case: how the settings
 * compare their names, and how Windows compares a file's name in that range. */
bool equalsIgnoringAsciiCase(std::string_view left, std::string_view right);

} // namespace gdl
