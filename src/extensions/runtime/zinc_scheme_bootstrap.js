// Zinc extension runtime bootstrap (trusted; evaluated as JavaScript once per helper run).
//
// SchemeRuntime.cpp concatenates third_party/biwascheme/biwascheme-core.js and this file
// inside one function scope, so everything the core declares (BiwaScheme, CoreEnv, TopEnv,
// define_libfunc, Interpreter, Parser, Port, ...) is visible here and nothing leaks into the
// engine's global object. The final `return` of this file is that function's value: a single
// `run(source, entryName, requestJson)` function that returns a JSON string.
//
// Extension source and input are never evaluated as JavaScript: they reach the interpreter
// only as string arguments of `run`.

const ZINC_API_VERSION = 1;

// Procedures and syntax the extension may use. Everything else the core defines (JS interop,
// timers, console, file and process access, `load`, `eval`, ports reading stdin) is removed
// before extension code runs. An allowlist keeps an interpreter upgrade from silently adding
// reach; tests/extensions/test_scheme_runtime.cpp checks the denied names.
const ZINC_ALLOWED_CORE = new Set((
    "define begin quote lambda if set! cond case and or let let* letrec letrec* let-values "
  + "let*-values when unless do case-lambda quasiquote unquote unquote-splicing let1 receive "
  + "define-record-type _define-record-type record-type-descriptor _record-type-descriptor "
  + "record-constructor-descriptor _record-constructor-descriptor define-enumeration "
  + "define-macro gensym delay delay-force force promise? make-promise make-parameter "
  + "parameterize dynamic-wind call-with-current-continuation values call-with-values apply "
  + "identity raise "
  + "eqv? eq? equal? procedure? not boolean? boolean=? "
  + "number? complex? real? rational? integer? exact? inexact? = < > <= >= zero? positive? "
  + "negative? odd? even? finite? infinite? nan? max min + * - / abs div-and-mod div mod "
  + "div0-and-mod0 div0 mod0 floor/ floor-quotient floor-remainder truncate/ "
  + "truncate-quotient truncate-remainder quotient remainder modulo numerator denominator "
  + "floor ceiling truncate round exp log sin cos tan asin acos atan sqrt exact-integer-sqrt "
  + "expt number->string string->number random-integer random-real "
  + "bitwise-not bitwise-and bitwise-ior bitwise-xor "
  + "pair? cons car cdr set-car! set-cdr! caar cadr cdar cddr caaar caadr cadar caddr cdaar "
  + "cdadr cddar cdddr null? list? list length append reverse list-tail list-ref list-copy "
  + "map for-each find for-all exists filter partition fold-left fold-right remp remove remv "
  + "remq memp member memv memq assp assoc assv assq cons* iota list-sort vector-sort "
  + "vector-sort! list-sort/comp vector-sort/comp vector-sort/comp! map-with-index dotimes "
  + "intersperse inc! dec! "
  + "symbol? symbol->string symbol=? string->symbol "
  + "char? char->integer integer->char char=? char<? char>? char<=? char>=? "
  + "string? make-string string string-length string-ref string=? string<? string>? "
  + "string<=? string>=? substring string-append string->list list->string string-for-each "
  + "string-copy string-upcase string-downcase string-ci=? string-ci<? string-ci>? "
  + "string-ci<=? string-ci>=? string-concat string-split string-join format "
  + "write-to-string read-from-string "
  + "string->regexp regexp? regexp->string regexp-exec regexp-replace-all "
  + "vector? make-vector vector vector-length vector-ref vector-set! vector->list "
  + "list->vector vector-fill! vector-map vector-for-each vector-append vector-copy "
  + "vector-push! "
  + "make-eq-hashtable make-eqv-hashtable make-hashtable hashtable? hashtable-size "
  + "hashtable-ref hashtable-set! hashtable-delete! hashtable-contains? hashtable-update! "
  + "hashtable-copy hashtable-clear! hashtable-keys hashtable-entries hashtable-mutable? "
  + "equal-hash string-hash string-ci-hash symbol-hash "
  + "display write newline write-char write-shared write-simple"
).split(/\s+/).filter(function (name) { return name.length > 0; }));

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

class ZincResult {
  constructor(kind, text) {
    this.kind = kind;
    this.text = text;
    Object.freeze(this);
  }
  to_write() { return "#<zinc-result " + this.kind + ">"; }
  toString() { return this.to_write(); }
}

class ZincCapabilityError extends BiwaError {
  constructor(msg) {
    super(msg);
    this.zincCode = "capability-denied";
  }
}

const zincInstallLibrary = function (state) {
  define_libfunc("error", 1, null, function (ar) {
    const parts = [ar[0] instanceof Object && ar[0].to_write ? to_display(ar[0]) : String(ar[0])];
    for (let i = 1; i < ar.length; i++) parts.push(to_write(ar[i]));
    throw new UserError(parts.join(" "));
  });
  define_libfunc("define-command", 2, 2, function (ar) {
    assert_string(ar[0]);
    assert_closure(ar[1]);
    if (state.commands.has(ar[0]))
      throw new BiwaError("define-command: command already defined", ar[0]);
    state.commands.set(ar[0], ar[1]);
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
  if (e instanceof BiwaError || e instanceof Error) return e.message;
  return to_write(e);
};

const zincCodeOf = function (e, fallback) {
  if (e && e.zincCode) return e.zincCode;
  if (e && e.message && /^interrupted/i.test(e.message)) return "timeout";
  return fallback;
};

// run(source, entryName, requestJson) -> JSON reply string.
// requestJson carries {apiVersion, command, capabilities, input, logLimit}.
return function run(source, entryName, requestJson) {
  const request = JSON.parse(requestJson);
  if (request.apiVersion !== ZINC_API_VERSION)
    return zincErrorReply("unsupported-api", "unsupported extension API version", null, 0, "");

  const state = {
    commands: new Map(),
    capabilities: new Set(request.capabilities || []),
    input: request.input || {},
    log: "",
    logLimit: request.logLimit || 0,
  };
  zincRemoveDisallowed();
  zincInstallFastSorts();
  zincInstallLibrary(state);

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
                          entryName, 0, state.log);
  }
  if (!(value instanceof ZincResult))
    return zincErrorReply("invalid-result",
                          "command returned " + to_write(value)
                            + " instead of (message ...) or (replace-selection ...)",
                          entryName, 0, state.log);

  const reply = { protocol: 1, ok: true, result: { kind: value.kind, text: value.text } };
  if (state.log) reply.log = state.log;
  return JSON.stringify(reply);
};
