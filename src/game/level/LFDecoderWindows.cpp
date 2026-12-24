#include "game/level/LFDecoder.h"

#include <bit>
#include <array>
#include <memory>
#include <vector>

#include "engine/platform/Paths.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#include <userenv.h>

namespace gdl::game {
namespace fs = std::filesystem;

namespace {
struct Close {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, Close>;

struct Attributes {
    Attributes() = default;
    Attributes(const Attributes&) = delete;
    Attributes& operator=(const Attributes&) = delete;

    std::vector<u8> bytes;
    LPPROC_THREAD_ATTRIBUTE_LIST list = nullptr;
    ~Attributes() {
        if (list) {
            DeleteProcThreadAttributeList(list);
        }
    }
    bool init() {
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 4, 0, &size);
        bytes.resize(size);
        auto* block = std::bit_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(bytes.data());
        if (InitializeProcThreadAttributeList(block, 4, 0, &size) == 0) {
            return false;
        }
        list = block;
        return true;
    }
    bool inherit(std::vector<HANDLE>& values) {
        const auto handles = std::as_writable_bytes(std::span{values});
        return UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                         handles.data(), handles.size(), nullptr, nullptr) != FALSE;
    }
    template <class T> bool add(DWORD_PTR attribute, T& data) {
        return UpdateProcThreadAttribute(list, 0, attribute, &data, sizeof(data), nullptr,
                                         nullptr) != FALSE;
    }
};
}

LFDecoder::~LFDecoder() {
    if (m_sid) {
        FreeSid(m_sid);
        DeleteAppContainerProfile(m_profile.c_str());
    }
    if (!m_executable.empty()) {
        std::error_code error;
        fs::remove(m_executable, error);
    }
}

bool LFDecoder::prepare(const fs::path& scratch) {
    // Give the disposable capability-free identity RX on this copy of the trusted
    // decoder only. No ACLs change on the program, installation or player files.
    m_profile = L"GDL.LF." + std::to_wstring(GetCurrentProcessId()) + L"." +
                       std::to_wstring(GetTickCount64());
    if (FAILED(CreateAppContainerProfile(m_profile.c_str(), L"Gauntlet import",
                                         L"Temporary campaign decoder", nullptr, 0, &m_sid))) {
        return false;
    }
    const auto target = scratch / "decoder.exe";
    std::error_code error;
    if (!fs::copy_file(paths::executableDirectory() / "lfdecode.exe", target, error)) {
        return false;
    }
    m_executable = target;
    EXPLICIT_ACCESSW access{};
    // FILE_GENERIC_READ already includes the standard rights, attributes and
    // synchronization bits shared with FILE_GENERIC_EXECUTE.
    access.grfAccessPermissions = FILE_GENERIC_READ | FILE_EXECUTE;
    access.grfAccessMode = GRANT_ACCESS;
    access.Trustee.TrusteeForm = TRUSTEE_IS_SID;
    access.Trustee.ptstrName = static_cast<LPWSTR>(m_sid);
    PACL previous = nullptr;
    PSECURITY_DESCRIPTOR descriptor = nullptr;
    if (GetNamedSecurityInfoW(target.c_str(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                              nullptr, nullptr, &previous, nullptr, &descriptor) !=
        ERROR_SUCCESS) {
        return false;
    }
    auto mutableName = m_executable.wstring();
    PACL acl = nullptr;
    const bool ok = SetEntriesInAclW(1, &access, previous, &acl) == ERROR_SUCCESS &&
                    SetNamedSecurityInfoW(mutableName.data(),
                                         SE_FILE_OBJECT, DACL_SECURITY_INFORMATION,
                                         nullptr, nullptr, acl, nullptr) == ERROR_SUCCESS;
    LocalFree(acl);
    LocalFree(descriptor);
    return ok;
}

std::string LFDecoder::run(unsigned role, u32 index, std::span<const fs::path> files,
                           unsigned& result) {
    std::wstring args = L"lfdecode " + std::to_wstring(role) + L" " + std::to_wstring(index);
    std::vector<Handle> handles(files.size());
    std::vector<HANDLE> inherited;
    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    for (usize i = 0; i < files.size(); ++i) {
        if (files[i].empty()) {
            args += L" 0";
            continue;
        }
        auto* h = CreateFileW(files[i].c_str(), GENERIC_READ, FILE_SHARE_READ, &inherit,
                             OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            return "Cannot open a read-only decoder input";
        }
        handles[i].reset(h);
        inherited.push_back(h);
        args += L" " + std::to_wstring(std::bit_cast<uintptr_t>(h));
    }
    const Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    auto& basic = limits.BasicLimitInformation;
    basic.LimitFlags = JOB_OBJECT_LIMIT_PROCESS_MEMORY | JOB_OBJECT_LIMIT_ACTIVE_PROCESS |
                       JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_TIME;
    basic.ActiveProcessLimit = 1;
    basic.PerProcessUserTimeLimit.QuadPart = 30LL * 10'000'000;
    limits.ProcessMemoryLimit = 1024ULL * 1024 * 1024;
    if (!job || (SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation,
                                          &limits, sizeof(limits)) == 0)) {
        return "Decoder job isolation unavailable";
    }
    SECURITY_CAPABILITIES capabilities{};
    capabilities.AppContainerSid = m_sid;
    DWORD restrictPackages = PROCESS_CREATION_ALL_APPLICATION_PACKAGES_OPT_OUT;
    DWORD64 policy = PROCESS_CREATION_MITIGATION_POLICY_PROHIBIT_DYNAMIC_CODE_ALWAYS_ON |
                     PROCESS_CREATION_MITIGATION_POLICY_WIN32K_SYSTEM_CALL_DISABLE_ALWAYS_ON;
    Attributes attributes;
    if (!attributes.init() ||
        !attributes.add(PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES, capabilities) ||
        !attributes.add(PROC_THREAD_ATTRIBUTE_ALL_APPLICATION_PACKAGES_POLICY, restrictPackages) ||
        !attributes.inherit(inherited) ||
        !attributes.add(PROC_THREAD_ATTRIBUTE_MITIGATION_POLICY, policy)) {
        return "Required Windows decoder restrictions unavailable";
    }
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = attributes.list;
    PROCESS_INFORMATION info{};
    std::array<wchar_t, MAX_PATH> system{};
    const auto length = GetWindowsDirectoryW(system.data(), MAX_PATH);
    if (length == 0 || length >= system.size()) {
        return "Missing system directory for decoder";
    }
    // Windows requires these names to construct a lowbox environment. Never
    // inherit the game's environment or point the child at the user's profile.
    const auto root = m_executable.parent_path().wstring();
    auto environment = std::wstring(L"APPDATA=") + root + L'\0' +
        L"LOCALAPPDATA=" + root + L'\0' + L"SystemRoot=" + system.data() + L'\0' +
        L"TEMP=" + root + L'\0' + L"TMP=" + root + L'\0' + L"USERPROFILE=" + root + L'\0';
    if (CreateProcessW(m_executable.c_str(), args.data(), nullptr, nullptr, TRUE,
                        EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT |
                            CREATE_NO_WINDOW | CREATE_SUSPENDED,
                        environment.data(), system.data(), &start.StartupInfo, &info) == 0) {
        return "Cannot start isolated decoder (" + std::to_string(GetLastError()) + ")";
    }
    const Handle process(info.hProcess);
    const Handle thread(info.hThread);
    if ((AssignProcessToJobObject(job.get(), process.get()) == 0) ||
        (SetProcessWorkingSetSizeEx(process.get(), SIZE_T{128} * 1024, limits.ProcessMemoryLimit,
                                    QUOTA_LIMITS_HARDWS_MAX_ENABLE) == 0) ||
        ResumeThread(thread.get()) == static_cast<DWORD>(-1)) {
        const auto error = GetLastError();
        TerminateProcess(process.get(), 1);
        return "Cannot confine decoder (" + std::to_string(error) + ")";
    }
    DWORD code = 1;
    if (WaitForSingleObject(process.get(), 60'000) != WAIT_OBJECT_0 ||
        (GetExitCodeProcess(process.get(), &code) == 0)) {
        TerminateJobObject(job.get(), 1);
        return "Decoder timed out or failed";
    }
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
    if (QueryInformationJobObject(job.get(), JobObjectBasicAccountingInformation,
                                   &accounting, sizeof(accounting), nullptr) == 0) {
        return "Decoder CPU accounting unavailable";
    }
    const auto cpu = static_cast<u64>(accounting.TotalUserTime.QuadPart) +
                     static_cast<u64>(accounting.TotalKernelTime.QuadPart);
    if (cpu > 30ULL * 10'000'000 || cpu > m_remainingCpu) {
        return "Decoder CPU budget exhausted";
    }
    m_remainingCpu -= cpu;
    result = code;
    return {};
}

}
