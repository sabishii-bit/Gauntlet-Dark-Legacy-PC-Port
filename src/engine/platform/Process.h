#pragma once

#include <chrono>
#include <filesystem>
#include <string>
#include <vector>

#include "engine/core/Expected.h"
#include "engine/core/SpecialMembers.h"
#include "engine/core/Types.h"

namespace gdl::process {

/** A program to start apart from this one. */
struct DetachedProgram {
    std::filesystem::path executable;       ///< absolute
    std::vector<std::string> arguments;     ///< UTF-8, without the program's own name
    std::filesystem::path workingDirectory; ///< empty: this process's own
};

/** A program started apart from this one: its id, and whether it has ended yet. The handle
 * (Windows) or child id (Linux) is released when this goes, which never ends the program. One
 * moved from names no program and counts as ended. */
class DetachedProcess {
public:
    GDL_NON_COPYABLE(DetachedProcess);
    DetachedProcess(DetachedProcess&& other) noexcept;
    DetachedProcess& operator=(DetachedProcess&& other) noexcept;
    ~DetachedProcess();

    /** The program's process id. */
    u32 id() const { return m_id; }
    /** Whether the program ended within `wait`, waiting no longer than that. */
    bool endedWithin(std::chrono::milliseconds wait);
    /** Lets the program bring a window of its own to the front as this process may, which a
     * program is let do only once it has begun to run: until then the system knows it as no
     * program that may have windows, and refuses. Gives whether the system granted it; a refusal
     * is logged and costs the program only its place in front. Elsewhere there is nothing to
     * grant, and nothing is. */
    bool allowForeground();

private:
    friend Expected<DetachedProcess, std::string> startDetached(const DetachedProgram& program);

    DetachedProcess(u32 processId, void* processHandle)
        : m_id(processId), m_handle(processHandle) {}

    /** Lets go of the program: closes its handle, or reaps it when it has already ended. */
    void release() noexcept;

    u32 m_id = 0;
    void* m_handle = nullptr; ///< the process's handle on Windows; none elsewhere
    bool m_ended = false;
};

/** Starts `program` in a process group (Windows) or session (Linux) of its own, with no console
 * window, inheriting nothing beyond the three standard streams, and returns without waiting for
 * it to end. Gives the program, or what the system refused. On Windows only a program, an `.exe`,
 * is started: the command interpreter runs any other file, and reads its arguments by rules of
 * its own. */
Expected<DetachedProcess, std::string> startDetached(const DetachedProgram& program);

/** This process's id. */
u32 currentId();

} // namespace gdl::process
