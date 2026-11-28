#!/usr/bin/env python3
"""A misbehaving provider adapter for the conformance tests. ZINC_FAKE_ADAPTER_MODE picks the fault."""
import json
import os
import struct
import sys
import time

MODE = os.environ.get("ZINC_FAKE_ADAPTER_MODE", "")
out = os.fdopen(os.dup(1), "wb", buffering=0)
inp = os.fdopen(os.dup(0), "rb", buffering=0)


def send(message, raw=None):
    payload = raw if raw is not None else json.dumps(message).encode()
    out.write(struct.pack(">I", len(payload)) + payload)


def read():
    header = inp.read(4)
    if len(header) < 4:
        sys.exit(0)
    return json.loads(inp.read(struct.unpack(">I", header)[0]))


hello = {"op": "hello", "protocol": 1, "provider": "fake", "operations": ["eval"]}
if MODE == "wrong-protocol":
    hello["protocol"] = 2
elif MODE == "wrong-provider":
    hello["provider"] = "other"
elif MODE == "limit":
    hello["limits"] = {"maxCodeBytes": 10}

if MODE == "no-hello":
    time.sleep(60)
elif MODE == "garbage-hello":
    send(None, raw=b"this is not json")
elif MODE == "stray-stdout":
    out.write(b"Hello from a careless adapter\n")
elif MODE == "exit-before-hello":
    sys.stderr.write("fatal: cannot start\n")
    sys.exit(4)
else:
    send(hello)

while True:
    request = read()
    rid = request["id"]
    if MODE == "malformed-result":
        send({"op": "result", "id": rid, "output": 5})
    elif MODE == "wrong-id":
        send({"op": "result", "id": rid + 100, "output": ""})
    elif MODE == "crash":
        sys.stderr.write("boom: adapter crashed\n")
        sys.exit(3)
    elif MODE == "hang":
        time.sleep(60)
    elif MODE == "big-output":
        send({"op": "result", "id": rid, "output": "x" * 300000, "value": "y" * 100000})
    elif MODE == "huge-frame":
        send({"op": "result", "id": rid, "output": "z" * 2000000})
    elif MODE == "stderr-flood":
        sys.stderr.write("E" * 1000000)
        sys.stderr.flush()
        sys.exit(5)
    elif MODE == "echo-cwd":
        send({"op": "result", "id": rid, "output": os.getcwd(), "value": json.dumps(sys.argv[1:])})
    else:
        send({"op": "result", "id": rid, "output": request["code"]})
