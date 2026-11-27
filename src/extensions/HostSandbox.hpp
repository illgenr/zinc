#pragma once

// OS-level defence in depth for the extension helper (plan/gambit-scheme.md, phase 2). The
// interpreter sandbox is the first wall; these are the second, in case it has a hole.
//
//  * isolateStdio(): the protocol frames travel on private duplicates of the original stdin and
//    stdout. fd 0 then points at the null device and fd 1 at stderr, so nothing a runtime or a
//    stray printf writes to "stdout" can corrupt a frame, and nothing can read the request
//    channel.
//  * applyOsSandbox(): Linux Landlock. After it, the process can open no file, bind or connect
//    over TCP, and (ABI 6) signal other processes or connect to abstract UNIX sockets. Files
//    already open stay usable. Other platforms: not implemented (see RUNTIME_FINDINGS.md).

#include <QString>

#include <cstdio>

namespace zinc::extensions {

struct FrameChannels {
    std::FILE* in = nullptr;   // request frames
    std::FILE* out = nullptr;  // reply frames
    int inFd = -1;
    int outFd = -1;
};

// Call once, first thing in main(), before any runtime is set up. On failure the channels fall
// back to stdin and stdout.
FrameChannels isolateStdio();

struct SandboxResult {
    bool applied = false;
    int abi = 0;      // Landlock ABI version of the kernel, 0 when unavailable
    QString detail;   // why it was not applied, or what was restricted
};

// The helper's address-space cap in MiB: ZINC_EXTENSION_MEMORY_MB (at least 64), default 1024.
// host_main applies it as RLIMIT_AS (Linux); the Gambit runtime derives its heap ceiling from it.
long long memoryLimitMb();

// The heap ceiling to give a runtime whose address space is capped at `limitMb`: half of the
// cap (at least 32 MiB), leaving room for the C++ side, Qt, the output buffers and the part of
// the collector's address space that the ceiling does not count. Measured: 40 of 40 runs of an
// unbounded allocation loop end in "Heap overflow" at caps from 128 MiB to 2 GiB (one timeout
// at 2 GiB, which only reached the 20 s limit).
unsigned long long heapCeilingBytes(long long limitMb);

// True when ZINC_EXTENSION_NO_SANDBOX is set to a value other than "" or "0".
bool sandboxDisabledByEnvironment();

// Applies the sandbox unless disabled by the environment. Never fails the helper: when the OS
// cannot enforce it, applied is false and detail says why.
SandboxResult applyOsSandbox();

// The Landlock handled-rights masks for a kernel ABI version, exposed for tests.
struct LandlockMasks {
    unsigned long long fs = 0;
    unsigned long long net = 0;
    unsigned long long scoped = 0;
    unsigned attrSize = 0;  // bytes of struct landlock_ruleset_attr the kernel understands
};
LandlockMasks landlockMasksForAbi(int abi);

}  // namespace zinc::extensions
