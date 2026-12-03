;; Gambit side of the Gambit extension helper (plan/gambit-scheme.md, phase 2).
;; Compiled with gsc (cmake/ZincGambit.cmake, zinc_gambit_add_scheme) and linked into
;; zinc-extension-host-gambit; src/extensions/SchemeRuntimeGambit.cpp calls the c-define'd entry
;; points at the bottom. The C++ side builds the JSON replies; this file returns plain string
;; fields through zinc_gambit_field.
;;
;; Trust model: FULL ACCESS. Gambit code runs with the user's privileges through Gambit's own
;; `eval` in the interaction environment, so it can read and write files, run shell commands,
;; open network connections, use `##` names, `import` and `define-library`. There is no
;; allowlist, no restricted evaluator and no Landlock ruleset in this helper (host_main.cpp);
;; Biwa is the contained runtime. What stays:
;;  - the frame channel protection (stdio isolation in host_main.cpp),
;;  - the address-space cap and Gambit heap limit (ZINC_EXTENSION_MEMORY_MB),
;;  - the per-run deadline and the capped output buffer described below.
;;
;; Running source:
;;  - The source text is read with Gambit's `read` on a string port. Before each form the
;;    reader skips blanks and ;-comments and records (input-port-line port) (1-based): that is
;;    the line reported for the form, both for read errors and for errors raised while
;;    evaluating it. All forms are read before any is evaluated, so a syntax error anywhere
;;    stops the run before it has any effect. Block comments (#| |#) before a form can make
;;    the reported line the one where the comment starts.
;;  - Each form is evaluated with (eval form) in the interaction environment, so definitions
;;    are global and persist across evaluations of one REPL session.
;;  - Error messages are Gambit's own display-exception text.
;;  - Zinc's additions are ordinary global definitions made before user code runs: `print` and
;;    `help` everywhere, and `define-command`, `command-name`, `selection`, `replace-selection`
;;    and `message` in one-shot extension runs only (never in REPL sessions).
;;
;; Run machinery:
;;  - Each run happens in a Scheme thread. The primordial thread polls thread-join! every
;;    20 ms, draining the thread's output string port into a capped buffer, until the thread
;;    finishes or the deadline passes (the green-thread scheduler is preemptive, so a loop that
;;    never returns is still interrupted); a timed-out thread is terminated.
;;  - Results are stored in zinc-fields (a vector of strings) read by zinc_gambit_field.

(declare (standard-bindings) (extended-bindings))
(c-declare "#include <string.h>")

;; 4 kind:   "message" | "replaceSelection" (commands) or "value" (REPL; absent for void)
;; 5 text (result text or written value)     6 output   7 truncated ("1" or "")
;; 8 ended:  "1" when the heap was exhausted; the REPL session must not continue
(define zinc-field-count 9)
(define zinc-fields (make-vector zinc-field-count ""))

(define (zinc-set-field! i v) (vector-set! zinc-fields i v))

(define (zinc-reset-fields!)
  (let loop ((i 0))
    (if (< i zinc-field-count) (begin (zinc-set-field! i "") (loop (+ i 1)))))
  (zinc-set-field! 3 "0"))

(define (zinc-set-error! code message line)
  (zinc-set-field! 0 "error")
  (zinc-set-field! 1 code)
  (zinc-set-field! 2 message)
  (zinc-set-field! 3 (number->string line)))

;; ---- Errors ---------------------------------------------------------------------------------

;; ---- Errors ----------------------------------------------------------------------------------
(define-record-type zinc-capability-error
  (make-zinc-capability-error message)
  zinc-capability-error?
  (message zinc-capability-error-message))

(define (zinc-guard thunk on-error)
  (call-with-current-continuation
   (lambda (k)
     (with-exception-catcher
      (lambda (e) (k (on-error e)))
      thunk))))

(define (zinc-trim-newlines s)
  (let loop ((n (string-length s)))
    (if (and (> n 0) (char=? (string-ref s (- n 1)) #\newline))
        (loop (- n 1))
        (substring s 0 n))))

(define (zinc-written obj)
  (call-with-output-string "" (lambda (port) (write obj port))))

;; Data a program may raise; everything else raised is a Gambit exception object.
(define (zinc-plain-datum? e)
  (or (symbol? e) (number? e) (string? e) (pair? e) (vector? e) (char? e) (boolean? e)
      (null? e)))

;; The text of any raised object, as shown to the user.
(define (zinc-exception-message e)
  (cond ((zinc-capability-error? e) (zinc-capability-error-message e))
        ((zinc-api-error? e)
         (string-append (zinc-api-error-code e) ": " (zinc-api-error-message e)))
        ((zinc-plain-datum? e) (string-append "uncaught exception: " (zinc-written e)))
        (else
         (zinc-trim-newlines
          (call-with-output-string ""
            (lambda (port) (display-exception e port)))))))

(define (zinc-fail! e line)
  (zinc-set-error! (if (zinc-capability-error? e) "capability-denied" "scheme-error")
                   (zinc-exception-message e)
                   line)
  (if (heap-overflow-exception? e) (zinc-set-field! 8 "1")))

(define (zinc-skip-blanks! port)
  (let loop ()
    (let ((c (peek-char port)))
      (cond ((eof-object? c) #f)
            ((char-whitespace? c) (read-char port) (loop))
            ((char=? c #\;) (read-line port) (loop))
            (else #f)))))

;; ---- Reading ------------------------------------------------------------------------------
;; -> (ok (line . form) ...) or (syntax line . message); a parse error is reported at the line
;; where the failing form starts.
(define (zinc-read-forms source)
  (let ((port (open-input-string source)))
    (let loop ((acc '()))
      (zinc-skip-blanks! port)
      (let ((line (input-port-line port)))
        (if (eof-object? (peek-char port))
            (cons 'ok (reverse acc))
            (let ((r (zinc-guard
                      (lambda () (list 'form (read port)))
                      (lambda (e) (list 'err (zinc-exception-message e))))))
              (cond ((eq? (car r) 'err) (cons 'syntax (cons line (cadr r))))
                    ;; A trailing comment (#| |# or #;) makes `read` return eof.
                    ((and (eof-object? (cadr r)) (eof-object? (peek-char port)))
                     (cons 'ok (reverse acc)))
                    (else (loop (cons (cons line (cadr r)) acc))))))))))

;; ---- Output capture -------------------------------------------------------------------------
;; A string port per run. get-output-string returns what was written since the last call and
;; empties the port, so draining it often keeps memory bounded even for runaway output.
(define zinc-out-port (open-output-string))
(define zinc-out-chunks '())
(define zinc-out-count 0)
(define zinc-out-limit 0)
(define zinc-out-truncated #f)

(define (zinc-begin-output! limit)
  (zinc-take-output!)  ; discard anything an earlier evaluation left behind
  (set! zinc-out-chunks '())
  (set! zinc-out-count 0)
  (set! zinc-out-limit limit)
  (set! zinc-out-truncated #f))

;; The text written to the capture port since the last call. A thread stopped inside a write
;; (timeout, heap overflow) can leave the port's mutex abandoned; the port is then replaced by a
;; fresh one and the evaluation's output is marked truncated.
(define (zinc-take-output!)
  (zinc-guard
   (lambda () (get-output-string zinc-out-port))
   (lambda (e)
     (set! zinc-out-port (open-output-string))
     (set! zinc-out-truncated #t)
     "")))

(define (zinc-drain-output!)
  (let* ((s (zinc-take-output!))
         (n (string-length s))
         (room (- zinc-out-limit zinc-out-count)))
    (cond ((= n 0) #f)
          ((> n room)
           (set! zinc-out-truncated #t)
           (if (> room 0)
               (begin (set! zinc-out-chunks (cons (substring s 0 room) zinc-out-chunks))
                      (set! zinc-out-count zinc-out-limit))))
          (else
           (set! zinc-out-chunks (cons s zinc-out-chunks))
           (set! zinc-out-count (+ zinc-out-count n))))))

(define (zinc-collect-output!)
  (zinc-set-field! 6 (apply string-append (reverse zinc-out-chunks)))
  (zinc-set-field! 7 (if zinc-out-truncated "1" "")))


;; ---- Running with a deadline ----------------------------------------------------------------
;; Runs thunk in a thread with output and stdin redirected. Returns 'done or 'timeout. The
;; thunk must handle its own errors; one that escapes becomes a scheme-error.
(define (zinc-run-with-deadline! thunk timeout-ms)
  (let* ((in-port (open-input-string ""))
         (t (make-thread
             (lambda ()
               (parameterize ((current-output-port zinc-out-port)
                              (current-error-port zinc-out-port)
                              (current-input-port in-port))
                 (zinc-guard thunk (lambda (e) (zinc-fail! e 0)))))
             'zinc-eval))
         ;; timeout-ms 0: no deadline (unlimited evaluation, and init files).
         (deadline (and (> timeout-ms 0) (+ (real-time) (/ timeout-ms 1000.)))))
    (thread-start! t)
    (let loop ()
      (let* ((left (if deadline (- deadline (real-time)) 1.))
             (r (zinc-guard
                 (lambda () (thread-join! t (max 0. (min .02 left)) 'zinc-pending))
                 (lambda (e)
                   (cons 'zinc-failed (if (uncaught-exception? e) (uncaught-exception-reason e) e))))))
        (zinc-drain-output!)
        (cond ((and (pair? r) (eq? (car r) 'zinc-failed))
               ;; The thread died with an exception nobody handled, or this thread ran out of
               ;; heap while waiting: stop the thread and report the failure.
               (thread-terminate! t)
               (if (string=? (vector-ref zinc-fields 0) "")
                   (zinc-fail! (cdr r) 0))
               'done)
              ((not (eq? r 'zinc-pending)) 'done)
              ((and deadline (<= left 0.))
               (thread-terminate! t)
               (zinc-drain-output!)
               'timeout)
              (else (loop)))))))

(define (zinc-finish! status)
  (zinc-collect-output!)
  (if (eq? status 'timeout)
      (begin (zinc-set-field! 0 "timeout")
             (zinc-set-field! 1 "timeout")
             (zinc-set-field! 2 "evaluation did not finish in time")))
  (cond ((string=? (vector-ref zinc-fields 0) "ok") 0)
        ((string=? (vector-ref zinc-fields 0) "timeout") 2)
        (else 1)))

;; ---- Zinc additions ---------------------------------------------------------------------------
;; Ordinary global definitions made before user code runs (the user may redefine them).
(define (zinc-define-global! name value)
  (eval (list 'define name (list 'quote value))))


;; ---- Windows: process-status --------------------------------------------------------------------
;; On MinGW builds Gambit's own `##process-status` hangs forever when it runs in any thread but
;; the primordial one (every evaluation here does): the process device's timer event never fires
;; (reproduced with plain gsi). Process exit is only noticed by polling GetExitCodeProcess, which
;; `##os-device-process-status` does. So on Windows `##process-status`, used by `process-status`,
;; `shell-command` and by Gambit's module installer (git clone), is replaced by a loop that polls
;; that and sleeps 10 ms between polls (other threads keep running). Unix is not touched.
(c-declare "static int zinc_is_windows(void) {\n#ifdef _WIN32\n  return 1;\n#else\n  return 0;\n#endif\n}\n")
(define zinc-windows? ((c-lambda () bool "___return(zinc_is_windows());")))

(define zinc-no-timeout-val (list 'no-timeout-val))

(define (zinc-windows-process-status port #!optional (absrel-timeout #f) (timeout-val zinc-no-timeout-val))
  (let ((deadline (cond ((not absrel-timeout) #f)
                        ((real? absrel-timeout) (+ (real-time) absrel-timeout))
                        (else (time->seconds absrel-timeout)))))
    (let loop ()
      (let ((result (##os-device-process-status (##port-device port))))
        (cond ((##fixnum? result)
               (if (##fx< result 0)
                   (##raise-os-io-exception port #f result 'process-status port)
                   result))
              ((and deadline (>= (real-time) deadline))
               (if (eq? timeout-val zinc-no-timeout-val)
                   (##raise-unterminated-process-exception port 'process-status port timeout-val)
                   timeout-val))
              (else (thread-sleep! 0.01) (loop)))))))

(if zinc-windows?
    (##global-var-set! (##make-global-var '##process-status) zinc-windows-process-status))

(define (zinc-print . args) (for-each display args) (newline))

(define (zinc-match-at? str i sep m)
  (let loop ((k 0))
    (or (= k m)
        (and (char=? (string-ref str (+ i k)) (string-ref sep k))
             (loop (+ k 1))))))

;; (string-split str sep): sep is a string (or char); splits at every occurrence like
;; JavaScript's String.split; "" gives (""); an empty separator gives one string per char.
(define (zinc-string-split str sep)
  (let* ((sep (if (char? sep) (string sep) sep))
         (n (string-length str))
         (m (string-length sep)))
    (if (= m 0)
        (map string (string->list str))
        (let loop ((start 0) (i 0) (acc '()))
          (cond ((> (+ i m) n)
                 (reverse (cons (substring str start n) acc)))
                ((zinc-match-at? str i sep m)
                 (loop (+ i m) (+ i m) (cons (substring str start i) acc)))
                (else (loop start (+ i 1) acc)))))))

(define (zinc-string-join strs . rest)
  (let ((sep (if (pair? rest) (car rest) " ")))
    (call-with-output-string ""
      (lambda (port)
        (if (pair? strs)
            (begin
              (write-string (car strs) port)
              (for-each (lambda (s) (write-string sep port) (write-string s port)) (cdr strs))))))))


(define zinc-help-url "https://gambitscheme.org/latest/manual/")

(define zinc-help-entries
  '((print . "(print obj ...): displays each argument, then a newline.")
    (string-split . "(string-split string separator): splits at every occurrence of the separator (a string or character), like JavaScript's split. Also in Biwa, for shared extensions.")
    (string-join . "(string-join strings [separator]): joins strings with the separator (default a space). Also in Biwa.")
    (zinc-call . "(zinc-call method params): calls the Zinc application API from a cell, e.g. (zinc-call \"blocks.insert\" '((\"position\" . \"after\") (\"target\" . ((\"kind\" . \"origin\"))) (\"blocks\" . #(((\"type\" . \"code\") (\"text\" . \"hi\")))))). Objects are association lists with string keys, arrays are vectors, null is the symbol null. Returns the decoded result or raises a zinc-api-error. Gambit cells only; not available in init.scm. See docs/application-api.md.")
    (zinc-context . "(zinc-context): the cell's origin as an association list: workspace, pageId, blockHandle, generation. Same as (zinc-call \"context.get\" '()).")
    (zinc-api-error? . "(zinc-api-error? obj): true for the condition raised when a zinc-call fails. Accessors: zinc-api-error-code (a string such as \"stale-target\"), zinc-api-error-message, zinc-api-error-details (an alist).")
    (zinc-api-error-code . "(zinc-api-error-code e): the error code of a zinc-api-error, e.g. \"stale-target\", \"permission-denied\", \"invalid-arguments\".")
    (zinc-api-error-message . "(zinc-api-error-message e): the human-readable message of a zinc-api-error.")
    (zinc-api-error-details . "(zinc-api-error-details e): the details of a zinc-api-error as an association list ('() when none).")
    (help . "(help): lists Zinc's additions. (help 'name): describes one of them.")
    (define-command . "(define-command \"name\" thunk): registers an extension command; the thunk returns (message text) or (replace-selection text). Extension runs only.")
    (command-name . "(command-name): the name of the command being run. Extension runs only.")
    (selection . "(selection): the selected text; needs the selection.read capability. Extension runs only.")
    (replace-selection . "(replace-selection text): a command result that replaces the selection; needs the selection.replace capability. Extension runs only.")
    (message . "(message text): a command result that shows text to the user. Extension runs only.")
    (show-dialog . "(show-dialog title element ...): a command result that asks the user in a Zinc dialog; needs ui.dialog. Elements: ui-text, ui-input, ui-textarea, ui-choice, ui-checkbox, and ui-submit buttons (default: OK). Zinc then runs the command again with (dialog-button) and (dialog-value 'id). Extension runs only.")
    (update-panel . "(update-panel 'panel-id element ...): a command result that replaces the content of one of the package's panels; needs ui.panel. Elements: ui-heading, ui-text, ui-list, ui-table, ui-code, ui-button. Extension runs only.")
    (set-status . "(set-status 'item-id text): a command result that sets one of the package's status bar items; needs ui.statusBar. Extension runs only.")
    (effects . "(effects result ...): one command result made of several (for example update-panel and set-status). Extension runs only.")
    (ui-text . "(ui-text text): a paragraph of plain text, for dialogs and panels.")
    (ui-heading . "(ui-heading text): a panel heading.")
    (ui-code . "(ui-code text): monospace plain text for a panel.")
    (ui-list . "(ui-list '(\"item\" ...)): a bulleted list for a panel.")
    (ui-table . "(ui-table '(\"column\" ...) '((\"cell\" ...) ...)): a table for a panel; every row needs one string per column.")
    (ui-button . "(ui-button label 'command): a panel button that runs another command of the same package.")
    (ui-input . "(ui-input 'id label [default]): a one-line text field in a dialog.")
    (ui-textarea . "(ui-textarea 'id label [default]): a multi-line text field in a dialog.")
    (ui-choice . "(ui-choice 'id label '(\"option\" ...) [default]): a drop-down in a dialog.")
    (ui-checkbox . "(ui-checkbox 'id label [#t]): a check box in a dialog.")
    (ui-submit . "(ui-submit label 'id): a dialog button; (dialog-button) returns its id on the next run.")
    (dialog-button . "(dialog-button): the id of the dialog button the user pressed, or #f when the command was not run from a dialog. Extension runs only.")
    (dialog-input . "(dialog-input): an alist of (id . value) for the dialog the user submitted, or #f. Extension runs only.")
    (dialog-value . "(dialog-value 'id): what the user entered for that element (a string, or #t/#f for a check box), or #f. Extension runs only.")))

(define zinc-extension-names
  '(define-command command-name selection replace-selection message show-dialog update-panel set-status
    effects ui-text ui-heading ui-code ui-list ui-table ui-button ui-input ui-textarea ui-choice
    ui-checkbox ui-submit dialog-button dialog-input dialog-value))

(define zinc-commands-installed #f)

(define (zinc-help . args)
  (cond ((null? args)
         (display "Zinc Scheme REPL: Gambit with full access to this computer.\n")
         (display "Zinc adds: print, help, string-split, string-join, zinc-call, zinc-context, zinc-api-error?")
         (if zinc-commands-installed
             (for-each (lambda (n) (display ", ") (display n)) zinc-extension-names))
         (newline)
         (display "Everything else is Gambit Scheme; see ")
         (display zinc-help-url)
         (newline))
        (else
         (let* ((name (car args))
                (entry (and (symbol? name) (assq name zinc-help-entries))))
           (cond ((and entry (or zinc-commands-installed
                                 (memq name '(print help string-split string-join zinc-call zinc-context
                                             zinc-api-error? zinc-api-error-code
                                             zinc-api-error-message zinc-api-error-details))))
                  (display (cdr entry)) (newline))
                 (else
                  (display name)
                  (display ": not a Zinc addition; see the Gambit manual at ")
                  (display zinc-help-url)
                  (newline)))))))

;; ---- Editor assistance ------------------------------------------------------------------------
;; Names bound in the session that user code defined, for completion and hover (ReplProtocol.hpp,
;; "Assist"). The global variable table is read with ##global-var-table-foldl, which looks at each
;; symbol's global variable and whether it is unbound; nothing here calls a procedure of the
;; session, forces a promise or prints a value. A baseline of the names bound when the prelude was
;; made tells user definitions from the runtime's own (those come from the app's static catalogue).
(define zinc-baseline-names #f)

(define (zinc-bound-global-symbols)
  (##global-var-table-foldl (lambda (acc sym) (cons sym acc)) '()))

(define (zinc-snapshot-baseline!)
  (let ((table (make-table test: eq?)))
    (for-each (lambda (sym) (table-set! table sym #t)) (zinc-bound-global-symbols))
    (set! zinc-baseline-names table)))

(define (zinc-string-prefix? prefix str)
  (let ((n (string-length prefix)))
    (and (<= n (string-length str))
         (let loop ((i 0))
           (or (= i n)
               (and (char=? (string-ref prefix i) (string-ref str i)) (loop (+ i 1))))))))

(define (zinc-plain-name? name)
  (let loop ((i 0))
    (or (= i (string-length name))
        (and (char>? (string-ref name i) #\x1f)
             (not (char=? (string-ref name i) #\x7f))
             (loop (+ i 1))))))

(define (zinc-user-global? sym)
  (and zinc-baseline-names
       (not (table-ref zinc-baseline-names sym #f))
       (let ((name (symbol->string sym)))
         (and (not (zinc-string-prefix? "##" name)) (zinc-plain-name? name)))))

(define (zinc-global-kind sym)
  (let ((value (##global-var-ref sym)))
    (cond ((##procedure? value) "procedure")
          ((##promise? value) "promise")
          (else "variable"))))

;; "name TAB kind NEWLINE" per user global starting with `prefix`, at most `limit` of them.
(define (zinc-live-completions prefix limit)
  (call-with-output-string ""
    (lambda (port)
      (let loop ((syms (zinc-bound-global-symbols)) (n 0))
        (if (and (pair? syms) (< n limit))
            (let ((sym (car syms)))
              (if (and (zinc-user-global? sym)
                       (zinc-string-prefix? prefix (symbol->string sym)))
                  (begin (write-string (symbol->string sym) port)
                         (write-char #\tab port)
                         (write-string (zinc-global-kind sym) port)
                         (write-char #\newline port)
                         (loop (cdr syms) (+ n 1)))
                  (loop (cdr syms) n))))))))

;; "name TAB kind" when `name` is a user global, else "".
(define (zinc-live-hover name)
  (let ((sym (string->symbol name)))
    (if (and (##global-var? sym)
             (not (##unbound? (##global-var-ref sym)))
             (zinc-user-global? sym))
        (string-append name "\t" (zinc-global-kind sym))
        "")))

;; ---- Application API bridge (plan/application-api.md, milestone 3) ---------------------------------
;; (zinc-call method params) sends one application request to the app over the helper's private
;; frame channel and returns the decoded result, or raises a zinc-api-error. (zinc-context) is
;; (zinc-call "context.get" '()). Encoding (docs/application-api.md section 13):
;;   JSON null <-> the symbol null; true/false <-> #t/#f; integers within +/-2^53 <-> exact integers,
;;   other numbers <-> flonums; string <-> string; array <-> VECTOR; object <-> alist of
;;   (string . value) pairs ('() is the empty object, #() the empty array).
;; The frames never pass through Scheme output ports and the channel descriptors are not Scheme
;; objects: the C++ side owns them (SchemeRuntimeGambit.cpp), Scheme code only calls the five
;; c-lambdas below, which user code can reach by name only because this runtime has full access
;; anyway. Calls are serialized by a mutex; a call from the thread that already has one in flight is
;; rejected with document-busy. While waiting for the reply the thread polls with thread-sleep!, so
;; other Scheme threads, the evaluation deadline and thread-terminate! keep working.
(c-declare "#include <stdint.h>\nextern int zinc_host_api_available(void);\nextern uint64_t zinc_host_api_stage(int size);\nextern int zinc_host_api_send(int method_len, int params_len);\nextern int zinc_host_api_wait(int timeout_ms);\nextern int zinc_host_api_reply_size(void);\nextern uint64_t zinc_host_api_reply_address(void);\n")

(define zinc-host-api-available
  (c-lambda () int "___result = zinc_host_api_available();"))
(define zinc-host-api-stage
  (c-lambda (int) unsigned-int64 "___result = zinc_host_api_stage(___arg1);"))
(define zinc-host-api-send
  (c-lambda (int int) int "___result = zinc_host_api_send(___arg1, ___arg2);"))
(define zinc-host-api-wait
  (c-lambda (int) int "___result = zinc_host_api_wait(___arg1);"))
(define zinc-host-api-reply-size
  (c-lambda () int "___result = zinc_host_api_reply_size();"))
(define zinc-host-api-reply-address
  (c-lambda () unsigned-int64 "___result = zinc_host_api_reply_address();"))

(define-record-type zinc-api-error
  (make-zinc-api-error code message details)
  zinc-api-error?
  (code zinc-api-error-code)
  (message zinc-api-error-message)
  (details zinc-api-error-details))

(define (zinc-api-raise code message . details)
  (raise (make-zinc-api-error code message details)))

;; What the evaluation currently running is: 'eval (a cell), 'init, 'command or 'none.
(define zinc-api-phase 'none)
(define zinc-api-mutex (make-mutex 'zinc-api))
(define zinc-api-max-depth 64)

(define (zinc-enc-fail path what)
  (zinc-api-raise "invalid-arguments"
                  (string-append "cannot send " what " (at " path ")")
                  (cons "path" path) (cons "reason" "unencodable-value")))

(define (zinc-enc-key k path)
  (cond ((string? k) k)
        ((symbol? k) (symbol->string k))
        (else (zinc-enc-fail path "an object key that is not a string or symbol"))))

(define (zinc-enc-string s port path)
  (string-for-each
   (lambda (c)
     (let ((n (char->integer c)))
       (if (or (and (>= n #xD800) (<= n #xDFFF)) (> n #x10FFFF))
           (zinc-enc-fail path "a string with a character that is not a Unicode scalar value"))))
   s)
  (zinc-json-write-string s port))

;; Gambit prints flonums like ".5", "-.5", "100." and "1.e5"; JSON needs a digit on both sides.
(define (zinc-flonum->json v port)
  (let* ((s (number->string v)) (n (string-length s)))
    (let loop ((i 0))
      (if (< i n)
          (let ((c (string-ref s i)))
            (if (and (char=? c #\.) (or (= i 0) (char=? (string-ref s (- i 1)) #\-)))
                (write-char #\0 port))
            (write-char c port)
            (if (and (char=? c #\.)
                     (or (= (+ i 1) n) (char=? (string-ref s (+ i 1)) #\e)))
                (write-char #\0 port))
            (loop (+ i 1)))))))

(define (zinc-enc v port path depth)
  (if (> depth zinc-api-max-depth) (zinc-enc-fail path "data nested too deeply"))
  (cond ((string? v) (zinc-enc-string v port path))
        ((eq? v #t) (write-string "true" port))
        ((eq? v #f) (write-string "false" port))
        ((eq? v 'null) (write-string "null" port))
        ((null? v) (write-string "{}" port))
        ((and (integer? v) (exact? v))
         (if (<= (abs v) 9007199254740991)
             (write v port)
             (zinc-enc-fail path "an integer beyond +/-2^53")))
        ((and (real? v) (not (exact? v)))
         (if (and (= v v) (< (abs v) +inf.0))
             (zinc-flonum->json v port)
             (zinc-enc-fail path "a number that is not finite")))
        ((vector? v)
         (write-char #\[ port)
         (let loop ((i 0))
           (if (< i (vector-length v))
               (begin
                 (if (> i 0) (write-char #\, port))
                 (zinc-enc (vector-ref v i) port
                           (string-append path "[" (number->string i) "]") (+ depth 1))
                 (loop (+ i 1)))))
         (write-char #\] port))
        ((pair? v)
         (write-char #\{ port)
         (let loop ((l v) (seen '()))
           (cond ((null? l) #t)
                 ((and (pair? l) (pair? (car l)))
                  (let* ((key (zinc-enc-key (caar l) path))
                         (sub (string-append path "." key)))
                    (if (member key seen) (zinc-enc-fail sub "an object with a duplicate key"))
                    (if (pair? seen) (write-char #\, port))
                    (zinc-enc-string key port sub)
                    (write-char #\: port)
                    (zinc-enc (cdar l) port sub (+ depth 1))
                    (loop (cdr l) (cons key seen))))
                 (else
                  (zinc-enc-fail path "a list that is not an association list (arrays are vectors)"))))
         (write-char #\} port))
        (else (zinc-enc-fail path "a value that has no JSON form"))))

(define (zinc-json-encode v)
  (call-with-output-string "" (lambda (port) (zinc-enc v port "params" 0))))

;; ---- JSON text from the app -> Scheme data ----
(define (zinc-json-decode text)
  (let ((n (string-length text)) (i 0))
    (define (bad what)
      (zinc-api-raise "internal-error" (string-append "the application reply is not valid JSON: " what)))
    (define (peek) (if (< i n) (string-ref text i) #\nul))
    (define (next!) (let ((c (peek))) (set! i (+ i 1)) c))
    (define (skip!)
      (let loop ()
        (if (and (< i n) (char-whitespace? (peek))) (begin (set! i (+ i 1)) (loop)))))
    (define (expect! c) (if (char=? (next!) c) #t (bad (string c))))
    (define (word! w v)
      (let ((m (string-length w)))
        (if (and (<= (+ i m) n) (string=? (substring text i (+ i m)) w))
            (begin (set! i (+ i m)) v)
            (bad w))))
    (define (hex4!)
      (if (> (+ i 4) n) (bad "\\u escape"))
      (let ((v (string->number (substring text i (+ i 4)) 16)))
        (if (not v) (bad "\\u escape"))
        (set! i (+ i 4))
        v))
    (define (parse-string)
      (expect! #\")
      (call-with-output-string ""
        (lambda (port)
          (let loop ()
            (let ((c (next!)))
              (cond ((char=? c #\") #t)
                    ((char=? c #\\)
                     (let ((e (next!)))
                       (cond ((char=? e #\n) (write-char #\newline port))
                             ((char=? e #\t) (write-char #\tab port))
                             ((char=? e #\r) (write-char #\return port))
                             ((char=? e #\b) (write-char (integer->char 8) port))
                             ((char=? e #\f) (write-char (integer->char 12) port))
                             ((char=? e #\u)
                              (let ((hi (hex4!)))
                                (if (and (>= hi #xD800) (<= hi #xDBFF)
                                         (< (+ i 1) n) (char=? (peek) #\\)
                                         (char=? (string-ref text (+ i 1)) #\u))
                                    (begin
                                      (set! i (+ i 2))
                                      (let ((lo (hex4!)))
                                        (write-char (integer->char
                                                     (+ #x10000 (* (- hi #xD800) #x400) (- lo #xDC00)))
                                                    port)))
                                    (write-char (integer->char hi) port))))
                             (else (write-char e port))))
                     (loop))
                    ((and (>= i n) (not (char=? c #\"))) (bad "unterminated string"))
                    (else (write-char c port) (loop))))))))
    (define (parse-number)
      (let ((start i))
        (let loop ()
          (if (and (< i n) (memv (peek) '(#\- #\+ #\. #\e #\E #\0 #\1 #\2 #\3 #\4 #\5 #\6 #\7 #\8 #\9)))
              (begin (set! i (+ i 1)) (loop))))
        (let ((v (string->number (substring text start i))))
          (cond ((not v) (bad "number"))
                ((and (exact? v) (integer? v))
                 (if (<= (abs v) 9007199254740991) v (exact->inexact v)))
                (else (exact->inexact v))))))
    (define (parse-value)
      (skip!)
      (let ((c (peek)))
        (cond ((char=? c #\") (parse-string))
              ((char=? c #\{)
               (set! i (+ i 1))
               (skip!)
               (if (char=? (peek) #\})
                   (begin (set! i (+ i 1)) '())
                   (let loop ((acc '()))
                     (skip!)
                     (let ((key (parse-string)))
                       (skip!)
                       (expect! #\:)
                       (let* ((v (parse-value)) (acc (cons (cons key v) acc)))
                         (skip!)
                         (let ((d (next!)))
                           (cond ((char=? d #\,) (loop acc))
                                 ((char=? d #\}) (reverse acc))
                                 (else (bad "object")))))))))
              ((char=? c #\[)
               (set! i (+ i 1))
               (skip!)
               (if (char=? (peek) #\])
                   (begin (set! i (+ i 1)) (vector))
                   (let loop ((acc '()))
                     (let* ((v (parse-value)) (acc (cons v acc)))
                       (skip!)
                       (let ((d (next!)))
                         (cond ((char=? d #\,) (loop acc))
                               ((char=? d #\]) (list->vector (reverse acc)))
                               (else (bad "array"))))))))
              ((char=? c #\t) (word! "true" #t))
              ((char=? c #\f) (word! "false" #f))
              ((char=? c #\n) (word! "null" 'null))
              (else (parse-number)))))
    (let ((v (parse-value)))
      (skip!)
      (if (< i n) (bad "trailing characters"))
      v)))

(define (zinc-api-unavailable-error)
  (cond ((= (zinc-host-api-available) 0)
         (zinc-api-raise "unsupported-operation" "this helper has no application API"))
        ((eq? zinc-api-phase 'init)
         (zinc-api-raise "permission-denied"
                         "the application API is not available while the init file loads"))
        (else
         (zinc-api-raise "permission-denied"
                         "the application API is only available while a cell or command runs"))))

(define (zinc-api-reply-text)
  (let* ((n (zinc-host-api-reply-size)) (v (make-u8vector n 0)))
    (if (> n 0) (zinc-copy-in (zinc-host-api-reply-address) v n))
    (utf8->string v)))

;; One exchange, with the mutex held: send, then poll for the reply.
(define (zinc-api-exchange method json)
  (let* ((mb (string->utf8 method))
         (pb (string->utf8 json))
         (ml (u8vector-length mb))
         (pl (u8vector-length pb))
         (address (zinc-host-api-stage (+ ml pl))))
    (zinc-copy-out mb address ml)
    (zinc-copy-out pb (+ address ml) pl)
    (let ((rc (zinc-host-api-send ml pl)))
      (cond ((= rc 2) (zinc-api-raise "invalid-arguments" "the parameters are not a JSON object"))
            ((= rc 3) (zinc-api-raise "limit-exceeded" "the request is larger than the frame limit"))
            ((not (= rc 0)) (zinc-api-raise "workspace-unavailable" "the application is not reachable"))))
    (let loop ()
      (let ((r (zinc-host-api-wait 5)))
        (cond ((= r 1) (zinc-json-decode (zinc-api-reply-text)))
              ((= r 0) (thread-sleep! 0.001) (loop))
              (else (zinc-api-raise "workspace-unavailable"
                                    "the application closed the connection")))))))

(define (zinc-api-call method params)
  (let ((name (cond ((string? method) method)
                    ((symbol? method) (symbol->string method))
                    (else (zinc-api-raise "invalid-arguments" "zinc-call: the method must be a string")))))
    (if (not (or (eq? zinc-api-phase 'eval) (eq? zinc-api-phase 'command)))
        (zinc-api-unavailable-error))
    (if (= (zinc-host-api-available) 0) (zinc-api-unavailable-error))
    (let ((json (zinc-json-encode params)))
      (if (eq? (mutex-state zinc-api-mutex) (current-thread))
          (zinc-api-raise "document-busy" "an application call from this thread is already running"))
      (mutex-lock! zinc-api-mutex)
      (let ((reply (dynamic-wind
                    (lambda () #f)
                    (lambda () (zinc-api-exchange name json))
                    (lambda () (mutex-unlock! zinc-api-mutex)))))
        (let ((ok (assoc "ok" reply)))
          (if (and ok (eq? (cdr ok) #t))
              (let ((r (assoc "result" reply))) (if r (cdr r) '()))
              (let* ((e (let ((x (assoc "error" reply))) (if x (cdr x) '())))
                     (field (lambda (k d) (let ((x (assoc k e))) (if x (cdr x) d)))))
                (raise (make-zinc-api-error (field "code" "internal-error")
                                            (field "message" "")
                                            (field "details" '()))))))))))

(define (zinc-api-context) (zinc-api-call "context.get" '()))

;; Runs thunk with the API phase set (what zinc-call checks), and 'none afterwards.
(define (zinc-in-api-phase phase thunk)
  (set! zinc-api-phase phase)
  (let ((r (thunk)))
    (set! zinc-api-phase 'none)
    r))

(define zinc-prelude-ready #f)
(define (zinc-ensure-prelude!)
  (if (not zinc-prelude-ready)
      (begin (##set-module-search-order! '("~~lib" "~~userlib"))  ; gsi's default; not set when embedded
             (zinc-define-global! 'print zinc-print)
             (zinc-define-global! 'help zinc-help)
             (zinc-define-global! 'string-split zinc-string-split)
             (zinc-define-global! 'string-join zinc-string-join)
             (zinc-define-global! 'zinc-call zinc-api-call)
             (zinc-define-global! 'zinc-context zinc-api-context)
             (zinc-define-global! 'zinc-api-error? zinc-api-error?)
             (zinc-define-global! 'zinc-api-error-code zinc-api-error-code)
             (zinc-define-global! 'zinc-api-error-message zinc-api-error-message)
             (zinc-define-global! 'zinc-api-error-details zinc-api-error-details)
             (zinc-snapshot-baseline!)
             (set! zinc-prelude-ready #t))))

;; Evaluates one top-level form in the interaction environment.
(define (zinc-eval-toplevel form) (eval form))

;; ---- Extension command library (one-shot runs only) -----------------------------------------
(define-record-type zinc-result
  (make-zinc-result kind text wire)
  zinc-result?
  (kind zinc-result-kind)
  (text zinc-result-text)
  (wire zinc-result-wire))   ; #f, or the zinc-obj of a declarative UI result

;; ---- Declarative UI (data only; the host validates and draws it) -------------------------------
;; JSON objects are zinc-obj records (an alist), arrays are lists, strings and booleans as usual.
(define-record-type zinc-obj
  (make-zinc-obj pairs)
  zinc-obj?
  (pairs zinc-obj-pairs))

(define (zinc-o . kvs)
  (make-zinc-obj
   (let loop ((l kvs))
     (if (null? l) '() (cons (cons (car l) (cadr l)) (loop (cddr l)))))))

;; A UI element: role is one of dialog, panel, both, submit; obj is its wire object.
(define-record-type zinc-element
  (make-zinc-element role obj)
  zinc-element?
  (role zinc-element-role)
  (obj zinc-element-obj))

(define (zinc-json-write-string s port)
  (write-char #\" port)
  (string-for-each
   (lambda (c)
     (let ((n (char->integer c)))
       (cond ((char=? c #\") (write-string "\\\"" port))
             ((char=? c #\\) (write-string "\\\\" port))
             ((< n 32)
              (write-string "\\u00" port)
              (if (< n 16) (write-char #\0 port))
              (write-string (number->string n 16) port))
             (else (write-char c port)))))
   s)
  (write-char #\" port))

(define (zinc-json-write v port)
  (cond ((string? v) (zinc-json-write-string v port))
        ((eq? v #t) (write-string "true" port))
        ((eq? v #f) (write-string "false" port))
        ((zinc-obj? v)
         (write-char #\{ port)
         (let loop ((l (zinc-obj-pairs v)) (first #t))
           (if (pair? l)
               (begin
                 (if (not first) (write-char #\, port))
                 (zinc-json-write-string (caar l) port)
                 (write-char #\: port)
                 (zinc-json-write (cdar l) port)
                 (loop (cdr l) #f))))
         (write-char #\} port))
        ((list? v)
         (write-char #\[ port)
         (let loop ((l v) (first #t))
           (if (pair? l)
               (begin
                 (if (not first) (write-char #\, port))
                 (zinc-json-write (car l) port)
                 (loop (cdr l) #f))))
         (write-char #\] port))
        (else (error "internal: cannot write as JSON" v))))

(define (zinc-json v)
  (call-with-output-string "" (lambda (port) (zinc-json-write v port))))

;; The wire object of a result.
(define (zinc-result-object r)
  (or (zinc-result-wire r)
      (zinc-o "kind" (zinc-result-kind r) "text" (zinc-result-text r))))

;; The answer to this command's own earlier dialog. The host passes it as
;; button;id|s|hex(value);id|b|1 ... (text values hex-encoded so any character survives).
(define zinc-dialog-button #f)
(define zinc-dialog-values '())
(define zinc-caps '())

(define (zinc-unhex s)
  (let* ((n (quotient (string-length s) 2))
         (v (make-u8vector n 0)))
    (do ((i 0 (+ i 1))) ((= i n) (utf8->string v))
      (u8vector-set! v i (string->number (substring s (* 2 i) (+ 2 (* 2 i))) 16)))))

(define (zinc-set-dialog! str)
  (set! zinc-dialog-button #f)
  (set! zinc-dialog-values '())
  (if (> (string-length str) 0)
      (let ((records (zinc-string-split str ";")))
        (set! zinc-dialog-button (string->symbol (car records)))
        (set! zinc-dialog-values
              (map (lambda (r)
                     (let ((f (zinc-string-split r "|")))
                       (cons (string->symbol (car f))
                             (if (string=? (cadr f) "b")
                                 (string=? (caddr f) "1")
                                 (zinc-unhex (caddr f))))))
                   (cdr records))))))

(define zinc-commands (make-table test: equal?))   ; name -> (proc . line of its define-command)
(define zinc-cap-read #f)
(define zinc-cap-replace #f)
(define zinc-input-command "")
(define zinc-input-selection "")
(define zinc-current-line 0)


(define (zinc-need-cap! who capability)
  (if (not (member capability zinc-caps))
      (raise (make-zinc-capability-error
              (string-append (symbol->string who) ": command lacks the " capability " capability")))))

(define (zinc-ui-string who v)
  (if (not (string? v)) (error (string-append (symbol->string who) ": expected a string") v))
  v)

(define (zinc-ui-name who v)
  (cond ((symbol? v) (symbol->string v))
        ((string? v) v)
        (else (error (string-append (symbol->string who) ": expected a symbol or string") v))))

(define (zinc-ui-strings who v)
  (if (not (list? v)) (error (string-append (symbol->string who) ": expected a list of strings") v))
  (map (lambda (x) (zinc-ui-string who x)) v))

(define (zinc-ui-element role obj) (make-zinc-element role obj))

(define (zinc-ui-input who id label rest multiline?)
  (zinc-ui-element
   'dialog
   (apply zinc-o
          (append (list "type" "input" "id" (zinc-ui-name who id) "label" (zinc-ui-string who label))
                  (if (pair? rest) (list "default" (zinc-ui-string who (car rest))) '())
                  (if multiline? (list "multiline" #t) '())))))

;; Elements given one by one or as lists of them; `roles` says which may appear here.
(define (zinc-ui-elements who items roles)
  (let loop ((items items) (acc '()))
    (cond ((null? items) (reverse acc))
          ((zinc-element? (car items))
           (if (not (memq (zinc-element-role (car items)) roles))
               (error (string-append (symbol->string who) ": element not allowed here")
                      (zinc-element-obj (car items))))
           (loop (cdr items) (cons (car items) acc)))
          ((list? (car items))
           (loop (append (car items) (cdr items)) acc))
          (else (error (string-append (symbol->string who) ": expected a ui-... element") (car items))))))

(define (zinc-install-library!)
  (set! zinc-commands-installed #t)
  (for-each
   (lambda (p) (zinc-define-global! (car p) (cdr p)))
   (list
    (cons 'define-command
          (lambda (name proc)
            (if (not (string? name)) (error "define-command: expected a string" name))
            (if (not (procedure? proc)) (error "define-command: expected a procedure" proc))
            (if (table-ref zinc-commands name #f)
                (error "define-command: command already defined" name))
            (table-set! zinc-commands name (cons proc zinc-current-line))))
    (cons 'command-name (lambda () zinc-input-command))
    (cons 'selection
          (lambda ()
            (if (not zinc-cap-read)
                (raise (make-zinc-capability-error
                        "selection: command lacks the selection.read capability")))
            zinc-input-selection))
    (cons 'ui-text (lambda (t) (zinc-ui-element 'both (zinc-o "type" "text" "text" (zinc-ui-string 'ui-text t)))))
    (cons 'ui-heading (lambda (t) (zinc-ui-element 'panel (zinc-o "type" "heading" "text" (zinc-ui-string 'ui-heading t)))))
    (cons 'ui-code (lambda (t) (zinc-ui-element 'panel (zinc-o "type" "code" "text" (zinc-ui-string 'ui-code t)))))
    (cons 'ui-list (lambda (items) (zinc-ui-element 'panel (zinc-o "type" "list" "items" (zinc-ui-strings 'ui-list items)))))
    (cons 'ui-table
          (lambda (columns rows)
            (if (not (list? rows)) (error "ui-table: expected a list of rows" rows))
            (zinc-ui-element 'panel
                             (zinc-o "type" "table"
                                     "columns" (zinc-ui-strings 'ui-table columns)
                                     "rows" (map (lambda (row) (zinc-ui-strings 'ui-table row)) rows)))))
    (cons 'ui-button
          (lambda (label command)
            (zinc-ui-element 'panel (zinc-o "type" "button" "label" (zinc-ui-string 'ui-button label)
                                            "command" (zinc-ui-name 'ui-button command)))))
    (cons 'ui-input (lambda (id label . rest) (zinc-ui-input 'ui-input id label rest #f)))
    (cons 'ui-textarea (lambda (id label . rest) (zinc-ui-input 'ui-textarea id label rest #t)))
    (cons 'ui-choice
          (lambda (id label options . rest)
            (zinc-ui-element
             'dialog
             (apply zinc-o
                    (append (list "type" "choice" "id" (zinc-ui-name 'ui-choice id)
                                  "label" (zinc-ui-string 'ui-choice label)
                                  "options" (zinc-ui-strings 'ui-choice options))
                            (if (pair? rest) (list "default" (zinc-ui-string 'ui-choice (car rest))) '()))))))
    (cons 'ui-checkbox
          (lambda (id label . rest)
            (if (and (pair? rest) (not (boolean? (car rest)))) (error "ui-checkbox: expected #t or #f" (car rest)))
            (zinc-ui-element
             'dialog
             (apply zinc-o
                    (append (list "type" "checkbox" "id" (zinc-ui-name 'ui-checkbox id)
                                  "label" (zinc-ui-string 'ui-checkbox label))
                            (if (pair? rest) (list "default" (car rest)) '()))))))
    (cons 'ui-submit
          (lambda (label id)
            (zinc-ui-element 'submit (zinc-o "id" (zinc-ui-name 'ui-submit id)
                                             "label" (zinc-ui-string 'ui-submit label)))))
    (cons 'show-dialog
          (lambda (title . items)
            (zinc-need-cap! 'show-dialog "ui.dialog")
            (let* ((parts (zinc-ui-elements 'show-dialog items '(dialog both submit)))
                   (buttons (map zinc-element-obj
                                 (filter (lambda (e) (eq? (zinc-element-role e) 'submit)) parts)))
                   (body (map zinc-element-obj
                              (filter (lambda (e) (not (eq? (zinc-element-role e) 'submit))) parts))))
              (make-zinc-result
               "showDialog" ""
               (zinc-o "kind" "showDialog" "title" (zinc-ui-string 'show-dialog title)
                       "elements" body
                       "buttons" (if (null? buttons) (list (zinc-o "id" "ok" "label" "OK")) buttons))))))
    (cons 'update-panel
          (lambda (panel . items)
            (zinc-need-cap! 'update-panel "ui.panel")
            (make-zinc-result
             "updatePanel" ""
             (zinc-o "kind" "updatePanel" "panel" (zinc-ui-name 'update-panel panel)
                     "content" (map zinc-element-obj (zinc-ui-elements 'update-panel items '(panel both)))))))
    (cons 'set-status
          (lambda (item text)
            (zinc-need-cap! 'set-status "ui.statusBar")
            (make-zinc-result "setStatus" ""
                              (zinc-o "kind" "setStatus" "item" (zinc-ui-name 'set-status item)
                                      "text" (zinc-ui-string 'set-status text)))))
    (cons 'effects
          (lambda results
            (for-each (lambda (r) (if (not (zinc-result? r)) (error "effects: expected command results" r)))
                      results)
            (make-zinc-result "effects" ""
                              (zinc-o "kind" "effects" "effects" (map zinc-result-object results)))))
    (cons 'dialog-button (lambda () zinc-dialog-button))
    (cons 'dialog-input (lambda () (if zinc-dialog-button zinc-dialog-values #f)))
    (cons 'dialog-value
          (lambda (id)
            (let ((entry (assq (if (string? id) (string->symbol id) id) zinc-dialog-values)))
              (if entry (cdr entry) #f))))
    (cons 'message
          (lambda (text)
            (if (not (string? text)) (error "message: expected a string" text))
            (make-zinc-result "message" text #f)))
    (cons 'replace-selection
          (lambda (text)
            (if (not (string? text)) (error "replace-selection: expected a string" text))
            (if (not zinc-cap-replace)
                (raise (make-zinc-capability-error
                        "replace-selection: command lacks the selection.replace capability")))
            (make-zinc-result "replaceSelection" text #f))))))

;; Evaluates every form, finds the command, runs it and checks its result. Sets zinc-fields.
;; An error inside the command reports the line of its define-command form.
(define (zinc-command-thunk source entry command)
  (lambda ()
    (zinc-ensure-prelude!)
    (zinc-install-library!)
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-set-error! "syntax-error" (cddr parsed) (cadr parsed))
          (let loop ((forms (cdr parsed)))
            (if (pair? forms)
                (let ((failed (begin
                                (set! zinc-current-line (caar forms))
                                (zinc-guard (lambda () (zinc-eval-toplevel (cdar forms)) #f)
                                            (lambda (e) (list e))))))
                  (if failed
                      (zinc-fail! (car failed) (caar forms))
                      (loop (cdr forms))))
                (let ((entry-cmd (table-ref zinc-commands command #f)))
                  (if (not entry-cmd)
                      (zinc-set-error!
                       "unknown-command"
                       (string-append entry " defines no command "
                                      (zinc-written command))
                       0)
                      (let ((r (zinc-guard (lambda () (list 'ok ((car entry-cmd))))
                                           (lambda (e) (list 'err e)))))
                        (cond ((eq? (car r) 'err) (zinc-fail! (cadr r) (cdr entry-cmd)))
                              ((zinc-result? (cadr r))
                               (zinc-set-field! 0 "ok")
                               (if (zinc-result-wire (cadr r))
                                   (begin (zinc-set-field! 4 "wire")
                                          (zinc-set-field! 5 (zinc-json (zinc-result-wire (cadr r)))))
                                   (begin (zinc-set-field! 4 (zinc-result-kind (cadr r)))
                                          (zinc-set-field! 5 (zinc-result-text (cadr r))))))
                              (else
                               (zinc-set-error!
                                "invalid-result"
                                (string-append
                                 "command returned "
                                 (zinc-written (cadr r))
                                 " instead of (message ...) or (replace-selection ...)")
                                0))))))))))))


;; ---- Init file (phase 4) --------------------------------------------------------------------------
;; Reads the file's forms like cell source and evaluates each in the interaction environment.
;; An error is reported as "init-error" with the path, the failing form's line and Gambit's text;
;; forms before it stay defined. A read error evaluates nothing.
(define (zinc-init-fail! path line text)
  (zinc-set-error! "init-error"
                   (string-append "init file " path ", line " (number->string line) ": " text)
                   line))

(define (zinc-init-thunk source path)
  (lambda ()
    (zinc-ensure-prelude!)
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-init-fail! path (cadr parsed) (cddr parsed))
          (let loop ((forms (cdr parsed)))
            (if (pair? forms)
                (let ((failed (zinc-guard (lambda () (zinc-eval-toplevel (cdar forms)) #f)
                                          (lambda (e) (list e)))))
                  (if failed
                      (let ((e (car failed)))
                        (zinc-init-fail! path (caar forms) (zinc-exception-message e))
                        (if (heap-overflow-exception? e) (zinc-set-field! 8 "1")))
                      (loop (cdr forms))))
                (zinc-set-field! 0 "ok")))))))

;; ---- C boundary ----------------------------------------------------------------------------------
;; No NUL-terminated C strings cross the boundary in either direction. Text goes in and out as
;; UTF-8 byte buffers with explicit lengths, so a NUL character round-trips exactly. The C++
;; side passes (address, length) pairs; copies happen in these two c-lambdas (they do not
;; allocate, so the garbage collector cannot move the vector under them).
;; Characters that are not Unicode scalar values (surrogates, above U+10FFFF) leave as U+FFFD.
(define zinc-copy-in
  (c-lambda (unsigned-int64 scheme-object int) void
    "memcpy(___BODY(___arg2), ___CAST(void*,___arg1), ___arg3);"))

(define zinc-copy-out
  (c-lambda (scheme-object unsigned-int64 int) void
    "memcpy(___CAST(void*,___arg2), ___BODY(___arg1), ___arg3);"))

(define (zinc-scalar-string s)
  (let ((n (string-length s)))
    (let scan ((i 0))
      (cond ((= i n) s)
            ((let ((c (char->integer (string-ref s i))))
               (or (and (>= c #xD800) (<= c #xDFFF)) (> c #x10FFFF)))
             (let ((r (string-copy s)))
               (let fix ((j i))
                 (if (< j n)
                     (let ((c (char->integer (string-ref r j))))
                       (if (or (and (>= c #xD800) (<= c #xDFFF)) (> c #x10FFFF))
                           (string-set! r j (integer->char #xFFFD)))
                       (fix (+ j 1)))))
               r))
            (else (scan (+ i 1)))))))

(define (zinc-in-string address length)
  (let ((bytes (make-u8vector length 0)))
    (if (> length 0) (zinc-copy-in address bytes length))
    (utf8->string bytes)))

(define zinc-out-bytes (make-u8vector 0))

(define (zinc-field-size i)
  (set! zinc-out-bytes (string->utf8 (zinc-scalar-string (vector-ref zinc-fields i))))
  (u8vector-length zinc-out-bytes))

(define (zinc-field-copy! address)
  (let ((n (u8vector-length zinc-out-bytes)))
    (if (> n 0) (zinc-copy-out zinc-out-bytes address n))
    (set! zinc-out-bytes (make-u8vector 0))
    n))

;; Anything that escapes an entry point (a heap overflow while collecting output, say) must not
;; reach C, where there is no handler: it becomes an error reply.
(define (zinc-entry thunk)
  (zinc-guard thunk
              (lambda (e)
                (zinc-reset-fields!)
                (if (heap-overflow-exception? e)
                    (begin (zinc-set-error! "scheme-error" "Heap overflow" 0)
                           (zinc-set-field! 8 "1"))
                    (zinc-set-error! "scheme-error" (string-append "internal error while running the evaluation: " (zinc-guard (lambda () (zinc-exception-message e)) (lambda (e2) "?"))) 0))
                1)))

(c-define (zinc-gambit-run-command source source-len entry entry-len command command-len
                                   read? replace? selection selection-len log-limit timeout-ms
                                   caps caps-len dialog dialog-len)
  (unsigned-int64 int unsigned-int64 int unsigned-int64 int int int unsigned-int64 int int int
   unsigned-int64 int unsigned-int64 int)
  int "zinc_gambit_run_command" ""
  (zinc-entry
   (lambda ()
     (zinc-reset-fields!)
     (zinc-begin-output! log-limit)
     (let ((source (zinc-in-string source source-len))
           (entry (zinc-in-string entry entry-len))
           (command (zinc-in-string command command-len))
           (selection (zinc-in-string selection selection-len))
           (caps (zinc-in-string caps caps-len))
           (dialog (zinc-in-string dialog dialog-len)))
       (set! zinc-caps (zinc-string-split caps " "))
       (zinc-set-dialog! dialog)
       (set! zinc-cap-read (not (= read? 0)))
       (set! zinc-cap-replace (not (= replace? 0)))
       (set! zinc-input-command command)
       (set! zinc-input-selection selection)
       (zinc-finish! (zinc-in-api-phase 'command
                       (lambda () (zinc-run-with-deadline! (zinc-command-thunk source entry command) timeout-ms))))))))

;; ---- REPL ---------------------------------------------------------------------------------------
(define zinc-repl-value-limit 0)

(define (zinc-void? v) (eq? v (void)))

;; Forms whose value Gambit's eval returns as a name or other noise: no value is shown.
(define (zinc-definition-form? form)
  (and (pair? form) (symbol? (car form))
       (let ((n (symbol->string (car form))))
         (or (and (>= (string-length n) 6) (string=? (substring n 0 6) "define"))
             (member n '("import" "declare" "namespace"))))))

(define (zinc-repl-thunk source)
  (lambda ()
    (zinc-ensure-prelude!)
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-set-error! "syntax-error" (cddr parsed) (cadr parsed))
          (let loop ((forms (cdr parsed)) (value (void)))
            (if (pair? forms)
                (let ((r (zinc-guard (lambda ()
                                       (let ((v (zinc-eval-toplevel (cdar forms))))
                                         (list 'ok (if (zinc-definition-form? (cdar forms))
                                                       (void)
                                                       v))))
                                     (lambda (e) (list 'err e)))))
                  (if (eq? (car r) 'err)
                      (zinc-fail! (cadr r) (caar forms))
                      (loop (cdr forms) (cadr r))))
                (begin
                  (zinc-set-field! 0 "ok")
                  (if (not (zinc-void? value))
                      (let* ((written (zinc-written value))
                             (n (string-length written)))
                        (zinc-set-field! 4 "value")
                        (if (> n zinc-repl-value-limit)
                            (begin (set! zinc-out-truncated #t)
                                   (zinc-set-field! 5 (substring written 0 zinc-repl-value-limit)))
                            (zinc-set-field! 5 written)))))))))))

(c-define (zinc-gambit-repl-init value-limit) (int) int "zinc_gambit_repl_init" ""
  (set! zinc-repl-value-limit value-limit)
  0)

(c-define (zinc-gambit-repl-eval source source-len output-limit timeout-ms)
  (unsigned-int64 int int int) int "zinc_gambit_repl_eval" ""
  (zinc-entry
   (lambda ()
     (zinc-reset-fields!)
     (zinc-begin-output! output-limit)
     (let ((source (zinc-in-string source source-len)))
       (zinc-finish! (zinc-in-api-phase 'eval
                       (lambda () (zinc-run-with-deadline! (zinc-repl-thunk source) timeout-ms))))))))

(c-define (zinc-gambit-run-init source source-len path path-len output-limit)
  (unsigned-int64 int unsigned-int64 int int) int "zinc_gambit_run_init" ""
  (zinc-entry
   (lambda ()
     (zinc-reset-fields!)
     (zinc-begin-output! output-limit)
     (let ((source (zinc-in-string source source-len))
           (path (zinc-in-string path path-len)))
       (zinc-finish! (zinc-in-api-phase 'init
                       (lambda () (zinc-run-with-deadline! (zinc-init-thunk source path) 0))))))))

;; Assist: kind 0 lists user globals starting with the text, 1 describes the one named by it. The
;; result (see zinc-live-completions / zinc-live-hover) is field 5. A session that has not run its
;; prelude yet has no baseline and answers nothing.
(c-define (zinc-gambit-repl-assist kind text text-len limit)
  (int unsigned-int64 int int) int "zinc_gambit_repl_assist" ""
  (zinc-entry
   (lambda ()
     (zinc-reset-fields!)
     (let ((name (zinc-in-string text text-len)))
       (zinc-set-field! 0 "ok")
       (zinc-set-field! 5 (if zinc-baseline-names
                              (if (= kind 0)
                                  (zinc-live-completions name limit)
                                  (zinc-live-hover name))
                              ""))
       0))))

;; Size in bytes of field i as UTF-8; zinc_gambit_field_copy then writes those bytes.
(c-define (zinc-gambit-field-size i) (int) int "zinc_gambit_field_size" ""
  (zinc-field-size i))

(c-define (zinc-gambit-field-copy address) (unsigned-int64) int "zinc_gambit_field_copy" ""
  (zinc-field-copy! address))
