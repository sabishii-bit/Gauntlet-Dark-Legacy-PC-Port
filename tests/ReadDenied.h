#pragma once

#include <filesystem>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <cstdio>
#include <memory>

#include <share.h>
#endif

#include "engine/core/SpecialMembers.h"

namespace gdl::test {

/** Keeps this process from reading the file at a path while it lives: on Windows by holding it
 * open with no sharing, elsewhere by taking every permission from it. The owner's permissions
 * are given back as it goes. */
class ReadDenied {
public:
    explicit ReadDenied(std::filesystem::path path) : m_path(std::move(path)) {
#ifdef _WIN32
        m_holder.reset(_wfsopen(m_path.c_str(), L"rb", _SH_DENYRW));
#else
        std::filesystem::permissions(m_path, std::filesystem::perms::none);
#endif
    }
    ~ReadDenied() {
        std::error_code ignored; // the scratch folder goes at exit either way
        std::filesystem::permissions(m_path, std::filesystem::perms::owner_all, ignored);
    }
    GDL_NON_COPYABLE_NON_MOVABLE(ReadDenied);

private:
    std::filesystem::path m_path;
#ifdef _WIN32
    struct FileCloser {
        void operator()(std::FILE* file) const { std::fclose(file); }
    };

    std::unique_ptr<std::FILE, FileCloser> m_holder;
#endif
};

} // namespace gdl::test
