#include "extensions/ProcessGroup.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QObject>
#include <QProcess>
#include <QTimer>

#if defined(Q_OS_WIN)
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace zinc::extensions {

#if defined(Q_OS_WIN)

struct ProcessGroup::Impl {
    HANDLE job = nullptr;
    ~Impl() {
        if (job) {
            CloseHandle(job);  // KILL_ON_JOB_CLOSE ends any remaining member
        }
    }
};

void ProcessGroup::configure(QProcess&) {}

ProcessGroup ProcessGroup::attach(const QProcess& process) {
    ProcessGroup group;
    const qint64 pid = process.processId();
    if (pid <= 0) {
        return group;
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (!job) {
        return group;
    }
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    HANDLE handle = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
    if (!SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)
        || !handle || !AssignProcessToJobObject(job, handle)) {
        if (handle) {
            CloseHandle(handle);
        }
        CloseHandle(job);
        return group;
    }
    CloseHandle(handle);
    group.impl_ = std::make_shared<Impl>();
    group.impl_->job = job;
    return group;
}

qint64 ProcessGroup::id() const {
    return 0;
}

bool ProcessGroup::anyAlive() const {
    if (!impl_) {
        return false;
    }
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info = {};
    if (!QueryInformationJobObject(impl_->job, JobObjectBasicAccountingInformation, &info,
                                   sizeof info, nullptr)) {
        return false;
    }
    return info.ActiveProcesses > 0;
}

void ProcessGroup::terminate() const {
    kill();
}

void ProcessGroup::kill() const {
    if (impl_) {
        TerminateJobObject(impl_->job, 1);
    }
}

#else

struct ProcessGroup::Impl {
    pid_t pgid = 0;
};

void ProcessGroup::configure(QProcess& process) {
    // Runs in the child between fork and exec: setpgid is async-signal-safe.
    process.setChildProcessModifier([] { ::setpgid(0, 0); });
}

ProcessGroup ProcessGroup::attach(const QProcess& process) {
    ProcessGroup group;
    const qint64 pid = process.processId();
    if (pid > 0) {
        group.impl_ = std::make_shared<Impl>();
        group.impl_->pgid = static_cast<pid_t>(pid);
    }
    return group;
}

qint64 ProcessGroup::id() const {
    return impl_ ? impl_->pgid : 0;
}

bool ProcessGroup::anyAlive() const {
    if (!impl_) {
        return false;
    }
    return ::killpg(impl_->pgid, 0) == 0 || errno == EPERM;
}

void ProcessGroup::terminate() const {
    if (impl_) {
        ::killpg(impl_->pgid, SIGTERM);
    }
}

void ProcessGroup::kill() const {
    if (impl_) {
        ::killpg(impl_->pgid, SIGKILL);
    }
}

#endif

namespace {

// Owns a dying process until it and its group are gone. Parented to the application so a
// quit kills whatever is left instead of leaking it.
class Reaper : public QObject {
public:
    Reaper(QProcess* process, ProcessGroup group, int graceMs, QObject* parent)
        : QObject(parent), process_(process), group_(std::move(group)), graceMs_(graceMs) {
        process_->setParent(this);
        clock_.start();
        timer_.setInterval(25);
        connect(&timer_, &QTimer::timeout, this, [this] { poll(); });
        group_.terminate();
        if (process_->state() != QProcess::NotRunning && !group_.isValid()) {
            process_->terminate();
        }
        timer_.start();
    }

    ~Reaper() override {
        group_.kill();
        if (process_->state() != QProcess::NotRunning) {
            process_->kill();
            process_->waitForFinished(1000);
        }
    }

private:
    void poll() {
        const bool processGone = process_->state() == QProcess::NotRunning;
        const bool groupGone = !group_.anyAlive();
        if (processGone && groupGone) {
            timer_.stop();
            deleteLater();
            return;
        }
        if (clock_.elapsed() >= graceMs_) {
            group_.kill();
            if (!processGone) {
                process_->kill();
            }
            if (clock_.elapsed() >= graceMs_ + 5000) {
                timer_.stop();  // unkillable; give up, the destructor will not block long
                deleteLater();
            }
        }
    }

    QProcess* process_;
    ProcessGroup group_;
    int graceMs_;
    QElapsedTimer clock_;
    QTimer timer_;
};

}  // namespace

void teardownAsync(QProcess* process, const ProcessGroup& group, int graceMs) {
    if (!process) {
        return;
    }
    process->disconnect();
    QCoreApplication* app = QCoreApplication::instance();
    if (!app) {
        teardownNow(process, group);
        return;
    }
    new Reaper(process, group, std::max(0, graceMs), app);
}

void teardownNow(QProcess* process, const ProcessGroup& group) {
    group.kill();
    if (!process) {
        return;
    }
    process->disconnect();
    if (process->state() != QProcess::NotRunning) {
        process->kill();
        process->waitForFinished(1000);
    }
    delete process;
}

}  // namespace zinc::extensions
