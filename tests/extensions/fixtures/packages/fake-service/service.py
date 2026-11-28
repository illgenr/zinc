#!/usr/bin/env python3
"""Reference language service for Zinc's language service protocol v1 (docs/language-service-protocol.md).

Completions echo the document: the first word of the code is returned as "svc-<word>", so a test
can tell the documents of two cells apart. Hover answers the word at the cursor.

Everything it receives is appended to $ZINC_SERVICE_STATE_DIR/log.jsonl, and the environment Zinc
gave it is written to env.json there. ZINC_FAKE_SERVICE_MODE injects faults (tests only):
  no-hello, garbage-hello, wrong-service, wrong-protocol, exit-at-start, crash-on-query, silent,
  malformed, malformed-once, non-json, huge-frame, delay (ZINC_FAKE_SERVICE_DELAY_MS), late-reply
"""
import json
import os
import re
import struct
import sys
import time

MODE = os.environ.get("ZINC_FAKE_SERVICE_MODE", "")
STATE = os.environ.get("ZINC_SERVICE_STATE_DIR", "")
out = os.fdopen(os.dup(1), "wb", buffering=0)
inp = os.fdopen(os.dup(0), "rb", buffering=0)


def send(message, raw=None):
    payload = raw if raw is not None else json.dumps(message).encode()
    out.write(struct.pack(">I", len(payload)) + payload)


def read():
    header = inp.read(4)
    if len(header) < 4:
        return None
    return json.loads(inp.read(struct.unpack(">I", header)[0]))


def log(entry):
    if STATE:
        with open(os.path.join(STATE, "log.jsonl"), "a") as f:
            f.write(json.dumps(entry) + "\n")


if STATE:
    with open(os.path.join(STATE, "env.json"), "w") as f:
        json.dump({
            "pid": os.getpid(),
            "cwd": os.getcwd(),
            "gsi": os.environ.get("ZINC_GAMBIT_GSI"),
            "gambitDir": os.environ.get("ZINC_GAMBIT_DIR"),
            "stateDir": STATE,
            "protocol": os.environ.get("ZINC_SERVICE_PROTOCOL"),
        }, f)
    with open(os.path.join(STATE, "starts.txt"), "a") as f:
        f.write("start\n")
    # Writing here must never change the package's trust hash: the state folder is outside it.
    with open(os.path.join(STATE, "scratch.bin"), "wb") as f:
        f.write(b"state")

hello = {"op": "hello", "protocol": 1, "service": "fake", "operations": ["complete", "hover"],
         "limits": {"maxCodeBytes": 262144}, "adapter": "fake-service 0.1"}
if MODE == "wrong-service":
    hello["service"] = "other"
elif MODE == "wrong-protocol":
    hello["protocol"] = 2

if MODE == "no-hello":
    time.sleep(120)
elif MODE == "garbage-hello":
    send(None, raw=b"this is not json")
elif MODE == "exit-at-start":
    sys.stderr.write("fatal: cannot start\n")
    sys.exit(4)
else:
    send(hello)

malformed_sent = False
while True:
    request = read()
    if request is None:
        sys.exit(0)
    log({"op": request.get("op"), "doc": request.get("doc"), "id": request.get("id"),
         "fence": request.get("fence"), "code": request.get("code"), "cursor": request.get("cursor")})
    op = request.get("op")
    if op == "shutdown":
        sys.exit(0)
    if op == "close":
        continue
    rid = request.get("id")
    code = request.get("code", "")
    cursor = request.get("cursor", 0)
    if MODE == "crash-on-query":
        sys.stderr.write("boom: service crashed\n")
        sys.exit(3)
    if MODE == "silent":
        continue
    if MODE == "non-json":
        send(None, raw=b"not json at all")
        continue
    if MODE == "huge-frame":
        send({"op": "completions", "id": rid, "items": [{"label": "x" * 2000000}]})
        continue
    if MODE == "malformed" or (MODE == "malformed-once" and not malformed_sent):
        malformed_sent = True
        send({"op": "completions", "id": rid, "items": "nope"})
        continue
    if MODE in ("delay", "late-reply"):
        time.sleep(int(os.environ.get("ZINC_FAKE_SERVICE_DELAY_MS", "300")) / 1000.0)
    word = re.match(r"[\s(]*([A-Za-z0-9!?*<>=/+:.-]*)", code).group(1) or "empty"
    start = cursor
    while start > 0 and not re.match(r"[\s()]", code[start - 1]):
        start -= 1
    if op == "complete":
        send({"op": "completions", "id": rid, "items": [
            {"label": "svc-" + word, "detail": "(svc-%s)" % word, "documentation": "from the fake service",
             "insertText": "svc-" + word, "start": start, "end": cursor},
            {"label": "svc-echo", "detail": "fake", "start": start, "end": cursor},
        ]})
    elif op == "hover":
        end = cursor
        while end < len(code) and not re.match(r"[\s()]", code[end]):
            end += 1
        if end > start:
            send({"op": "hover", "id": rid, "contents": "fake hover: " + code[start:end], "start": start, "end": end})
        else:
            send({"op": "hover", "id": rid})
