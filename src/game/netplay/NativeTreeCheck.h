#pragma once

#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>

#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

#include "game/netplay/AssetDigest.h"

namespace gdl::game {
/** The native asset tree's digest for online play, taken on a worker and remembered in a record
 * file until a file in the tree changes. Each check walks the tree's stamps; only a tree whose
 * stamps differ from the record's is read and hashed again. The record is a cache, never a
 * setting: one that is missing, foreign or damaged is replaced. */
class NativeTreeCheck {
public:
    enum class State : u8 { Idle, Pending, Ready, Failed };
    /** Takes the tree's digest and the stamps of the files read, telling the report of its
     * steps; throws on a refusal or when stopped. */
    using Hashing = std::function<HashedNativeTree(
        const std::filesystem::path&, const std::stop_token&, const NativeTreeReport&)>;
    /** The record's name, in the settings' folder. */
    static constexpr std::string_view kRecordFile = "native-assets.json";
    /** How long a player may wait on a check before being told of it. */
    static constexpr f64 kNoticeSeconds = 1.0;
    static bool noticeDue(f64 waitedSeconds) { return waitedSeconds > kNoticeSeconds; }

    explicit NativeTreeCheck(Hashing hashing = &nativeTreeDigest);
    ~NativeTreeCheck();
    GDL_NON_COPYABLE_NON_MOVABLE(NativeTreeCheck);

    /** Checks the tree at `root` against the record at `record`, on a worker; a check still
     * running carries on instead. */
    void start(const std::filesystem::path& root, const std::filesystem::path& record);
    /** Cancels an unfinished check, which then writes nothing; a finished one is kept. */
    void stop();
    /** The check's state, taking a finished worker's outcome. */
    State poll();
    /** The tree's digest while Ready. */
    const std::string& digest() const { return m_digest; }
    /** What refused the tree while Failed. */
    const std::string& error() const { return m_error; }
    /** How far the check last started has come, as its worker last told. */
    NativeTreeProgress progress() const;
    /** Drops the record and the digest held, as when another machine found the trees to
     * differ: the next check reads every file again, and trusts no record, one that could not
     * be removed included, until that check has succeeded. */
    void forget();

private:
    /** What a record holds: whose tree, the stamps it was hashed with and its digest. */
    struct Record {
        std::string root;
        std::string fingerprint;
        std::string digest;
    };
    /** The tree's record, from `held` or the record file when one matches the tree's stamps,
     * unless `distrust`, and otherwise from hashing it. */
    static Record check(const std::filesystem::path& root, const std::filesystem::path& record,
                        const std::optional<Record>& held, bool distrust, const Hashing& hashing,
                        const NativeTreeReport& report, const std::stop_token& stop);
    /** The record at `file` if it is this build's for the tree at `root`. */
    static std::optional<Record> read(const std::filesystem::path& file, const std::string& root);
    /** Saves the record; a record that cannot be saved is only warned of. */
    static void write(const std::filesystem::path& file, const Record& record);
    /** The progress a worker tells and the frame reads. */
    struct ProgressSlot {
        mutable std::mutex lock;
        NativeTreeProgress progress;
    };
    /** Takes a finished worker's outcome; an error leaves `failed`. */
    void settle(State failed);
    Hashing m_hashing;
    std::filesystem::path m_record;
    std::optional<Record> m_held; ///< the last record this run proved, kept if it cannot be saved
    bool m_distrust = false;      ///< forgotten: no record is trusted until a hash succeeds
    State m_state = State::Idle;
    std::string m_digest;
    std::string m_error;
    std::future<Record> m_result;
    std::shared_ptr<ProgressSlot> m_progress = std::make_shared<ProgressSlot>();
    std::jthread m_worker;
};
} // namespace gdl::game
