#!/usr/bin/env python3
"""Benchmark zinc-extension-host helpers (Biwa, Gambit) over the real frame protocol.

  scripts/run_capped.sh python3 -I scripts/bench_extension_hosts.py \
      --host build/build-gambit/bin/zinc-extension-host \
      --host build/build-gambit/bin/zinc-extension-host-gambit

Cold runs: spawn the helper, send one `run` frame (ExtensionProtocol.hpp), read one response;
wall time is spawn to response, median of --runs (a run over 5 s is not repeated).
Warm runs: `--repl` helper (ReplProtocol.hpp); a priming eval gives cold REPL startup, then the
workload is evaluated twice in the same process.
Peak RSS: each child is reaped with os.wait4(), whose rusage is that child's own ru_maxrss
(RUSAGE_CHILDREN is a running maximum over all children, so it cannot give per-spawn values;
/usr/bin/time is not assumed to exist). The value includes the helper's startup footprint.
Inputs are generated from a fixed seed and every result is checked. Timeouts and errors are
reported as such. Prints a Markdown table. The helper's address-space cap is its default
(1 GiB) unless --memory-mb sets ZINC_EXTENSION_MEMORY_MB.
"""
import argparse, json, os, random, select, statistics, struct, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
FIX = os.path.join(ROOT, "tests/extensions/fixtures/packages")
MAX_TIMEOUT_MS = 60000
RUN_CAPS = ["selection.read", "selection.replace"]


def read_text(path):
    with open(path, encoding="utf-8") as f:
        return f.read()


def frame(obj):
    data = json.dumps(obj, separators=(",", ":")).encode()
    return struct.pack(">I", len(data)) + data


class Child:
    def __init__(self, host, args, env):
        self.t0 = time.monotonic()
        self.p = subprocess.Popen([host] + args, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, env=env)
        self.rss_kb = None
        self.status = None

    def send(self, obj):
        try:
            self.p.stdin.write(frame(obj))
            self.p.stdin.flush()
        except (BrokenPipeError, OSError):
            pass

    def _read(self, n, deadline):
        buf = b""
        fd = self.p.stdout.fileno()
        while len(buf) < n:
            left = deadline - time.monotonic()
            if left <= 0:
                raise TimeoutError
            if not select.select([fd], [], [], left)[0]:
                raise TimeoutError
            chunk = os.read(fd, n - len(buf))
            if not chunk:
                raise EOFError
            buf += chunk
        return buf

    def recv(self, wall_s):
        deadline = time.monotonic() + wall_s
        n = struct.unpack(">I", self._read(4, deadline))[0]
        return json.loads(self._read(n, deadline))

    def finish(self):
        try:
            self.p.stdin.close()
        except (OSError, ValueError):
            pass
        deadline = time.monotonic() + 3
        while True:
            pid, st, ru = os.wait4(self.p.pid, os.WNOHANG)
            if pid:
                break
            if time.monotonic() > deadline:
                self.p.kill()
                pid, st, ru = os.wait4(self.p.pid, 0)
                break
            time.sleep(0.005)
        self.p.returncode = 0  # reaped by us
        self.p.stdout.close()
        self.rss_kb = ru.ru_maxrss
        self.status = st


def env_for(args):
    env = dict(os.environ)
    if args.memory_mb:
        env["ZINC_EXTENSION_MEMORY_MB"] = str(args.memory_mb)
    return env


def describe(resp):
    if resp.get("ok"):
        return None
    e = resp.get("error", {})
    return "%s: %s" % (e.get("code"), (e.get("message") or "")[:60])


def one_shot(host, args, source, selection, check, timeout_ms):
    """Returns (seconds or None, rss_kb, note). note is 'ok' or a failure description."""
    req = {"protocol": 1, "type": "run", "apiVersion": 1, "package": "bench", "entry": "main.scm",
           "source": source, "command": "run", "capabilities": RUN_CAPS,
           "input": {"command": "run", "selection": selection}, "timeoutMs": timeout_ms}
    c = Child(host, [], env_for(args))
    c.send(req)
    c.p.stdin.close()  # the one-shot helper's fread waits for a full chunk or EOF (as the app does)
    note, secs = "ok", None
    try:
        resp = c.recv(timeout_ms / 1000 + 5)
        secs = time.monotonic() - c.t0
        err = describe(resp)
        if err:
            note = "timeout" if err.startswith("timeout") else err
        else:
            res = resp["result"]
            if not check(res.get("text", "")):
                note = "WRONG RESULT"
    except TimeoutError:
        note = "timeout (wall)"
        c.p.kill()
    except EOFError:
        note = "helper died"
    c.finish()
    if note == "helper died" and c.status is not None and os.WIFSIGNALED(c.status):
        note = "helper killed by signal %d (memory cap?)" % os.WTERMSIG(c.status)
    return (secs if note == "ok" else None), c.rss_kb, note


def cold(host, args, wl):
    times, rss, note = [], [], "ok"
    for i in range(args.runs):
        s, r, n = one_shot(host, args, wl["source"], wl["selection"], wl["check"], MAX_TIMEOUT_MS)
        rss.append(r)
        if n != "ok":
            return None, max(rss), n
        times.append(s)
        if s > 5:
            break
    return statistics.median(times), max(rss), "ok"


def repl(host, args, setup, expr, check, timeout_ms=MAX_TIMEOUT_MS):
    """Prime, run setup, then evaluate expr twice. Returns dict."""
    c = Child(host, ["--repl"], env_for(args))
    out = {"startup": None, "first": None, "second": None, "rss": None, "note": "ok"}
    n = 0

    def ev(src):
        nonlocal n
        n += 1
        t = time.monotonic()
        c.send({"protocol": 1, "op": "eval", "id": n, "source": src, "timeoutMs": timeout_ms})
        r = c.recv(timeout_ms / 1000 + 5)
        return time.monotonic() - t, r

    try:
        _, r = ev("1")
        out["startup"] = time.monotonic() - c.t0
        for s in setup:
            _, r = ev(s)
            if not r.get("ok"):
                raise RuntimeError(describe(r))
        for key in ("first", "second"):
            dt, r = ev(expr)
            if not r.get("ok"):
                out["note"] = describe(r)
                break
            if not check(r.get("value", "")):
                out["note"] = "WRONG RESULT %r" % r.get("value")
                break
            out[key] = dt
    except TimeoutError:
        out["note"] = "timeout (wall)"
        c.p.kill()
    except (EOFError, RuntimeError) as e:
        out["note"] = "failed: %s" % (e or "helper died")
    c.finish()
    out["rss"] = c.rss_kb
    return out


def persistent(host, args):
    c = Child(host, ["--repl"], env_for(args))
    ok, why = False, ""
    try:
        vals = []
        for i, src in enumerate(["(define x 41)", "(+ x 1)"], 1):
            c.send({"protocol": 1, "op": "eval", "id": i, "source": src, "timeoutMs": 10000})
            vals.append(c.recv(15))
        ok = vals[1].get("ok") and vals[1].get("value") == "42"
        why = json.dumps(vals[1].get("value", vals[1].get("error")))
    except (TimeoutError, EOFError) as e:
        why = type(e).__name__
    c.finish()
    return ok, why


def make_workloads(sizes):
    rnd = random.Random(20261127)
    letters = "abcdefghijklmnopqrstuvwxyz"
    sort_src = read_text(os.path.join(FIX, "sort-lines/main.scm"))
    count_src = read_text(os.path.join(FIX, "word-count/main.scm"))
    # The fixtures register commands by id; the bench sends command "run".
    sort_src = sort_src.replace('(define-command "sort"', '(define-command "run"')
    count_src = count_src.replace('(define-command "count"', '(define-command "run"')

    lines = ["".join(rnd.choice(letters) for _ in range(rnd.randint(6, 36))) for _ in range(44000)]
    sort_in = "\n".join(lines) + "\n"
    sort_exp = "\n".join(sorted(lines)) + "\n"

    def text_of(nbytes):
        parts, total = [], 0
        while total < nbytes:
            w = "".join(rnd.choice(letters) for _ in range(rnd.randint(1, 8)))
            sep = rnd.choice([" ", " ", "\n", "\t"])
            parts.append(w + sep)
            total += len(w) + 1
        s = "".join(parts)
        return s

    wls = [dict(name="trivial command", source='(define-command "run" (lambda () (message "hi")))',
                selection="", check=lambda t: t == "hi"),
           dict(name="sort-lines, 44 000 lines (%d KiB)" % (len(sort_in) // 1024), source=sort_src,
                selection=sort_in, check=lambda t: t == sort_exp)]
    for label, nb in (("44 KiB", 44 * 1024), ("64 KiB", 64 * 1024), ("1 MiB", 1000000)):
        s = text_of(nb)
        n = len(s.split())
        wls.append(dict(name="word-count char loop, %s" % label, source=count_src, selection=s,
                        check=(lambda n: lambda t: t == "%d words" % n)(n)))

    def loop(n):
        return ('(define (lp i) (if (= i %d) i (lp (+ i 1))))'
                '(define-command "run" (lambda () (message (number->string (lp 0)))))' % n)

    for n in (100000, 10000000):
        wls.append(dict(name="tail-recursive loop, %s iterations" % format(n, ","), source=loop(n),
                        selection="", check=(lambda n: lambda t: t == str(n))(n)))
    wls.append(dict(name="(length (iota 10000000))",
                    source='(define-command "run" (lambda () (message (number->string (length (iota 10000000))))))',
                    selection="", check=lambda t: t == "10000000"))
    return wls


COUNT_DEFS = read_text(os.path.join(FIX, "word-count/main.scm")).split("(define-command")[0]


def repl_workloads():
    loop = "(define (lp i) (if (= i %d) i (lp (+ i 1))))"
    return [
        ("tail loop 100 000", [loop % 100000], "(lp 0)", lambda v: v == "100000"),
        ("char loop 44 KiB", [COUNT_DEFS, "(define txt (make-string 45056 #\\a))"],
         "(count-words txt)", lambda v: v == "1"),
    ]


def fmt_t(s, note):
    if s is None:
        return note
    return "%d ms" % round(s * 1000) if s < 10 else "%.1f s" % s


def fmt_m(kb):
    return "%d MB" % round(kb / 1024) if kb else "-"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--host", action="append", required=True, help="helper executable (repeatable)")
    ap.add_argument("--runs", type=int, default=5, help="cold runs per workload (median)")
    ap.add_argument("--memory-mb", type=int, default=0, help="ZINC_EXTENSION_MEMORY_MB for the helpers")
    ap.add_argument("--only", help="substring filter on workload names")
    args = ap.parse_args()
    hosts = [os.path.abspath(h) for h in args.host]
    names = [os.path.basename(h) for h in hosts]
    wls = [w for w in make_workloads(None) if not args.only or args.only in w["name"]]

    print("Cold one-shot (wall time spawn to response, median of up to %d; peak RSS of the child)\n" % args.runs)
    print("| Workload | " + " | ".join("%s time | %s RSS" % (n, n) for n in names) + " |")
    print("| --- |" + " --- | --- |" * len(names))
    for wl in wls:
        cells = []
        for h in hosts:
            s, rss, note = cold(h, args, wl)
            cells += [fmt_t(s, note), fmt_m(rss)]
        print("| %s | %s |" % (wl["name"], " | ".join(cells)), flush=True)

    print("\nREPL (`--repl`): startup = spawn to first reply; eval 1 and eval 2 are the same expression\n")
    print("| Workload | " + " | ".join("%s startup / eval 1 / eval 2 / RSS" % n for n in names) + " |")
    print("| --- |" + " --- |" * len(names))
    for name, setup, expr, check in repl_workloads():
        cells = []
        for h in hosts:
            r = repl(h, args, setup, expr, check)
            if r["note"] != "ok":
                cells.append("%s (startup %s)" % (r["note"], fmt_t(r["startup"], "-")))
            else:
                cells.append("%s / %s / %s / %s" % (fmt_t(r["startup"], "-"), fmt_t(r["first"], "-"),
                                                      fmt_t(r["second"], "-"), fmt_m(r["rss"])))
        print("| %s | %s |" % (name, " | ".join(cells)), flush=True)
    cells = []
    for h in hosts:
        ok, why = persistent(h, args)
        cells.append(("pass " if ok else "FAIL ") + why)
    print("| persistent cell `(define x 41)` then `(+ x 1)` | %s |" % " | ".join(cells))


if __name__ == "__main__":
    sys.exit(main())
