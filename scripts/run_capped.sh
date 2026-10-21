#!/usr/bin/env bash
# Runs a command under a hard memory cap so a leaking test binary is killed instead of
# driving the machine into swap. The cap covers the command and all of its children
# (so `ctest` works too).
#
#   scripts/run_capped.sh ./build-tests/zinc_qml_tests -# "[#test_page_tree_model]"
#   ZINC_MEM_MAX=8G scripts/run_capped.sh ctest --test-dir ./build-tests --output-on-failure
#
# ZINC_MEM_MAX: memory limit (default 4G). Swap is disabled inside the cap so the kernel
# kills the process at the limit rather than paging. Exit status 137 means it was killed.
set -euo pipefail

if [[ $# -eq 0 ]]; then
    echo "usage: $0 <command> [args...]" >&2
    exit 2
fi

mem_max="${ZINC_MEM_MAX:-4G}"

# Linux with a systemd user session: a transient cgroup scope enforces the limit on RSS.
if command -v systemd-run >/dev/null 2>&1 && systemctl --user show-environment >/dev/null 2>&1; then
    set +e
    systemd-run --user --scope --quiet \
        -p MemoryMax="$mem_max" -p MemorySwapMax=0 \
        "$@"
    status=$?
    set -e
    if [[ $status -eq 137 ]]; then
        echo "run_capped: killed after exceeding the $mem_max memory cap (ZINC_MEM_MAX)" >&2
    fi
    exit $status
fi

# Fallback (no systemd, e.g. macOS or containers): cap virtual memory. This is looser than a
# cgroup limit, since Qt reserves far more address space than it uses, so allow 4x the cap.
to_kib() {
    local value="$1" number unit
    number="${value%[KkMmGg]}"
    unit="${value:${#number}}"
    case "$unit" in
        K|k) echo "$number" ;;
        M|m) echo $((number * 1024)) ;;
        G|g) echo $((number * 1024 * 1024)) ;;
        *) echo $((number / 1024)) ;;
    esac
}
echo "run_capped: systemd user session unavailable; falling back to ulimit -v" >&2
ulimit -v $(( $(to_kib "$mem_max") * 4 ))
exec "$@"
