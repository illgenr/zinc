#pragma once

// Helper process containment: every helper (REPL or one-shot) runs in its own process group
// (Unix) or a kill-on-close Job Object (Windows), so whatever user Scheme code spawns
// (shell-command, open-process, background jobs) dies with the helper's session.
//
// Usage: ProcessGroup::configure(process) before QProcess::start(); ProcessGroup::attach(process)
// right after start(); keep the returned handle until teardown. teardownAsync() ends the group
// without blocking the caller.
//
// Unix: configure() makes the child call setpgid(0, 0) before exec, so the group id is the
// helper's pid and the group outlives the helper while any child lives. Signals go to the group
// (killpg). The group id is only unambiguous while a member lives; teardown sends SIGKILL only
// when the group still has members.
// Windows: attach() creates a Job Object with JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE and assigns
// the helper to it. There is a small window between CreateProcess and the assignment in which
// the helper could spawn a child outside the job; the helper spawns nothing before it has read
// its first request, and the app sends requests only after the ready frame, which is after
// attach(), so the race is not reachable. (CREATE_SUSPENDED would close it entirely but Qt
// does not expose the thread handle.) Windows has no graceful group signal: terminate() and
// kill() both end the job at once. Closing the last handle also kills the job.

#include <QtGlobal>

#include <memory>

class QProcess;

namespace zinc::extensions {

class ProcessGroup {
public:
    ProcessGroup() = default;

    static void configure(QProcess& process);
    // The group of a started process; invalid when the process has not started (no pid yet).
    static ProcessGroup attach(const QProcess& process);

    bool isValid() const { return static_cast<bool>(impl_); }
    // Unix: the group id; Windows: 0.
    qint64 id() const;
    // True while any process of the group exists (zombies of the group count until reaped).
    bool anyAlive() const;
    void terminate() const;  // SIGTERM to the group; Windows: TerminateJobObject
    void kill() const;       // SIGKILL to the group; Windows: TerminateJobObject

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

// Ends `group` and `process` without blocking: terminate the group, poll every 25 ms, and after
// `graceMs` kill what is left; `process` is deleted once it has finished and the group is gone.
// With no QCoreApplication, or when the process never started, it kills and deletes at once.
// Takes ownership of `process` (it must have no parent).
void teardownAsync(QProcess* process, const ProcessGroup& group, int graceMs);

// Kills the group and the process and waits briefly for the process to exit (destructors).
void teardownNow(QProcess* process, const ProcessGroup& group);

}  // namespace zinc::extensions
