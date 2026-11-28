#!/usr/bin/env python3
"""Reference adapter for Zinc's REPL provider protocol v1 (docs/repl-provider-protocol.md).

One process serves one cell. Globals persist across submissions, so a definition made by one
Run is visible to the next. Standard library only.

Frames: 4-byte big-endian length, then UTF-8 JSON, on stdin and stdout. stdout is reserved for
frames: the real stdout is moved to a private descriptor and fd 1 points at stderr, so a stray
print or a C extension cannot corrupt a frame. input() sees end-of-file (stdin is the frame
channel).
"""
import ast
import builtins
import contextlib
import inspect
import io
import json
import keyword
import linecache
import os
import struct
import sys
import traceback
import types

PROTOCOL = 1
PROVIDER = "python"
MAX_CODE_BYTES = 64 * 1024
CELL = "<cell>"


def open_channels():
    frames_in = os.fdopen(os.dup(0), "rb", buffering=0)
    frames_out = os.fdopen(os.dup(1), "wb", buffering=0)
    os.dup2(2, 1)  # anything written to fd 1 from now on goes to stderr
    devnull = os.open(os.devnull, os.O_RDONLY)
    os.dup2(devnull, 0)
    sys.stdin = io.StringIO("")
    return frames_in, frames_out


def read_exact(stream, count):
    data = b""
    while len(data) < count:
        chunk = stream.read(count - len(data))
        if not chunk:
            return None
        data += chunk
    return data


def read_frame(stream):
    header = read_exact(stream, 4)
    if header is None:
        return None
    (length,) = struct.unpack(">I", header)
    payload = read_exact(stream, length)
    return None if payload is None else json.loads(payload.decode("utf-8"))


def write_frame(stream, message):
    payload = json.dumps(message, ensure_ascii=False).encode("utf-8")
    stream.write(struct.pack(">I", len(payload)) + payload)
    stream.flush()


def run_cell(code, namespace):
    """Executes `code`; returns (value_repr_or_None, error_dict_or_None). Output is captured by the caller."""
    linecache.cache[CELL] = (len(code), None, code.splitlines(True), CELL)
    try:
        tree = ast.parse(code, CELL, "exec")
    except SyntaxError as exc:
        return None, {"message": "".join(traceback.format_exception_only(type(exc), exc)).rstrip(),
                      "line": exc.lineno or 0}
    last = None
    if tree.body and isinstance(tree.body[-1], ast.Expr):
        last = ast.Expression(tree.body.pop().value)
    try:
        exec(compile(tree, CELL, "exec"), namespace)
        if last is None:
            return None, None
        result = eval(compile(last, CELL, "eval"), namespace)
        return (None if result is None else repr(result)), None
    except BaseException as exc:  # SystemExit and KeyboardInterrupt too: a cell must not end the adapter
        frames = [f for f in traceback.extract_tb(exc.__traceback__) if f.filename == CELL]
        text = "".join(traceback.format_list(frames) + traceback.format_exception_only(type(exc), exc))
        if frames:
            text = "Traceback (most recent call last):\n" + text
        return None, {"message": text.rstrip(), "line": frames[-1].lineno if frames else 0}


# ---- Editor assistance (optional "complete" and "hover" operations) -------------------------------
# Offsets on the wire are UTF-16 code units; Python indexes code points. Names are looked up with
# inspect.getattr_static and listed with dir() only on modules and classes, so assisting never runs
# a property, __getattr__ or __repr__ of the user's objects (it does not evaluate expressions).
MAX_ITEMS = 200


def u16_to_index(code, offset):
    """The code point index for a UTF-16 offset; None when it falls inside a surrogate pair."""
    units = 0
    for index, char in enumerate(code):
        if units == offset:
            return index
        units += 2 if ord(char) > 0xFFFF else 1
        if units > offset:
            return None
    return len(code) if units == offset else None


def index_to_u16(code, index):
    return sum(2 if ord(char) > 0xFFFF else 1 for char in code[:index])


def is_word(char):
    return char.isalnum() or char == "_"


def word_bounds(code, index):
    start = index
    while start > 0 and is_word(code[start - 1]):
        start -= 1
    end = index
    while end < len(code) and is_word(code[end]):
        end += 1
    return start, end


def dotted_prefix(code, start):
    """The names before `start` in `a.b.<here>`: a list, [] when there is no dot, None when the
    receiver is not a plain dotted name (a call, a subscript, a literal)."""
    path = []
    pos = start
    while pos > 0 and code[pos - 1] == ".":
        end = pos - 1
        begin = end
        while begin > 0 and is_word(code[begin - 1]):
            begin -= 1
        if begin == end or code[begin].isdigit():
            return None
        path.insert(0, code[begin:end])
        pos = begin
    return path


def resolve(path, namespace):
    """The object a dotted name refers to, found without running user code; None when unknown."""
    if not path:
        return None
    if path[0] in namespace:
        obj = namespace[path[0]]
    elif hasattr(builtins, path[0]):
        obj = inspect.getattr_static(builtins, path[0])
    else:
        return None
    for name in path[1:]:
        if not isinstance(obj, (types.ModuleType, type)):
            return None
        try:
            obj = inspect.getattr_static(obj, name)
        except AttributeError:
            return None
        if isinstance(obj, (staticmethod, classmethod)):
            obj = obj.__func__
    return obj


def kind_of(obj):
    if isinstance(obj, types.ModuleType):
        return "module"
    if isinstance(obj, type):
        return "class"
    if isinstance(obj, (types.FunctionType, types.BuiltinFunctionType, types.MethodType,
                        staticmethod, classmethod, types.MethodDescriptorType)):
        return "function"
    return "variable"


def signature_of(name, obj):
    """name(args) for functions and classes only: inspect.signature on any other object may call
    its __repr__ (in an error message) or its __call__ lookup, which is the user's code."""
    if isinstance(obj, (staticmethod, classmethod)):
        obj = obj.__func__
    if not isinstance(obj, (types.FunctionType, types.BuiltinFunctionType, types.MethodType, type)):
        return None
    try:
        return name + str(inspect.signature(obj))
    except (TypeError, ValueError):
        return None


def first_doc_line(obj):
    try:
        doc = inspect.getdoc(obj) if isinstance(obj, (types.ModuleType, type, types.FunctionType,
                                                    types.BuiltinFunctionType)) else None
    except Exception:
        return None
    return doc.strip().splitlines()[0][:200] if doc and doc.strip() else None


def candidates(path, namespace):
    if path is None:
        return {}
    if not path:
        names = {}
        for word in keyword.kwlist:
            names[word] = "keyword"
        for name in dir(builtins):
            names[name] = "builtin"
        for name, value in list(namespace.items()):
            names[name] = kind_of(value)
        return names
    obj = resolve(path, namespace)
    if not isinstance(obj, (types.ModuleType, type)):
        return {}
    names = {}
    for name in dir(obj):
        try:
            names[name] = kind_of(inspect.getattr_static(obj, name))
        except AttributeError:
            names[name] = "variable"
    return names


def complete(code, cursor, namespace):
    index = u16_to_index(code, cursor)
    if index is None:
        return None
    start, end = word_bounds(code, index)
    prefix = code[start:index]
    names = candidates(dotted_prefix(code, start), namespace)
    show_private = prefix.startswith("_")
    items = []
    for name in sorted(names):
        if name.startswith(prefix) and (show_private or not name.startswith("_")):
            item = {"label": name, "detail": names[name], "start": index_to_u16(code, start),
                    "end": index_to_u16(code, end)}
            items.append(item)
        if len(items) >= MAX_ITEMS:
            break
    return items


def hover(code, cursor, namespace):
    index = u16_to_index(code, cursor)
    if index is None:
        return None, None
    start, end = word_bounds(code, index)
    if start == end or code[start].isdigit():
        return {}, None
    name = code[start:end]
    path = dotted_prefix(code, start)
    if path is None:
        return {}, None
    if not path and keyword.iskeyword(name):
        text = name + ": keyword"
    else:
        obj = resolve(path + [name], namespace)
        if obj is None:
            return {}, None
        text = signature_of(name, obj) or "%s: %s" % (name, kind_of(obj) if kind_of(obj) != "variable"
                                                      else type(obj).__name__)
        doc = first_doc_line(obj)
        if doc:
            text += "\n" + doc
    return {"contents": text, "start": index_to_u16(code, start), "end": index_to_u16(code, end)}, None


def assist(request, namespace):
    op, code, cursor = request["op"], request.get("code", ""), request.get("cursor", 0)
    if op == "complete":
        items = complete(code, cursor, namespace)
        if items is None:
            return {"op": "completions", "id": request["id"], "error": {"message": "cursor splits a character"}}
        return {"op": "completions", "id": request["id"], "items": items}
    fields, problem = hover(code, cursor, namespace)
    if fields is None:
        return {"op": "hover", "id": request["id"], "error": {"message": "cursor splits a character"}}
    reply = {"op": "hover", "id": request["id"]}
    reply.update(fields)
    return reply


def main():
    frames_in, frames_out = open_channels()
    write_frame(frames_out, {"op": "hello", "protocol": PROTOCOL, "provider": PROVIDER,
                             "operations": ["eval", "complete", "hover"], "limits": {"maxCodeBytes": MAX_CODE_BYTES},
                             "adapter": "zinc-python-reference 0.1"})
    namespace = {"__name__": "__main__", "__builtins__": __builtins__}
    while True:
        request = read_frame(frames_in)
        if request is None:
            return  # Zinc closed the channel
        if request.get("op") in ("complete", "hover"):
            write_frame(frames_out, assist(request, namespace))
            continue
        if request.get("op") != "eval":
            continue
        buffer = io.StringIO()
        with contextlib.redirect_stdout(buffer), contextlib.redirect_stderr(buffer):
            value, error = run_cell(request["code"], namespace)
        reply = {"op": "result", "id": request["id"], "output": buffer.getvalue()}
        if error is not None:
            reply["error"] = error if error["line"] else {"message": error["message"]}
        elif value is not None:
            reply["value"] = value
        write_frame(frames_out, reply)


if __name__ == "__main__":
    main()
