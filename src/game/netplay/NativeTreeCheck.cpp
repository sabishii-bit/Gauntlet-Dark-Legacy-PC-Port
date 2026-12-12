#include "game/netplay/NativeTreeCheck.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#include "engine/core/Log.h"
#include "engine/io/File.h"
#include "engine/platform/Paths.h"

namespace gdl::game {
namespace {
using Json = nlohmann::json;
constexpr usize kDigestLength = 64; ///< SHA-256 in hexadecimal

/** The tree's folder in one spelling, so a relative and an absolute name share a record. */
std::string canonicalRoot(const std::filesystem::path& root) {
    auto folder = std::filesystem::weakly_canonical(std::filesystem::absolute(root));
    if (!folder.has_filename() && folder.has_relative_path()) {
        folder = folder.parent_path();
    }
    return paths::genericUtf8(folder);
}
bool isDigest(const std::string& text) {
    return text.size() == kDigestLength && std::ranges::all_of(text, [](char c) {
               return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
           });
}
f64 secondsSince(std::chrono::steady_clock::time_point began) {
    return std::chrono::duration<f64>(std::chrono::steady_clock::now() - began).count();
}
} // namespace
NativeTreeCheck::NativeTreeCheck(Hashing hashing) : m_hashing(std::move(hashing)) {}
NativeTreeCheck::~NativeTreeCheck() {
    stop();
}
void NativeTreeCheck::start(const std::filesystem::path& root,
                            const std::filesystem::path& record) {
    if (m_state == State::Pending) {
        return;
    }
    m_record = record;
    m_state = State::Pending;
    m_digest.clear();
    m_error.clear();
    std::promise<Record> promise;
    m_result = promise.get_future();
    m_worker =
        std::jthread([root, record, held = m_held, distrust = m_distrust, hashing = m_hashing,
                      result = std::move(promise)](const std::stop_token& stop) mutable {
            try {
                result.set_value(check(root, record, held, distrust, hashing, stop));
            } catch (...) {
                result.set_exception(std::current_exception());
            }
        });
}
void NativeTreeCheck::stop() {
    if (m_state != State::Pending) {
        return;
    }
    m_worker.request_stop();
    settle(State::Idle);
}
NativeTreeCheck::State NativeTreeCheck::poll() {
    if (m_state == State::Pending && m_result.valid() &&
        m_result.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        settle(State::Failed);
    }
    return m_state;
}
void NativeTreeCheck::forget() {
    stop();
    // A record that cannot be removed would still vouch for the same stamps.
    m_distrust = true;
    m_held.reset();
    m_digest.clear();
    m_error.clear();
    m_state = State::Idle;
    std::error_code error;
    if (!m_record.empty() && !std::filesystem::remove(m_record, error) && error) {
        log::warn("Native asset record {} not removed: {}", paths::utf8(m_record), error.message());
    }
}
void NativeTreeCheck::settle(State failed) {
    if (m_worker.joinable()) {
        m_worker.join();
    }
    try {
        Record record = m_result.get();
        m_digest = record.digest;
        m_held = std::move(record);
        m_state = State::Ready;
        m_distrust = false;
    } catch (const std::exception& error) {
        m_state = failed;
        if (failed == State::Failed) {
            m_error = error.what();
        }
    }
}
NativeTreeCheck::Record NativeTreeCheck::check(const std::filesystem::path& root,
                                               const std::filesystem::path& record,
                                               const std::optional<Record>& held, bool distrust,
                                               const Hashing& hashing,
                                               const std::stop_token& stop) {
    const auto began = std::chrono::steady_clock::now();
    const std::string folder = canonicalRoot(root);
    std::optional<Record> known;
    if (!distrust) {
        known = held && held->root == folder ? held : read(record, folder);
    }
    if (known && known->fingerprint == assetStamps(root, stop)) {
        log::info("Native assets unchanged since their last check ({:.2f} s)", secondsSince(began));
        return *known;
    }
    auto hashed = hashing(root, stop);
    if (stop.stop_requested()) {
        throw std::runtime_error("Asset check cancelled");
    }
    Record next{folder, std::move(hashed.stamps), std::move(hashed.digest)};
    write(record, next);
    log::info("Native assets hashed ({:.2f} s)", secondsSince(began));
    return next;
}
std::optional<NativeTreeCheck::Record> NativeTreeCheck::read(const std::filesystem::path& file,
                                                             const std::string& root) {
    std::error_code missing;
    if (file.empty() || !std::filesystem::is_regular_file(file, missing)) {
        return std::nullopt;
    }
    try {
        const auto json = Json::parse(readTextFile(file));
        if (json.value("format", std::string{}) != kNativeTreeFormat ||
            json.value("stamps", std::string{}) != kNativeStampsFormat ||
            json.value("root", std::string{}) != root) {
            return std::nullopt;
        }
        Record found{root, json.at("fingerprint").get<std::string>(),
                     json.at("digest").get<std::string>()};
        if (!isDigest(found.fingerprint) || !isDigest(found.digest)) {
            return std::nullopt;
        }
        return found;
    } catch (const std::exception& error) {
        log::warn("Native asset record {} unreadable; checking every file: {}", paths::utf8(file),
                  error.what());
        return std::nullopt;
    }
}
void NativeTreeCheck::write(const std::filesystem::path& file, const Record& record) {
    if (file.empty()) {
        return;
    }
    try {
        const Json json{{"format", std::string(kNativeTreeFormat)},
                        {"stamps", std::string(kNativeStampsFormat)},
                        {"root", record.root},
                        {"fingerprint", record.fingerprint},
                        {"digest", record.digest}};
        if (file.has_parent_path()) {
            std::filesystem::create_directories(file.parent_path());
        }
        replaceTextFile(file, json.dump(2) + "\n");
    } catch (const std::exception& error) {
        log::warn("Native asset record {} not saved; kept for this run: {}", paths::utf8(file),
                  error.what());
    }
}
} // namespace gdl::game
