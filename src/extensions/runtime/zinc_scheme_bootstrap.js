// Zinc extension runtime bootstrap (trusted; evaluated as JavaScript once per helper run).
//
// SchemeRuntime.cpp concatenates third_party/biwascheme/biwascheme-core.js and this file
// inside one function scope, so everything the core declares (BiwaScheme, CoreEnv, TopEnv,
// define_libfunc, Interpreter, Parser, Port, ...) is visible here and nothing leaks into the
// engine's global object. The final `return` of this file is that function's value: an object
// with `run(source, entryName, requestJson)`, which runs one extension command and returns a
// JSON string, and `startRepl(optionsJson)`, which prepares the engine for a REPL session.
//
// Extension source, REPL input and command input are never evaluated as JavaScript: they reach
// the interpreter only as string arguments.

const ZINC_API_VERSION = 1;

// Procedures and syntax the extension may use. Everything else the core defines (JS interop,
// timers, console, file and process access, `load`, `eval`, ports reading stdin) is removed
// before extension code runs. An allowlist keeps an interpreter upgrade from silently adding
// reach; tests/extensions/test_scheme_runtime.cpp checks the denied names.
// Grouped by topic so (help) in the REPL can list them.
const ZINC_CORE_GROUPS = [
  ["Syntax",
   "define begin quote lambda if set! cond case and or let let* letrec letrec* let-values "
   + "let*-values when unless do case-lambda quasiquote unquote unquote-splicing let1 receive "
   + "define-record-type _define-record-type record-type-descriptor _record-type-descriptor "
   + "record-constructor-descriptor _record-constructor-descriptor define-enumeration "
   + "define-macro gensym delay delay-force force promise? make-promise make-parameter "
   + "parameterize dynamic-wind call-with-current-continuation values call-with-values apply "
   + "identity raise with-exception-catcher with-exception-handler"],
  ["Equality and booleans", "eqv? eq? equal? procedure? not boolean? boolean=?"],
  ["Numbers",
   "number? complex? real? rational? integer? exact? inexact? = < > <= >= zero? positive? "
   + "negative? odd? even? finite? infinite? nan? max min + * - / abs div-and-mod div mod "
   + "div0-and-mod0 div0 mod0 floor/ floor-quotient floor-remainder truncate/ "
   + "truncate-quotient truncate-remainder quotient remainder modulo numerator denominator "
   + "floor ceiling truncate round exp log sin cos tan asin acos atan sqrt exact-integer-sqrt "
   + "expt number->string string->number random-integer random-real "
   + "bitwise-not bitwise-and bitwise-ior bitwise-xor"],
  ["Pairs and lists",
   "pair? cons car cdr set-car! set-cdr! caar cadr cdar cddr caaar caadr cadar caddr cdaar "
   + "cdadr cddar cdddr null? list? list length append reverse list-tail list-ref list-copy "
   + "map for-each find for-all exists filter partition fold-left fold-right remp remove remv "
   + "remq memp member memv memq assp assoc assv assq cons* iota list-sort vector-sort "
   + "vector-sort! list-sort/comp vector-sort/comp vector-sort/comp! map-with-index dotimes "
   + "intersperse inc! dec!"],
  ["Symbols and characters",
   "symbol? symbol->string symbol=? string->symbol "
   + "char? char->integer integer->char char=? char<? char>? char<=? char>=?"],
  ["Strings",
   "string? make-string string string-length string-ref string=? string<? string>? "
   + "string<=? string>=? substring string-append string->list list->string string-for-each "
   + "string-copy string-upcase string-downcase string-ci=? string-ci<? string-ci>? "
   + "string-ci<=? string-ci>=? string-concat string-split string-join format "
   + "write-to-string read-from-string "
   + "string->regexp regexp? regexp->string regexp-exec regexp-replace-all"],
  ["Vectors",
   "vector? make-vector vector vector-length vector-ref vector-set! vector->list "
   + "list->vector vector-fill! vector-map vector-for-each vector-append vector-copy "
   + "vector-push!"],
  ["Hashtables",
   "make-eq-hashtable make-eqv-hashtable make-hashtable hashtable? hashtable-size "
   + "hashtable-ref hashtable-set! hashtable-delete! hashtable-contains? hashtable-update! "
   + "hashtable-copy hashtable-clear! hashtable-keys hashtable-entries hashtable-mutable? "
   + "equal-hash string-hash string-ci-hash symbol-hash"],
  ["Output", "display write newline write-char write-shared write-simple print error"],
  ["Application API",
   "zinc-call zinc-context zinc-api-error? zinc-api-error-code zinc-api-error-message "
   + "zinc-api-error-details"],
].map(function (group) {
  return [group[0], group[1].split(/\s+/).filter(function (name) { return name.length > 0; })];
});

// Procedures and syntax the extension may use. Everything else the core defines (JS interop,
// timers, console, file and process access, `load`, `eval`, ports reading stdin) is removed
// before extension code runs. An allowlist keeps an interpreter upgrade from silently adding
// reach; tests/extensions/test_scheme_runtime.cpp checks the denied names. `print` and `error`
// are listed for (help) but replaced by Zinc's own definitions after the removal.
const ZINC_ALLOWED_CORE = new Set([].concat.apply([], ZINC_CORE_GROUPS.map(function (group) {
  return group[1];
})));

const zincRemoveDisallowed = function () {
  Object.keys(CoreEnv).forEach(function (name) {
    if (!ZINC_ALLOWED_CORE.has(name)) delete CoreEnv[name];
  });
  Object.keys(TopEnv).forEach(function (name) { delete TopEnv[name]; });
};

// The core sorts with a Scheme comparator through its VM, which for a built-in comparator
// such as string<? costs about 30 KB and 0.15 ms per element (20k lines: 580 MB). When the
// comparator is a built-in procedure, sort natively with the same stable merge order.
const zincStableSort = function (items, less) {
  if (items.length < 2) return items;
  const mid = items.length >> 1;
  const left = zincStableSort(items.slice(0, mid), less);
  const right = zincStableSort(items.slice(mid), less);
  const out = new Array(items.length);
  let i = 0, j = 0, k = 0;
  while (i < left.length && j < right.length)
    out[k++] = less(right[j], left[i]) ? right[j++] : left[i++];
  while (i < left.length) out[k++] = left[i++];
  while (j < right.length) out[k++] = right[j++];
  return out;
};

const zincInstallFastSorts = function () {
  // Built-in orderings compared directly; the type checks run once per element instead of
  // once per comparison. Other built-in procedures are called through their wrapper.
  const native = new Map();
  const typed = function (name, check, less) {
    if (CoreEnv[name]) native.set(CoreEnv[name], { check: check, less: less });
  };
  const lt = function (a, b) { return a < b; };
  const gt = function (a, b) { return a > b; };
  const ciLt = function (a, b) { return a.toLowerCase() < b.toLowerCase(); };
  const ciGt = function (a, b) { return a.toLowerCase() > b.toLowerCase(); };
  typed("string<?", assert_string, lt);
  typed("string>?", assert_string, gt);
  typed("string-ci<?", assert_string, ciLt);
  typed("string-ci>?", assert_string, ciGt);
  typed("<", assert_real, lt);
  typed(">", assert_real, gt);

  const wrap = function (name, toArray, fromArray) {
    const original = CoreEnv[name];
    if (!original) return;
    define_libfunc(name, 1, 2, function (ar, intp) {
      if (ar.length === 2 && typeof ar[0] === "function") {
        const items = toArray(ar[1]);
        const known = native.get(ar[0]);
        let less;
        if (known) {
          items.forEach(function (item) { known.check(item); });
          less = known.less;
        } else {
          const proc = ar[0];
          less = function (a, b) { return proc([a, b], intp) !== false; };
        }
        return fromArray(zincStableSort(items, less), ar[1]);
      }
      return original(ar, intp);
    });
  };
  wrap("list-sort", function (ls) { assert_list(ls); return ls.to_array(); },
       function (sorted) { return array_to_list(sorted); });
  wrap("vector-sort", function (v) { assert_vector(v); return [...v]; },
       function (sorted) { return sorted; });
  wrap("vector-sort!", function (v) { assert_vector(v); return [...v]; },
       function (sorted, v) {
         for (let i = 0; i < sorted.length; i++) v[i] = sorted[i];
         return undef;
       });
};

// A command result: kind plus either text (message, replaceSelection) or the wire object of a
// declarative UI result (showDialog, updatePanel, setStatus, effects).
class ZincResult {
  constructor(kind, text, wire) {
    this.kind = kind;
    this.text = text;
    this.wire = wire;
    Object.freeze(this);
  }
  toWire() { return this.wire ? this.wire : { kind: this.kind, text: this.text }; }
  to_write() { return "#<zinc-result " + this.kind + ">"; }
  toString() { return this.to_write(); }
}

// A declarative UI element (ui-text, ui-input, ...). `role` says where it may appear: "dialog",
// "panel", "both" or "submit" (a dialog button). `json` is its wire object. Only data: Zinc
// validates and draws it.
class ZincElement {
  constructor(role, json) {
    this.role = role;
    this.json = json;
    Object.freeze(this);
  }
  to_write() { return "#<zinc-ui " + this.json.type + ">"; }
  toString() { return this.to_write(); }
}

class ZincCapabilityError extends BiwaError {
  constructor(msg) {
    super(msg);
    this.zincCode = "capability-denied";
  }
}

class ZincApiError extends BiwaError {
  constructor(code, message, details) {
    super(code + ": " + message);
    this.zincApiCode = String(code);
    this.zincApiMessage = String(message);
    this.zincApiDetails = details === undefined ? nil : details;
  }
  to_write() { return "#<zinc-api-error " + this.zincApiCode + ">"; }
}

const zincInvoke = function (proc, args, intp) {
  if (proc instanceof Closure) {
    const sub = new Interpreter(intp);
    return sub.invoke_closure(proc, args);
  }
  if (typeof proc === "function") {
    return proc(args, intp);
  }
  throw new BiwaError("expected a procedure", proc);
};

const zincInstallExceptions = function () {
  define_libfunc("raise", 1, 1, function (ar) {
    if (ar[0] instanceof ZincApiError || ar[0] instanceof BiwaError) throw ar[0];
    const err = new UserError(to_write(ar[0]));
    err.zincRaisedValue = ar[0];
    throw err;
  });
  const installCatcher = function (name) {
    define_libfunc(name, 2, 2, function (ar, intp) {
      assert_procedure(ar[0]);
      assert_procedure(ar[1]);
      try {
        return zincInvoke(ar[1], [], intp);
      } catch (e) {
        if (e && e.message && /^interrupted/i.test(e.message)) throw e;
        const obj = (e && Object.prototype.hasOwnProperty.call(e, "zincRaisedValue"))
          ? e.zincRaisedValue : e;
        return zincInvoke(ar[0], [obj], intp);
      }
    });
  };
  installCatcher("with-exception-catcher");
  installCatcher("with-exception-handler");
};

const zincInstallError = function () {
  define_libfunc("error", 1, null, function (ar) {
    const parts = [ar[0] instanceof Object && ar[0].to_write ? to_display(ar[0]) : String(ar[0])];
    for (let i = 1; i < ar.length; i++) parts.push(to_write(ar[i]));
    throw new UserError(parts.join(" "));
  });
};

// The core's `print` writes to the JavaScript console, which the sandbox drops. This one
// displays its arguments to the current output port, then a newline (Gauche-style).
const zincInstallPrint = function () {
  define_libfunc("print", 0, null, function (ar) {
    ar.forEach(function (item) { Port.current_output.put_string(to_display(item)); });
    Port.current_output.put_string("\n");
    return undef;
  });
};

// Declarative UI (plan/desktop-extensions.md): constructors for elements and the results that
// carry them. Everything is data; the host validates it again and draws it.
const zincInstallUi = function (state) {
  const needCapability = function (who, capability) {
    if (!state.capabilities.has(capability))
      throw new ZincCapabilityError(who + ": command lacks the " + capability + " capability");
  };
  const text = function (who, value) { assert_string(value); return value; };
  // An ID or command name, as a symbol or a string.
  const name = function (who, value) {
    if (value instanceof BiwaSymbol) return value.name;
    if (typeof value === "string") return value;
    throw new BiwaError(who + ": expected a symbol or string", value);
  };
  const strings = function (who, value) {
    if (!isList(value)) throw new BiwaError(who + ": expected a list of strings", value);
    return value.to_array().map(function (item) { return text(who, item); });
  };
  const element = function (who, role, json) { return new ZincElement(role, json); };
  const optionalBool = function (who, value) {
    if (typeof value !== "boolean") throw new BiwaError(who + ": expected #t or #f", value);
    return value;
  };

  define_libfunc("ui-text", 1, 1, function (ar) {
    return element("ui-text", "both", { type: "text", text: text("ui-text", ar[0]) });
  });
  define_libfunc("ui-heading", 1, 1, function (ar) {
    return element("ui-heading", "panel", { type: "heading", text: text("ui-heading", ar[0]) });
  });
  define_libfunc("ui-code", 1, 1, function (ar) {
    return element("ui-code", "panel", { type: "code", text: text("ui-code", ar[0]) });
  });
  define_libfunc("ui-list", 1, 1, function (ar) {
    return element("ui-list", "panel", { type: "list", items: strings("ui-list", ar[0]) });
  });
  define_libfunc("ui-table", 2, 2, function (ar) {
    if (!isList(ar[1])) throw new BiwaError("ui-table: expected a list of rows", ar[1]);
    return element("ui-table", "panel", {
      type: "table",
      columns: strings("ui-table", ar[0]),
      rows: ar[1].to_array().map(function (row) { return strings("ui-table", row); }),
    });
  });
  define_libfunc("ui-button", 2, 2, function (ar) {
    return element("ui-button", "panel",
                   { type: "button", label: text("ui-button", ar[0]), command: name("ui-button", ar[1]) });
  });
  const inputElement = function (who, multiline) {
    return function (ar) {
      const json = { type: "input", id: name(who, ar[0]), label: text(who, ar[1]) };
      if (ar.length > 2) json.default = text(who, ar[2]);
      if (multiline) json.multiline = true;
      return element(who, "dialog", json);
    };
  };
  define_libfunc("ui-input", 2, 3, inputElement("ui-input", false));
  define_libfunc("ui-textarea", 2, 3, inputElement("ui-textarea", true));
  define_libfunc("ui-choice", 3, 4, function (ar) {
    const json = { type: "choice", id: name("ui-choice", ar[0]), label: text("ui-choice", ar[1]),
                   options: strings("ui-choice", ar[2]) };
    if (ar.length > 3) json.default = text("ui-choice", ar[3]);
    return element("ui-choice", "dialog", json);
  });
  define_libfunc("ui-checkbox", 2, 3, function (ar) {
    const json = { type: "checkbox", id: name("ui-checkbox", ar[0]), label: text("ui-checkbox", ar[1]) };
    if (ar.length > 2) json.default = optionalBool("ui-checkbox", ar[2]);
    return element("ui-checkbox", "dialog", json);
  });
  define_libfunc("ui-submit", 2, 2, function (ar) {
    return element("ui-submit", "submit", { id: name("ui-submit", ar[1]), label: text("ui-submit", ar[0]) });
  });

  // Elements given one by one or as lists of them.
  const elementsOf = function (who, args, roles) {
    const out = [];
    const add = function (item) {
      if (item instanceof ZincElement) {
        if (roles.indexOf(item.role) < 0)
          throw new BiwaError(who + ": " + item.json.type + " is not allowed here", item);
        out.push(item);
      } else if (isList(item)) {
        item.to_array().forEach(add);
      } else {
        throw new BiwaError(who + ": expected a ui-... element", item);
      }
    };
    args.forEach(add);
    return out;
  };

  define_libfunc("show-dialog", 1, null, function (ar) {
    needCapability("show-dialog", "ui.dialog");
    const parts = elementsOf("show-dialog", ar.slice(1), ["dialog", "both", "submit"]);
    const buttons = parts.filter(function (e) { return e.role === "submit"; })
                         .map(function (e) { return e.json; });
    return new ZincResult("showDialog", undefined, {
      kind: "showDialog",
      title: text("show-dialog", ar[0]),
      elements: parts.filter(function (e) { return e.role !== "submit"; })
                     .map(function (e) { return e.json; }),
      buttons: buttons.length ? buttons : [{ id: "ok", label: "OK" }],
    });
  });
  define_libfunc("update-panel", 1, null, function (ar) {
    needCapability("update-panel", "ui.panel");
    const parts = elementsOf("update-panel", ar.slice(1), ["panel", "both"]);
    return new ZincResult("updatePanel", undefined, {
      kind: "updatePanel",
      panel: name("update-panel", ar[0]),
      content: parts.map(function (e) { return e.json; }),
    });
  });
  define_libfunc("set-status", 2, 2, function (ar) {
    needCapability("set-status", "ui.statusBar");
    return new ZincResult("setStatus", undefined,
                          { kind: "setStatus", item: name("set-status", ar[0]), text: text("set-status", ar[1]) });
  });
  define_libfunc("effects", 1, null, function (ar) {
    ar.forEach(function (r) {
      if (!(r instanceof ZincResult)) throw new BiwaError("effects: expected command results", r);
    });
    return new ZincResult("effects", undefined,
                          { kind: "effects", effects: ar.map(function (r) { return r.toWire(); }) });
  });

  // The answer to this command's own earlier dialog: #f for an ordinary run.
  const answer = function () { return state.input.dialog || null; };
  define_libfunc("dialog-input", 0, 0, function () {
    const a = answer();
    if (!a) return false;
    return array_to_list(Object.keys(a.values).map(function (id) {
      return new Pair(Sym(id), a.values[id]);
    }));
  });
  define_libfunc("dialog-button", 0, 0, function () {
    const a = answer();
    return a ? Sym(a.button) : false;
  });
  define_libfunc("dialog-value", 1, 1, function (ar) {
    const a = answer();
    const id = name("dialog-value", ar[0]);
    return a && Object.prototype.hasOwnProperty.call(a.values, id) ? a.values[id] : false;
  });
};

const zincInstallLibrary = function (state) {
  zincInstallError();
  zincInstallPrint();
  define_libfunc("define-command", 2, 2, function (ar) {
    assert_string(ar[0]);
    assert_closure(ar[1]);
    if (state.commands.has(ar[0]))
      throw new BiwaError("define-command: command already defined", ar[0]);
    state.commands.set(ar[0], ar[1]);
    state.commandLines.set(ar[0], state.currentLine);
    return undef;
  });
  define_libfunc("command-name", 0, 0, function () {
    return state.input.command;
  });
  define_libfunc("selection", 0, 0, function () {
    if (!state.capabilities.has("selection.read"))
      throw new ZincCapabilityError("selection: command lacks the selection.read capability");
    return state.input.selection;
  });
  define_libfunc("message", 1, 1, function (ar) {
    assert_string(ar[0]);
    return new ZincResult("message", ar[0]);
  });
  define_libfunc("replace-selection", 1, 1, function (ar) {
    assert_string(ar[0]);
    if (!state.capabilities.has("selection.replace"))
      throw new ZincCapabilityError(
        "replace-selection: command lacks the selection.replace capability");
    return new ZincResult("replaceSelection", ar[0]);
  });
  define_libfunc("zinc-result?", 1, 1, function (ar) {
    return ar[0] instanceof ZincResult;
  });
  zincInstallUi(state);
  // Output from display/write goes to a capped log returned beside the result, never into
  // the note.
  Port.current_output = new Port.CustomOutput(function (str) {
    if (state.log.length < state.logLimit)
      state.log += String(str).slice(0, state.logLimit - state.log.length);
  });
  Port.current_input = new Port.NullInput();
};

// Splits source into top-level forms, remembering where each starts, so errors can name a
// line. BiwaScheme's own errors carry no source position. A parse error is reported at the
// start of the form that failed to parse.
const zincSplitForms = function (source) {
  const parser = new Parser(source);
  const forms = [];
  for (;;) {
    const start = parser.i;
    let expr;
    try {
      expr = parser.getObject();
    } catch (e) {
      e.zincOffset = start;
      throw e;
    }
    if (expr === Parser.EOS) break;
    forms.push({ start: start, end: parser.i });
  }
  return forms;
};

const zincLineAt = function (source, offset) {
  let i = offset;
  // Skip whitespace and comments between the previous form and this one.
  for (;;) {
    while (i < source.length && /\s/.test(source[i])) i++;
    if (source[i] === ";") {
      while (i < source.length && source[i] !== "\n") i++;
      continue;
    }
    break;
  }
  let line = 1;
  for (let k = 0; k < i && k < source.length; k++) if (source[k] === "\n") line++;
  return line;
};

const zincErrorReply = function (code, message, entryName, line, log) {
  const error = { code: code, message: String(message) };
  if (entryName) error.file = entryName;
  if (line) error.line = line;
  const reply = { protocol: 1, ok: false, error: error };
  if (log) reply.log = log;
  return JSON.stringify(reply);
};

const zincMessageOf = function (e) {
  if (e === null || e === undefined) return "unknown error";
  if (e instanceof ZincApiError) return e.zincApiCode + ": " + e.zincApiMessage;
  if (e instanceof BiwaError || e instanceof Error) return e.message;
  return to_write(e);
};

const zincCodeOf = function (e, fallback) {
  if (e && e.zincCode) return e.zincCode;
  if (e && e.message && /^interrupted/i.test(e.message)) return "timeout";
  return fallback;
};

// Best line for a failure while running a command: the definition of the innermost named
// top-level procedure on the call stack, else the command's define-command form.
const zincFailureLine = function (state, intp) {
  const stack = intp.call_stack || [];
  for (let i = stack.length - 1; i >= 0; i--) {
    const line = state.defLines.get(String(stack[i]));
    if (line) return line;
  }
  return state.commandLines.get(state.input.command) || 0;
};

// run(source, entryName, requestJson, apiBridge) -> JSON reply string.
// requestJson carries {apiVersion, command, capabilities, input, logLimit}.
const zincRun = function (source, entryName, requestJson, apiBridge) {
  const request = JSON.parse(requestJson);
  if (request.apiVersion !== ZINC_API_VERSION)
    return zincErrorReply("unsupported-api", "unsupported extension API version", null, 0, "");

  const state = {
    commands: new Map(),
    commandLines: new Map(),  // command name -> line of its define-command form
    defLines: new Map(),      // top-level defined name -> line of its define form
    currentLine: 0,
    capabilities: new Set(request.capabilities || []),
    input: request.input || {},
    log: "",
    logLimit: request.logLimit || 0,
  };
  zincRemoveDisallowed();
  zincInstallFastSorts();
  zincInstallExceptions();
  zincInstallLibrary(state);
  zincInstallApi(apiBridge || null, function () { return "command"; });

  let forms;
  try {
    forms = zincSplitForms(source);
  } catch (e) {
    return zincErrorReply("syntax-error", zincMessageOf(e), entryName,
                          zincLineAt(source, e && e.zincOffset ? e.zincOffset : 0), state.log);
  }

  let failure = null;
  const intp = new Interpreter(function (e) { failure = e; return undef; });
  for (const form of forms) {
    failure = null;
    state.currentLine = zincLineAt(source, form.start);
    const defined = /^\(\s*define\s+\(?\s*([^\s()]+)/.exec(source.slice(form.start, form.end).replace(/^(\s|;[^\n]*\n)+/, ""));
    if (defined) state.defLines.set(defined[1], state.currentLine);
    try {
      intp.evaluate(source.slice(form.start, form.end));
    } catch (e) {
      failure = e;
    }
    if (failure !== null)
      return zincErrorReply(zincCodeOf(failure, "scheme-error"), zincMessageOf(failure),
                            entryName, zincLineAt(source, form.start), state.log);
  }

  const command = state.commands.get(state.input.command);
  if (!command)
    return zincErrorReply("unknown-command",
                          "main.scm defines no command " + JSON.stringify(state.input.command),
                          entryName, 0, state.log);

  let value;
  try {
    value = intp.invoke_closure(command, []);
  } catch (e) {
    return zincErrorReply(zincCodeOf(e, "scheme-error"),
                          zincMessageOf(e) + " [" + intp.call_stack.join(", ") + "]",
                          entryName, zincFailureLine(state, intp), state.log);
  }
  if (!(value instanceof ZincResult))
    return zincErrorReply("invalid-result",
                          "command returned " + to_write(value)
                            + " instead of (message ...) or (replace-selection ...)",
                          entryName, 0, state.log);

  const reply = { protocol: 1, ok: true, result: value.toWire() };
  if (state.log) reply.log = state.log;
  return JSON.stringify(reply);
};

const ZINC_REPL_HELP_INTRO = [
  "Zinc Scheme REPL",
  "",
  "Write Scheme in the cell and press Run (Ctrl+Return). Every form runs in order; text from",
  "display, write and print appears first, then the value of the last form.",
  "Definitions persist between runs of the same cell until a timeout (10 s), Stop or crash.",
  "The cell cannot read files, the network or JavaScript; use (zinc-call ...) for the application API.",
  "",
  "  (help)          this overview",
  "  (help 'name)    whether name is available, and what it is",
  "",
  "Examples:",
  "  (define (square x) (* x x))",
  "  (map square (iota 5))      => (0 1 4 9 16)",
  "  (print \"sum: \" (+ 2 2))  prints sum: 4",
  "  (string-append \"zi\" \"nc\")  => \"zinc\"",
  "",
  "Available names:",
].join("\n");

// Wraps names into lines no wider than `width`, each indented by two spaces.
const zincWrapNames = function (names, width) {
  return names.reduce(function (lines, name) {
    const last = lines[lines.length - 1];
    if (last.length > 2 && last.length + 1 + name.length > width) return lines.concat(["  " + name]);
    lines[lines.length - 1] = last.length > 2 ? last + " " + name : last + name;
    return lines;
  }, ["  "]).join("\n");
};

const zincHelpOverview = function () {
  return ZINC_REPL_HELP_INTRO + "\n" + ZINC_CORE_GROUPS.map(function (group) {
    const shown = group[1].filter(function (name) { return name[0] !== "_"; });
    return group[0] + ":\n" + zincWrapNames(shown, 88);
  }).join("\n") + "\n";
};

const ZINC_API_HELP = {
  "zinc-call": "(zinc-call method params): calls the Zinc application API from a cell. Objects are association lists with string keys, arrays are vectors, null is the symbol null. Returns the decoded result or raises a zinc-api-error.",
  "zinc-context": "(zinc-context): the cell's origin as an association list: workspace, pageId, blockHandle, generation. Same as (zinc-call \"context.get\" '()).",
  "zinc-api-error?": "(zinc-api-error? obj): true for the condition raised when a zinc-call fails.",
  "zinc-api-error-code": "(zinc-api-error-code e): the error code string of a zinc-api-error, e.g. \"stale-target\".",
  "zinc-api-error-message": "(zinc-api-error-message e): the human message string of a zinc-api-error.",
  "zinc-api-error-details": "(zinc-api-error-details e): the details alist of a zinc-api-error ('() when none).",
};

const zincDescribeName = function (name) {
  if (name === "help") return "help: built-in procedure. (help) or (help 'name).";
  if (Object.prototype.hasOwnProperty.call(ZINC_API_HELP, name)) return ZINC_API_HELP[name];
  if (TopEnv.hasOwnProperty(name)) {
    const value = TopEnv[name];
    if (value instanceof Syntax) return name + ": macro defined in this cell.";
    if (value instanceof Closure) return name + ": procedure defined in this cell.";
    return name + ": variable defined in this cell, currently " + to_write(value) + ".";
  }
  if (CoreEnv.hasOwnProperty(name)) {
    const group = ZINC_CORE_GROUPS.find(function (g) { return g[1].indexOf(name) >= 0; });
    const kind = CoreEnv[name] instanceof Syntax ? "built-in syntax" : "built-in procedure";
    return name + ": " + kind + (group ? " (" + group[0].toLowerCase() + ")" : "") + ".";
  }
  return name + ": not available in Zinc. Run (help) for the list of names.";
};

const zincInstallHelp = function () {
  define_libfunc("help", 0, 1, function (ar) {
    let text;
    if (ar.length === 0) {
      text = zincHelpOverview();
    } else if (ar[0] instanceof BiwaSymbol) {
      text = zincDescribeName(ar[0].name) + "\n";
    } else if (typeof ar[0] === "string") {
      text = zincDescribeName(ar[0]) + "\n";
    } else {
      throw new BiwaError("help: expected a symbol such as 'car", ar[0]);
    }
    Port.current_output.put_string(text);
    return undef;
  });
};

// Application API bridge (docs/application-api.md section 13).
// Bidirectional JSON <-> Scheme conversion:
//   null <-> symbol null; true/false <-> #t/#f; numbers <-> Biwa numbers; string <-> string;
//   array <-> vector; object <-> alist of (string . value) pairs ('() is {}, #() is []).
const ZINC_API_MAX_DEPTH = 64;

const zincHasLoneSurrogate = function (s) {
  for (let i = 0; i < s.length; i++) {
    const c = s.charCodeAt(i);
    if (c >= 0xD800 && c <= 0xDBFF) {
      if (i + 1 >= s.length) return true;
      const lo = s.charCodeAt(i + 1);
      if (lo < 0xDC00 || lo > 0xDFFF) return true;
      i++;
    } else if (c >= 0xDC00 && c <= 0xDFFF) {
      return true;
    }
  }
  return false;
};

const zincApiEncFail = function (path, what) {
  const details = array_to_list([new Pair("path", path), new Pair("reason", "unencodable-value")]);
  throw new ZincApiError("invalid-arguments", "cannot send " + what + " (at " + path + ")", details);
};

const zincJsonEncode = function (v, path, depth) {
  if (depth > ZINC_API_MAX_DEPTH) zincApiEncFail(path, "data nested too deeply");
  if (typeof v === "string") {
    if (zincHasLoneSurrogate(v))
      zincApiEncFail(path, "a string with a character that is not a Unicode scalar value");
    return v;
  }
  if (typeof v === "boolean") return v;
  if (v instanceof BiwaSymbol) {
    if (v.name === "null") return null;
    zincApiEncFail(path, "a value that has no JSON form");
  }
  if (v === nil) return {};
  if (typeof v === "number") {
    if (!Number.isFinite(v)) zincApiEncFail(path, "a number that is not finite");
    if (Number.isInteger(v) && !Number.isSafeInteger(v))
      zincApiEncFail(path, "an integer beyond +/-2^53");
    return v;
  }
  if (Array.isArray(v)) {
    const out = new Array(v.length);
    for (let i = 0; i < v.length; i++)
      out[i] = zincJsonEncode(v[i], path + "[" + i + "]", depth + 1);
    return out;
  }
  if (v instanceof Pair) {
    const obj = {};
    const seen = new Set();
    let cur = v;
    while (cur instanceof Pair) {
      const entry = cur.car;
      if (!(entry instanceof Pair))
        zincApiEncFail(path, "a list that is not an association list (arrays are vectors)");
      const rawKey = entry.car;
      let key;
      if (typeof rawKey === "string") key = rawKey;
      else if (rawKey instanceof BiwaSymbol) key = rawKey.name;
      else zincApiEncFail(path, "an object key that is not a string or symbol");
      const sub = path + "." + key;
      if (zincHasLoneSurrogate(key))
        zincApiEncFail(sub, "a string with a character that is not a Unicode scalar value");
      if (seen.has(key)) zincApiEncFail(sub, "an object with a duplicate key");
      seen.add(key);
      Object.defineProperty(obj, key, {
        value: zincJsonEncode(entry.cdr, sub, depth + 1),
        enumerable: true,
        configurable: true,
        writable: true,
      });
      cur = cur.cdr;
    }
    if (cur !== nil)
      zincApiEncFail(path, "a list that is not an association list (arrays are vectors)");
    return obj;
  }
  zincApiEncFail(path, "a value that has no JSON form");
};

const zincJsonDecode = function (v) {
  if (v === null) return Sym("null");
  if (typeof v === "boolean" || typeof v === "number" || typeof v === "string") return v;
  if (Array.isArray(v)) return v.map(zincJsonDecode);
  if (typeof v === "object") {
    const keys = Object.keys(v);
    if (keys.length === 0) return nil;
    return array_to_list(keys.map(function (k) { return new Pair(k, zincJsonDecode(v[k])); }));
  }
  return Sym("null");
};

const zincInstallApi = function (apiBridge, getPhase) {
  let inFlight = false;
  const assertApiError = function (who, obj) {
    if (!(obj instanceof ZincApiError)) throw new BiwaError(who + ": expected a zinc-api-error", obj);
    return obj;
  };
  const apiCall = function (method, params) {
    let name;
    if (typeof method === "string") name = method;
    else if (method instanceof BiwaSymbol) name = method.name;
    else throw new ZincApiError("invalid-arguments", "zinc-call: the method must be a string", nil);

    const phase = getPhase();
    if (phase !== "eval" && phase !== "command")
      throw new ZincApiError("permission-denied",
                             "the application API is only available while a cell or command runs", nil);
    if (!apiBridge)
      throw new ZincApiError("unsupported-operation", "this helper has no application API", nil);

    const encoded = zincJsonEncode(params, "params", 0);
    if (encoded === null || typeof encoded !== "object" || Array.isArray(encoded))
      throw new ZincApiError("invalid-arguments", "the parameters are not a JSON object", nil);
    const paramsJson = JSON.stringify(encoded);

    if (inFlight)
      throw new ZincApiError("document-busy", "an application call is already running", nil);
    inFlight = true;
    let replyText;
    try {
      replyText = apiBridge.apiExchange(name, paramsJson);
    } finally {
      inFlight = false;
    }

    let reply;
    try {
      reply = JSON.parse(replyText);
    } catch (e) {
      throw new ZincApiError("internal-error", "the application reply is not valid JSON", nil);
    }
    if (reply && reply.ok === true) {
      return zincJsonDecode(reply.result !== undefined ? reply.result : {});
    }
    const err = (reply && reply.error && typeof reply.error === "object") ? reply.error : {};
    const code = typeof err.code === "string" ? err.code : "internal-error";
    const message = typeof err.message === "string" ? err.message : "";
    const details = (err.details && typeof err.details === "object" && !Array.isArray(err.details))
      ? zincJsonDecode(err.details) : nil;
    throw new ZincApiError(code, message, details);
  };

  define_libfunc("zinc-call", 2, 2, function (ar) { return apiCall(ar[0], ar[1]); });
  define_libfunc("zinc-context", 0, 0, function () { return apiCall("context.get", nil); });
  define_libfunc("zinc-api-error?", 1, 1, function (ar) { return ar[0] instanceof ZincApiError; });
  define_libfunc("zinc-api-error-code", 1, 1, function (ar) {
    return assertApiError("zinc-api-error-code", ar[0]).zincApiCode;
  });
  define_libfunc("zinc-api-error-message", 1, 1, function (ar) {
    return assertApiError("zinc-api-error-message", ar[0]).zincApiMessage;
  });
  define_libfunc("zinc-api-error-details", 1, 1, function (ar) {
    return assertApiError("zinc-api-error-details", ar[0]).zincApiDetails;
  });
};

// REPL mode (plan/scheme-repl.md). startRepl(optionsJson, apiBridge) prepares this engine once
// and returns evaluate(source) -> JSON string {ok, output, value?, error?: {code, message, line?},
// truncated?}. optionsJson carries {outputLimit, valueLimit} in UTF-16 units. Definitions live
// in the interpreter's top-level environment, so they survive successive evaluations. The
// extension library (define-command, selection, ...) is not installed: a REPL cell is not a
// command.
const zincStartRepl = function (optionsJson, apiBridge) {
  const options = JSON.parse(optionsJson);
  const outputLimit = options.outputLimit || 0;
  const valueLimit = options.valueLimit || 0;
  const state = { output: "", truncated: false };
  let apiPhase = "none";

  zincRemoveDisallowed();
  zincInstallFastSorts();
  zincInstallExceptions();
  zincInstallError();
  zincInstallPrint();
  zincInstallHelp();
  zincInstallApi(apiBridge || null, function () { return apiPhase; });
  Port.current_output = new Port.CustomOutput(function (str) {
    const text = String(str);
    const room = outputLimit - state.output.length;
    if (text.length > room) state.truncated = true;
    if (room > 0) state.output += text.slice(0, room);
  });
  Port.current_input = new Port.NullInput();

  const reply = function (fields) {
    const out = Object.assign({ output: state.output }, fields);
    if (state.truncated) out.truncated = true;
    return JSON.stringify(out);
  };
  const failed = function (code, message, line) {
    const error = { code: code, message: String(message).slice(0, 1024) };
    if (line) error.line = line;
    return reply({ ok: false, error: error });
  };

  const evaluate = function (source) {
    state.output = "";
    state.truncated = false;

    let forms;
    try {
      forms = zincSplitForms(source);
    } catch (e) {
      return failed("syntax-error", zincMessageOf(e),
                    zincLineAt(source, e && e.zincOffset ? e.zincOffset : 0));
    }

    let failure = null;
    let value = undef;
    const intp = new Interpreter(function (e) { failure = e; return undef; });
    apiPhase = "eval";
    try {
      for (const form of forms) {
        failure = null;
        try {
          value = intp.evaluate(source.slice(form.start, form.end));
        } catch (e) {
          failure = e;
        }
        if (failure !== null)
          return failed(zincCodeOf(failure, "scheme-error"), zincMessageOf(failure),
                        zincLineAt(source, form.start));
      }
    } finally {
      apiPhase = "none";
    }

    if (value === undef || value === undefined) return reply({ ok: true });
    let written = to_write(value);
    if (written.length > valueLimit) {
      written = written.slice(0, valueLimit);
      state.truncated = true;
    }
    return reply({ ok: true, value: written });
  };

  // Editor assistance (plan/language-providers.md, milestone 4): the names this session has
  // defined, read from the top-level environment. It only enumerates property names and looks at
  // each value's type; no user procedure is ever called, no value is printed, and nothing is
  // evaluated, so it is safe on a session that is idle. The built-in names are the static
  // catalogue's business (the app), not listed here.
  const kindOf = function (value) {
    if (value instanceof Syntax) return { kind: "macro" };
    if (value instanceof Closure) {
      const n = value.expected_args;
      return { kind: "procedure",
               arity: typeof n === "number" ? n + (value.dotpos >= 0 ? "+" : "") : "" };
    }
    if (typeof value === "function") return { kind: "procedure", arity: "" };
    return { kind: "variable", arity: "" };
  };
  const describeKind = function (info) {
    if (info.kind === "procedure" && info.arity !== "")
      return "procedure, " + info.arity.replace("+", "") + (info.arity.endsWith("+") ? " or more" : "")
             + " argument(s)";
    return info.kind;
  };
  evaluate.assist = function (kind, text, limit) {
    if (kind === "complete") {
      const items = [];
      const names = Object.keys(TopEnv);
      for (let i = 0; i < names.length && items.length < limit; i++) {
        if (names[i].startsWith(text))
          items.push({ label: names[i], detail: describeKind(kindOf(TopEnv[names[i]])) });
      }
      return JSON.stringify({ items: items });
    }
    if (Object.prototype.hasOwnProperty.call(TopEnv, text)) {
      return JSON.stringify({ contents: text + ": defined in this cell (" + describeKind(kindOf(TopEnv[text])) + ")" });
    }
    return JSON.stringify({});
  };
  return evaluate;
};

return { run: zincRun, startRepl: zincStartRepl };
