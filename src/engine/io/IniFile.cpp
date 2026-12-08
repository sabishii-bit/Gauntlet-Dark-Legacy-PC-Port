#include "engine/io/IniFile.h"

#include <algorithm>
#include <filesystem>
#include <optional>
#include <ranges>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "engine/core/Error.h"
#include "engine/core/Types.h"
#include "engine/io/File.h"

namespace gdl {

namespace {

/** UTF-8's byte order mark, which a reading passes over once at the start of the text. */
constexpr std::string_view kByteOrderMark = "\xEF\xBB\xBF";
/** What a line, a section's name, a key and a value are trimmed of. */
constexpr std::string_view kBlanks = " \t";
/** What a comment begins with, once its line is trimmed. */
constexpr std::string_view kCommentMarks = ";#";
constexpr char kLineFeed = '\n';
constexpr char kCarriageReturn = '\r';
constexpr char kSectionOpen = '[';
constexpr char kSectionClose = ']';
constexpr char kAssignment = '=';
constexpr std::string_view kTrue = "true";
constexpr std::string_view kFalse = "false";

/** What one trimmed line holds. */
enum class LineKind { Passed, Section, Entry, Malformed };

/** One trimmed line as read: a section's name, or an entry's key and value. */
struct ReadLine {
    LineKind kind = LineKind::Passed;
    std::string_view name;
    std::string_view value;
};

std::string_view trimmed(std::string_view text) {
    const usize first = text.find_first_not_of(kBlanks);
    if (first == std::string_view::npos) {
        return {};
    }
    return text.substr(first, text.find_last_not_of(kBlanks) - first + 1);
}

char lowerAscii(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

/** Whether a folder above `path` that exists is a link, a symbolic link or on Windows a junction
 * or mount point, as the program that writes the file refuses one on its path. A folder that cannot
 * be looked at counts as one; one that is not there is passed over. */
bool throughLinkedFolder(const std::filesystem::path& path) {
    std::error_code error;
    const std::filesystem::path whole = std::filesystem::absolute(path, error);
    if (error) {
        return true;
    }
    for (std::filesystem::path folder = whole.parent_path(); !folder.empty();
         folder = folder.parent_path()) {
        const std::filesystem::file_status status = std::filesystem::symlink_status(folder, error);
        if (status.type() != std::filesystem::file_type::not_found &&
            (error || status.type() != std::filesystem::file_type::directory)) {
            return true;
        }
        if (folder == folder.parent_path()) {
            break;
        }
    }
    return false;
}

/** A line of `kind` that names nothing. */
ReadLine bare(LineKind kind) {
    return {.kind = kind, .name = {}, .value = {}};
}

/** What `line`, trimmed and without its line end, holds by the shared grammar. */
ReadLine readLine(std::string_view line) {
    if (line.empty() || kCommentMarks.contains(line.front())) {
        return bare(LineKind::Passed);
    }
    if (line.starts_with(kSectionOpen)) {
        const std::string_view rest = line.substr(1);
        if (rest.ends_with(kSectionClose)) {
            const std::string_view name = trimmed(rest.substr(0, rest.size() - 1));
            if (name.empty()) {
                return bare(LineKind::Malformed);
            }
            return {.kind = LineKind::Section, .name = name, .value = {}};
        }
    }
    const usize assignment = line.find(kAssignment);
    if (assignment == std::string_view::npos) {
        return bare(LineKind::Malformed);
    }
    const std::string_view key = trimmed(line.substr(0, assignment));
    if (key.empty()) {
        return bare(LineKind::Malformed);
    }
    return {.kind = LineKind::Entry, .name = key, .value = trimmed(line.substr(assignment + 1))};
}

} // namespace

IniFile IniFile::parse(std::string_view text) {
    IniFile file;
    if (text.starts_with(kByteOrderMark)) {
        text.remove_prefix(kByteOrderMark.size());
    }
    std::string section;
    while (!text.empty()) {
        const usize end = text.find(kLineFeed);
        std::string_view line = text.substr(0, end);
        if (end == std::string_view::npos) {
            text = {};
        } else {
            text.remove_prefix(end + 1);
            // A carriage return belongs to the line end only before a line feed; a last line
            // without a line end keeps it.
            if (line.ends_with(kCarriageReturn)) {
                line.remove_suffix(1);
            }
        }
        const ReadLine found = readLine(trimmed(line));
        switch (found.kind) {
        case LineKind::Passed: break;
        case LineKind::Section: section = found.name; break;
        case LineKind::Entry:
            file.m_entries.push_back({.section = section,
                                      .key = std::string(found.name),
                                      .value = std::string(found.value)});
            break;
        case LineKind::Malformed: ++file.m_malformed; break;
        }
    }
    return file;
}

std::optional<IniFile> IniFile::read(const std::filesystem::path& path) {
    std::error_code error;
    // Only a regular file at the path itself, under real folders: a link may lead anywhere.
    const auto status = std::filesystem::symlink_status(path, error);
    if (error || status.type() != std::filesystem::file_type::regular ||
        throughLinkedFolder(path)) {
        return std::nullopt;
    }
    try {
        FileStream stream(path);
        if (stream.size() > kMaxBytes) {
            return std::nullopt;
        }
        // Read through the file opened, to one byte past the bound, which a file still being
        // written may have passed since it was measured.
        std::vector<u8> bytes(kMaxBytes + 1);
        const usize count = stream.read(bytes);
        if (count > kMaxBytes) {
            return std::nullopt;
        }
        bytes.resize(count);
        return parse(std::string(bytes.begin(), bytes.end()));
    } catch (const FileError&) {
        return std::nullopt;
    }
}

std::optional<std::string_view> IniFile::value(std::string_view section,
                                               std::string_view key) const {
    for (const Entry& entry : std::views::reverse(m_entries)) {
        if (equalsIgnoringAsciiCase(entry.section, section) &&
            equalsIgnoringAsciiCase(entry.key, key)) {
            return entry.value;
        }
    }
    return std::nullopt;
}

bool equalsIgnoringAsciiCase(std::string_view left, std::string_view right) {
    return std::ranges::equal(left, right,
                              [](char a, char b) { return lowerAscii(a) == lowerAscii(b); });
}

std::optional<bool> iniBool(std::string_view value) {
    if (equalsIgnoringAsciiCase(value, kTrue)) {
        return true;
    }
    if (equalsIgnoringAsciiCase(value, kFalse)) {
        return false;
    }
    return std::nullopt;
}

} // namespace gdl
