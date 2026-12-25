#include "game/level/LFInstall.h"

#include <bit>
#include <algorithm>
#include <array>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/core/Error.h"
#include "engine/io/File.h"
#include "engine/io/Sha256.h"
#include "engine/platform/Paths.h"

#include "game/config/LFJson.h"
#include "game/level/LFStockSnapshot.h"

#ifdef _WIN32
#include <windows.h>
#elif defined(__linux__)
#include <cstdio>
#include <fcntl.h>
#include <functional>
#include <linux/fs.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace gdl::game {
namespace {
namespace fs = std::filesystem;
using Json = nlohmann::json;
constexpr u64 kGiB = 1024ULL * 1024 * 1024;

Unexpected<std::string> reject(std::string message) {
    return Unexpected(std::move(message));
}

bool local(const fs::path& file) {
    if (!file.is_absolute() || file.lexically_normal() != file || file.filename().empty()) {
        return false;
    }
#ifdef _WIN32
    if (GetDriveTypeW(file.root_path().c_str()) != DRIVE_FIXED) {
        return false;
    }
#endif
    fs::path path = file.root_path();
    for (const auto& component : file.relative_path()) {
        if (component == ".." || component == "." || component.native().contains(':')) {
            return false;
        }
        path /= component;
#ifdef _WIN32
        const auto flags = GetFileAttributesW(path.c_str());
        if (flags == INVALID_FILE_ATTRIBUTES || ((flags & FILE_ATTRIBUTE_REPARSE_POINT) != 0u)) {
            return false;
        }
#else
        if (fs::is_symlink(fs::symlink_status(path))) {
            return false;
        }
#endif
    }
    return true;
}

bool ensure(const fs::path& directory) {
    std::error_code error;
    return LFInstall::directory(directory) ||
           (LFInstall::directory(directory.parent_path()) && fs::create_directory(directory, error) &&
            LFInstall::directory(directory));
}

struct Pending {
    Pending() = default;
    Pending(const Pending&) = delete;
    Pending& operator=(const Pending&) = delete;

    fs::path path;
    ~Pending() {
        if (!path.empty()) {
            std::error_code error;
            fs::remove_all(path, error);
        }
    }
};

std::string receipt(const LFEnvelope& pack) {
    Json outputs = Json::array();
    for (const auto& r : pack.resources) {
        outputs.push_back({r.id, static_cast<int>(r.kind), r.length, r.sha256});
    }
    const auto& meta = pack.manifest;
    return Json{{"decoder", 1}, {"packageId", meta.packageId}, {"version", meta.packageVersion},
                {"campaignId", meta.campaignId}, {"sha256", pack.fileSha256},
                {"base", "gdl-gamecube-gune5d-r1"}, {"catalog", LFBaseCatalog::kDigest},
                {"resources", std::move(outputs)}}.dump();
}

bool matches(const fs::path& path, const std::string& bytes) {
    return LFInstall::regular(path) && fs::file_size(path) == bytes.size() &&
           readTextFile(path) == bytes;
}

#ifdef __linux__
int openReadOnly(const fs::path& path, int flags) {
    return std::invoke(::open, path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | flags);
}
#endif

bool commit(const fs::path& pending, const fs::path& destination) {
#ifdef _WIN32
    for (const auto& entry : fs::directory_iterator(pending)) {
        auto* const file = CreateFileW(entry.path().c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                      nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        const bool flushed = FlushFileBuffers(file) != 0;
        CloseHandle(file);
        if (!flushed) {
            return false;
        }
    }
    return MoveFileExW(pending.c_str(), destination.c_str(), MOVEFILE_WRITE_THROUGH) != 0;
#elif defined(__linux__)
    const auto flush = [](const fs::path& path, int flags) {
        const int fd = openReadOnly(path, flags);
        if (fd < 0) {
            return false;
        }
        const bool ok = fsync(fd) == 0;
        return close(fd) == 0 && ok;
    };
    for (const auto& entry : fs::directory_iterator(pending)) {
        if (!fs::is_regular_file(entry.symlink_status()) || !flush(entry.path(), 0)) {
            return false;
        }
    }
    if (!flush(pending, O_DIRECTORY) ||
        renameat2(AT_FDCWD, pending.c_str(), AT_FDCWD, destination.c_str(), RENAME_NOREPLACE) != 0) {
        return false;
    }
    return flush(destination.parent_path(), O_DIRECTORY);
#else
    (void)pending;
    (void)destination;
    return false;
#endif
}
}

struct LFSession::Lease {
    Lease() = default;
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;

#ifdef _WIN32
    std::vector<HANDLE> files;
    ~Lease() {
        for (auto* file : files) {
            CloseHandle(file);
        }
    }
    bool pin(const fs::path& path, bool directory) {
        auto* file = CreateFileW(path.c_str(), directory ? FILE_READ_ATTRIBUTES : GENERIC_READ,
                                FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                FILE_FLAG_OPEN_REPARSE_POINT | (directory ? FILE_FLAG_BACKUP_SEMANTICS : 0),
                                nullptr);
        if (file == INVALID_HANDLE_VALUE) {
            return false;
        }
        BY_HANDLE_FILE_INFORMATION info{};
        if ((GetFileInformationByHandle(file, &info) == 0) ||
            ((info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0u) ||
            ((info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) != directory) {
            CloseHandle(file);
            return false;
        }
        files.push_back(file);
        return true;
    }
    bool lock(const fs::path& directory) {
        return std::ranges::all_of(fs::recursive_directory_iterator(directory),
                                   [this](const auto& entry) {
                                       return !entry.is_regular_file() || pin(entry.path(), false);
                                   });
    }
#elif defined(__linux__)
    // Sessions are private copies. Original streaming assets remain read-only
    // inputs. Advisory locks coordinate with cooperating local writers.
    std::vector<int> descriptors;
    ~Lease() {
        for (const int fd : descriptors) {
            close(fd);
        }
    }
    bool pin(const fs::path& path, bool directory) {
        const int fd = openReadOnly(path, O_NONBLOCK | (directory ? O_DIRECTORY : 0));
        if (fd < 0) {
            return false;
        }
        struct stat info{};
        if (fstat(fd, &info) != 0 ||
            !(directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode)) ||
            flock(fd, LOCK_SH | LOCK_NB) != 0) {
            close(fd);
            return false;
        }
        descriptors.push_back(fd);
        return true;
    }
    static bool lock(const fs::path& directory) {
        return std::ranges::all_of(fs::recursive_directory_iterator(directory),
                                   [](const auto& entry) {
                                       const auto kind = entry.symlink_status();
                                       return fs::is_directory(kind) ||
                                              (fs::is_regular_file(kind) &&
                                               chmod(entry.path().c_str(), 0400) == 0);
                                   });
    }
#else
    bool pin(const fs::path&, bool) { return false; }
    bool lock(const fs::path&) { return false; }
#endif
};

LFSession::LFSession() = default;
LFSession::~LFSession() {
    m_campaign.reset();
    m_lease.reset();
    if (!m_scratch.empty()) {
        std::error_code error;
        fs::remove_all(m_scratch, error);
    }
}

LFInstall::LFInstall(fs::path home, fs::path stock, LevelCatalog levels)
    : m_home(std::move(home)), m_stock(std::move(stock)), m_levels(std::move(levels)) {}

bool LFInstall::makePrivate(const fs::path& directory) {
#ifdef __linux__
    return mkdir(directory.c_str(), 0700) == 0;
#else
    return fs::create_directory(directory);
#endif
}

bool LFInstall::regular(const fs::path& path) {
    return local(path) && fs::is_regular_file(path) && fs::hard_link_count(path) == 1;
}

bool LFInstall::directory(const fs::path& path) {
    return local(path) && fs::is_directory(path);
}

bool LFInstall::copy(const fs::path& source, const fs::path& target, u64 length,
                     const std::string& hash) {
    if (!regular(source) || fs::file_size(source) != length || length > 2 * kGiB) {
        return false;
    }
    FileStream input(source);
    std::ofstream out(target, std::ios::binary | std::ios::noreplace);
    Sha256 digest;
    std::vector<u8> buffer(65536);
    while (length != 0u) {
        auto bytes = std::span(buffer).first(static_cast<usize>(std::min<u64>(length, buffer.size())));
        if (input.read(bytes) != bytes.size()) {
            return false;
        }
        digest.update(bytes);
        out.write(std::bit_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
        length -= bytes.size();
    }
    out.close();
    return out.good() && input.position() == input.size() && digest.hex() == hash;
}

Expected<std::vector<LFChoice>, std::string> LFInstall::list(bool inbox) const {
    m_overflow = false;
    try {
        std::vector<LFChoice> choices;
        usize visited = 0;
        if (!fs::exists(m_home)) {
            return choices;
        }
        if (!directory(m_home)) {
            return reject("Unsupported campaign folder");
        }
        std::set<std::string> ids;
        for (const auto& dir : {m_home / "Installed", m_home / "Inbox", m_home}) {
            const bool installed = dir == m_home / "Installed";
            if (!installed && !inbox) {
                break;
            }
            if (!fs::exists(dir)) {
                continue;
            }
            if (!directory(dir)) {
                return reject("Campaign folder is linked or unreadable");
            }
            for (const auto& item : fs::directory_iterator(dir)) {
                if (++visited > 1024) {
                    if (installed) {
                        return reject("More than 1024 installations");
                    }
                    m_overflow = true;
                    break;
                }
                const auto& path = item.path();
                const auto name = paths::utf8(path.filename());
                if (installed) {
                    if (!lf::validId(name) || !directory(path)) {
                        return reject("Unrecognized installation");
                    }
                    ids.insert(name);
                    choices.push_back({path / "source.lfmod", name, true});
                } else if (path.extension() == ".lfmod" && regular(path)) {
                    // A header can group rows, never authorize installation or launch.
                    std::string id;
                    try {
                        FileStream file(path);
                        id = lfListingId(file);
                    } catch (const FileError&) {
                        // Keep the row so selecting it can explain the error.
                        id.clear();
                    }
                    if (id.empty() || ids.insert(id).second) {
                        choices.push_back({path, id, false});
                    }
                }
            }
        }
        std::ranges::sort(choices, [](const auto& left, const auto& right) {
            return left.installed != right.installed ? left.installed : left.file < right.file;
        });
        return choices;
    } catch (const fs::filesystem_error&) {
        return reject("Cannot enumerate campaign folders");
    }
}

Expected<LFDetails, std::string> LFInstall::review(const LFChoice& choice) const {
    try {
        if (!regular(choice.file) || choice.file.extension() != ".lfmod" ||
            (choice.installed && (!lf::validId(choice.package) ||
                choice.file != m_home / "Installed" / choice.package / "source.lfmod"))) {
            return reject("Choose a regular local .lfmod file");
        }
        FileStream input(choice.file);
        auto pack = inspectLFPackage(input);
        if (!pack) {
            return reject("Invalid campaign package");
        }
        LFDetails result{choice, pack->manifest, pack->fileSha256, {}, std::move(pack->preview)};
        if (!result.preview.empty()) {
            result.width = pack->resources.front().width;
            result.height = pack->resources.front().height;
        }
        if (choice.installed && (choice.package != result.manifest.packageId ||
            !matches(choice.file.parent_path() / "receipt.json", receipt(*pack)))) {
            return reject("Installation changed or incomplete");
        }
        if (!result.manifest.supported()) {
            result.issue = "Unsupported campaign features";
        } else if (!directory(m_stock)) {
            result.issue = "Missing game files. Extract revision 1";
        }
#if !defined(_WIN32) && !defined(__linux__)
        result.issue = "Native isolation unavailable";
#endif
        return result;
    } catch (const std::exception&) {
        return reject("Cannot inspect campaign");
    }
}

Expected<std::unique_ptr<LFSession>, std::string>
LFInstall::prepare(const LFDetails& reviewed, bool installing) {
    try {
        const auto& choice = reviewed.choice;
        if (choice.installed == installing || !reviewed.issue.empty()) {
            return reject("Invalid campaign action");
        }
        const auto current = review(choice);
        if (!current || current->digest != reviewed.digest) {
            return reject("Package changed. Review again");
        }
        if (!current->issue.empty()) {
            return reject(current->issue);
        }
        const auto& id = current->manifest.packageId;
        const auto& campaignId = current->manifest.campaignId;
        if (!ensure(m_home) || !ensure(m_home / "Installed")) {
            return reject("Cannot open private campaign storage");
        }
        const auto catalog = list(false);
        if (!catalog) {
            return reject(catalog.error());
        }
        if (installing && catalog->size() >= 1024) {
            return reject("Installed campaign limit reached");
        }
        const auto destination = m_home / "Installed" / id;
        for (const auto& item : *catalog) {
            if (!item.installed || (!installing && item.file == choice.file)) {
                continue;
            }
            const auto other = review(item);
            if (!other) {
                return reject("Resolve incomplete installation first");
            }
            if (item.package == id || other->manifest.campaignId == campaignId ||
                item.package == campaignId || other->manifest.campaignId == id) {
                return reject(other->digest == reviewed.digest ? "Already installed" :
                              "Package or campaign identity conflict");
            }
        }
        const auto serial = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
        Pending pending;
        auto source = choice.file;
        const auto length = fs::file_size(source);
        if (fs::space(m_home).available < length + 1'300'000'000) {
            return reject("Insufficient staging space");
        }
        if (installing) {
            const auto path = m_home / ("pending-" + serial);
            if (!makePrivate(path)) {
                return reject("Cannot reserve clean staging area");
            }
            pending.path = path;
            source = path / "source.lfmod";
            if (!copy(choice.file, source, length, current->digest)) {
                return reject("Input changed during installation");
            }
        }
        const auto pack = [&] {
            FileStream input(source);
            return inspectLFPackage(input);
        }();
        if (!pack || pack->fileSha256 != current->digest) {
            return reject("Campaign bytes changed");
        }
        u64 bytes = 0;
        for (const auto& resource : pack->resources) {
            bytes += resource.length;
        }
        if (bytes + length > 8 * kGiB || fs::space(m_home).available < bytes + 1'300'000'000) {
            return reject("Campaign storage budget exceeded");
        }
        std::unique_ptr<LFSession> session(new LFSession);
        const auto work = m_home / ("session-" + serial);
        if (!makePrivate(work)) {
            return reject("Cannot create private session");
        }
        session->m_scratch = work;
        std::string failure;
        LFStockSnapshot::Selection selection{*pack, {}};
        if (!installing) {
            session->m_lease = std::make_unique<LFSession::Lease>();
            // Native music and movies stream from the original asset locator.
            // Pin before hashing and keep the read-only lease until teardown.
            selection.pinStream = [&](const fs::path& path, bool directory) {
                return session->m_lease->pin(path, directory);
            };
        }
        const auto base = LFStockSnapshot::capture(m_stock, work / "Gauntlet", &failure, &selection);
        if (!base) {
            return reject(std::move(failure));
        }
        auto active = LFCampaign::openPair(source, current->digest, *base, m_levels,
            work / "view", installing ? pending.path : destination, !installing);
        if (!active) {
            return reject(active.error());
        }
        if (installing) {
            const auto record = receipt(*pack);
            replaceTextFile(pending.path / "receipt.json", record);
            if (!matches(pending.path / "receipt.json", record) || !commit(pending.path, destination)) {
                return reject("Cannot commit campaign");
            }
            pending.path.clear();
        } else {
#ifdef __linux__
            const bool protectedView = LFSession::Lease::lock(work / "view");
#else
            const bool protectedView = session->m_lease->lock(work / "view");
#endif
            if (!protectedView) {
                return reject("Cannot protect active campaign data");
            }
            session->m_campaign = std::move(*active);
        }
        return session;
    } catch (const std::exception&) {
        return reject("Check campaign storage space and permissions");
    }
}

std::string LFInstall::install(const LFDetails& reviewed) {
    auto result = prepare(reviewed, true);
    return result ? std::string{} : result.error();
}

Expected<std::unique_ptr<LFSession>, std::string> LFInstall::play(const LFDetails& reviewed) {
    return prepare(reviewed, false);
}

std::string LFInstall::last() const {
    const auto file = m_home / "last.txt";
    try {
        if (regular(file) && fs::file_size(file) == 73) {
            auto id = readTextFile(file);
            if (id[36] == '.' && lf::validId(id.substr(0, 36)) && lf::validId(id.substr(37))) {
                return id;
            }
        }
    } catch (const std::exception&) {
        return {};
    }
    return {};
}

void LFInstall::remember(const LFCampaign& campaign) const {
    const auto file = m_home / "last.txt";
    try {
        if (directory(m_home) && (!fs::exists(file) || regular(file))) {
            replaceTextFile(file, campaign.key());
        }
    } catch (const std::exception&) {
        // Remembering a row never changes whether Play is possible.
        return;
    }
}
}
