;; Gambit side of the experimental Gambit extension helper (plan/gambit-scheme.md, phases 1-2).
;; Compiled with gsc (cmake/ZincGambit.cmake, zinc_gambit_add_scheme) and linked into
;; zinc-extension-host-gambit; src/extensions/SchemeRuntimeGambit.cpp calls the c-define'd entry
;; points at the bottom. The C++ side builds the JSON replies; this file returns plain string
;; fields through zinc_gambit_field.
;;
;; EXPERIMENTAL (phase 2 prototype): user code never reaches Gambit's `eval`, global
;; environment or `##` namespace. It is run by a restricted evaluator written in this file:
;;
;;   source text --Gambit `read` on a string port--> datum
;;     --zinc-check-datum!--> datum (plain data only)
;;     --zinc-compile--> closure (lambda (env) ...) --called--> value
;;
;;  - Reader: Gambit's `read` on a string port. Reader syntax that could act at read time
;;    does not exist in 4.9.8 (no `#.`; `#,(x)` and `#[n]` read as plain lists); datum labels
;;    (#0=) can build cycles and `#!unbound`, `#!optional` and friends read as special
;;    objects. zinc-check-datum! rejects cycles, specials other than #!eof/#!void, any other
;;    non-plain object, and symbols that start with `##`. Failures are syntax-errors.
;;  - Compiler: closure compilation. Every special form (quote, quasiquote, lambda, define,
;;    set!, if, begin, let, let*, letrec, letrec*, named let, cond, case, and, or, when,
;;    unless, do, case-lambda, let-values, let*-values, define-values, receive, delay,
;;    delay-force, parameterize, guard, define-record-type, define-syntax, let-syntax,
;;    letrec-syntax with syntax-rules, define-macro) is implemented here. Derived forms expand
;;    into core forms whose heads are keyword objects, not symbols, so user bindings of `if`
;;    or `list` cannot capture them. Any other Gambit special form (import, define-library,
;;    include, declare, namespace, c-lambda, c-declare, ...) is an error. Calls compile to
;;    Scheme calls in tail position, so proper tail calls are preserved.
;;  - Environment: user code sees only (a) lexical frames, vectors [parent v1 v2 ...] built
;;    by the compiler, and (b) the global table zinc-globals (symbol -> box), filled from the
;;    explicit allowlist in zinc-build-env!. A name that is not in the table is "Unbound
;;    variable". Macros are expanded by this compiler and can only produce data that the same
;;    compiler compiles, so a macro cannot reach Gambit's environment either. Output procedures
;;    accept only the capture port and string ports the user opened (zinc-safe-ports).
;;  - syntax-rules is NON-HYGIENIC (like Biwa): template symbols are looked up at the use site.
;;
;; Run machinery (unchanged from phase 1):
;;  - Source text is read form by form, tracking the line where each form starts; each form is
;;    compiled and run in the session's Zinc environment (definitions persist for a REPL).
;;  - Each run happens in a Scheme thread. The primordial thread polls thread-join! every
;;    20 ms, draining the thread's output string port into a capped buffer, until the thread
;;    finishes or the deadline passes (the green-thread scheduler is preemptive, so a loop that
;;    never returns is still interrupted); a timed-out thread is terminated.
;;  - Results are stored in zinc-fields (a vector of strings) read by zinc_gambit_field.

(declare (standard-bindings) (extended-bindings))
(c-declare "#include <string.h>")

;; ---- Field vector -------------------------------------------------------------------------
;; 0 status: "ok" | "error" | "timeout"      1 code     2 message    3 line ("0" when unknown)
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

;; Gambit's own exception objects count as R7RS error objects, but only the message text
;; (display-exception) and '() for the irritants are exposed, never the raw fields (they
;; hold the failing procedure and its arguments).
(define (zinc-system-exception? e)
  (or (type-exception? e) (range-exception? e) (unbound-global-exception? e)
      (divide-by-zero-exception? e) (wrong-number-of-arguments-exception? e)
      (nonprocedure-operator-exception? e) (heap-overflow-exception? e)
      (stack-overflow-exception? e) (unbound-key-exception? e)
      (keyword-expected-exception? e) (datum-parsing-exception? e)
      (expression-parsing-exception? e) (noncontinuable-exception? e)
      (length-mismatch-exception? e) (invalid-utf8-encoding-exception? e)))

(define (zinc-error-object? e)
  (or (error-exception? e) (zinc-system-exception? e) (zinc-capability-error? e)))

(define (zinc-error-object-message e)
  (cond ((error-exception? e) (error-object-message e))
        ((zinc-error-object? e) (zinc-exception-message e))
        (else (error "error-object-message: expected an error object"))))

(define (zinc-error-object-irritants e)
  (cond ((error-exception? e) (error-object-irritants e))
        ((zinc-error-object? e) '())
        (else (error "error-object-irritants: expected an error object"))))

;; ---- Reading ------------------------------------------------------------------------------
(define (zinc-skip-blanks! port)
  (let loop ()
    (let ((c (peek-char port)))
      (cond ((eof-object? c) #f)
            ((char-whitespace? c) (read-char port) (loop))
            ((char=? c #\;) (read-line port) (loop))
            (else #f)))))

(define (zinc-internal-symbol? s)
  (let ((n (symbol->string s)))
    (and (>= (string-length n) 2)
         (char=? (string-ref n 0) #\#)
         (char=? (string-ref n 1) #\#))))

;; Rejects what a datum may not contain before it is compiled or handed to the program:
;; cycles (#n= labels), special objects (#!unbound, #!optional, ...) other than #!eof and
;; #!void, symbols that start with ## and any object that is not plain data.
(define (zinc-check-datum! d)
  (let ((seen (make-table test: eq?)))
    (define (enter! x walk-children)
      (let ((state (table-ref seen x #f)))
        (cond ((eq? state 'active) (error "circular data (#n= labels) is not allowed"))
              ((eq? state 'done) #t)
              (else (table-set! seen x 'active)
                    (walk-children)
                    (table-set! seen x 'done)))))
    (let walk ((x d))
      (cond ((pair? x) (enter! x (lambda () (walk (car x)) (walk (cdr x)))))
            ((vector? x)
             (enter! x (lambda ()
                         (let loop ((i 0))
                           (if (< i (vector-length x))
                               (begin (walk (vector-ref x i)) (loop (+ i 1))))))))
            ((symbol? x)
             (if (zinc-internal-symbol? x)
                 (error "symbols starting with ## are not allowed:" x)))
            ((or (null? x) (boolean? x) (number? x) (string? x) (char? x) (keyword? x)
                 (eof-object? x) (eq? x (void)) (u8vector? x))
             #t)
            (else (error "this kind of object is not allowed in source"))))))

;; -> (ok (line . form) ...) or (syntax line . message); a parse error is reported at the line
;; where the failing form starts, like the Biwa bootstrap.
(define (zinc-read-forms source)
  (let ((port (open-input-string source)))
    (let loop ((acc '()))
      (zinc-skip-blanks! port)
      (let ((line (input-port-line port)))
        (if (eof-object? (peek-char port))
            (cons 'ok (reverse acc))
            (let ((r (zinc-guard
                      (lambda ()
                        (let ((d (read port)))
                          (zinc-check-datum! d)
                          (list 'form d)))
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

;; The ports user code may touch: the capture port and string ports it opened itself. The
;; value is 'capture, 'input, or for an output port the text drained from it so far (Gambit's
;; get-output-string empties the port; the user-visible one must not).
(define zinc-safe-ports (make-table weak-keys: #t test: eq?))

(define (zinc-safe-port? p) (and (table-ref zinc-safe-ports p #f) #t))

(define (zinc-register-port! p kind)
  (table-set! zinc-safe-ports p kind)
  p)

;; One capture port serves the whole session (a continuation from an earlier evaluation can
;; therefore never write into a port nobody drains). zinc-generation counts evaluations; a
;; continuation records it when captured and is refused once it is stale (zinc-call/cc).
(define zinc-generation 0)

(define (zinc-begin-output! limit)
  (set! zinc-generation (+ zinc-generation 1))
  (if (not (zinc-safe-port? zinc-out-port))
      (zinc-register-port! zinc-out-port 'capture))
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
     (set! zinc-out-port (zinc-register-port! (open-output-string) 'capture))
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
  (let* ((in-port (zinc-register-port! (open-input-string "") 'input))
         (t (make-thread
             (lambda ()
               (parameterize ((current-output-port zinc-out-port)
                              (current-error-port zinc-out-port)
                              (current-input-port in-port))
                 (zinc-guard thunk (lambda (e) (zinc-fail! e 0)))))
             'zinc-eval))
         (deadline (+ (real-time) (/ timeout-ms 1000.))))
    (thread-start! t)
    (let loop ()
      (let* ((left (- deadline (real-time)))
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
              ((<= left 0.)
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

;; ==== The restricted evaluator =============================================================

;; ---- Environment tables ---------------------------------------------------------------------
;; zinc-globals: symbol -> box (value . name). Boxes are created on first mention (also for
;; names that are later defined) and hold zinc-unbound until defined.
(define zinc-unbound (list 'unbound))
(define zinc-unassigned (list 'unassigned))
(define zinc-globals (make-table test: eq?))

(define (zinc-global-box sym)
  (or (table-ref zinc-globals sym #f)
      (let ((b (cons zinc-unbound sym)))
        (table-set! zinc-globals sym b)
        b)))

(define (zinc-global-set! sym value) (set-car! (zinc-global-box sym) value))

(define (zinc-unbound-error sym) (error "Unbound variable:" sym))
(define (zinc-unassigned-error sym) (error "Variable used before its definition:" sym))
(define (zinc-arity-error) (error "Wrong number of arguments passed to procedure"))

;; Syntactic keywords. kind: special (proc: form scope -> closure), expander (proc: form
;; scope -> form) or denied. zinc-core-keywords is never changed after start-up; zinc-syntax
;; is what user code sees (define-syntax adds to it, a global define of the same name removes
;; the entry). Expansions refer to core keywords by object, never by name.
(define-record-type zinc-keyword
  (make-zinc-keyword name kind proc)
  zinc-keyword?
  (name zinc-keyword-name)
  (kind zinc-keyword-kind)
  (proc zinc-keyword-proc))

(define zinc-core-keywords (make-table test: eq?))
(define zinc-syntax (make-table test: eq?))

(define (zinc-defkeyword! name kind proc)
  (table-set! zinc-core-keywords name (make-zinc-keyword name kind proc)))

(define (zk name) (table-ref zinc-core-keywords name))
(define (zq v) (list (zk 'quote) v))

;; Compile-time scope: one per runtime frame. Runtime frames are vectors [parent v1 v2 ...];
;; slot i+1 holds the i-th name of vars. checked lists the names that may be read before they
;; are assigned (letrec*, internal defines); macros holds local syntax bindings.
(define-record-type zinc-scope
  (make-zinc-scope vars checked macros parent)
  zinc-scope?
  (vars zinc-scope-vars zinc-scope-vars-set!)
  (checked zinc-scope-checked zinc-scope-checked-set!)
  (macros zinc-scope-macros zinc-scope-macros-set!)
  (parent zinc-scope-parent))

(define (zinc-scope-index scope sym)
  (let loop ((vs (zinc-scope-vars scope)) (i 1))
    (cond ((null? vs) #f)
          ((eq? (car vs) sym) i)
          (else (loop (cdr vs) (+ i 1))))))

(define (zinc-scope-add! scope sym checked?)
  (if (not (zinc-scope-index scope sym))
      (begin
        (zinc-scope-vars-set! scope (append (zinc-scope-vars scope) (list sym)))
        (if checked?
            (zinc-scope-checked-set! scope (cons sym (zinc-scope-checked scope)))))))

(define (zinc-scope-size scope) (+ 1 (length (zinc-scope-vars scope))))

;; -> (var depth index checked?) | (keyword kw) | (global box)
(define (zinc-resolve sym scope)
  (let loop ((s scope) (depth 0))
    (if s
        (let ((i (zinc-scope-index s sym)))
          (if i
              (list 'var depth i (and (memq sym (zinc-scope-checked s)) #t))
              (let ((m (assq sym (zinc-scope-macros s))))
                (if m
                    (list 'keyword (cdr m))
                    (loop (zinc-scope-parent s) (+ depth 1))))))
        (let ((k (table-ref zinc-syntax sym #f)))
          (if k
              (list 'keyword k)
              (list 'global (zinc-global-box sym)))))))

(define zinc-gensym-counter 0)
(define (zinc-gensym name)
  (set! zinc-gensym-counter (+ zinc-gensym-counter 1))
  (string->uninterned-symbol (string-append name (number->string zinc-gensym-counter))))

(define (zinc-length x)
  (let loop ((x x) (n 0))
    (cond ((null? x) n) ((pair? x) (loop (cdr x) (+ n 1))) (else -1))))

(define (zinc-ill-formed name) (error "ill-formed special form:" name))

(define (zinc-up env depth)
  (if (= depth 0) env (zinc-up (vector-ref env 0) (- depth 1))))

;; ---- Compiler core --------------------------------------------------------------------------
(define (zinc-compile x scope)
  (cond ((symbol? x) (zinc-compile-ref x scope))
        ((pair? x) (zinc-compile-pair x scope))
        ((null? x) (error "Combination must be a proper list"))
        ((zinc-keyword? x) (error "syntactic keyword used as an expression"))
        (else (lambda (env) x))))

(define (zinc-check-name! sym)
  (if (zinc-internal-symbol? sym) (error "symbols starting with ## are not allowed:" sym)))

(define (zinc-compile-ref sym scope)
  (zinc-check-name! sym)
  (let ((r (zinc-resolve sym scope)))
    (case (car r)
      ((var)
       (let ((depth (cadr r)) (i (caddr r)) (checked? (cadddr r)))
         (cond (checked?
                (lambda (env)
                  (let ((v (vector-ref (zinc-up env depth) i)))
                    (if (eq? v zinc-unassigned) (zinc-unassigned-error sym) v))))
               ((= depth 0) (lambda (env) (vector-ref env i)))
               ((= depth 1) (lambda (env) (vector-ref (vector-ref env 0) i)))
               ((= depth 2) (lambda (env) (vector-ref (vector-ref (vector-ref env 0) 0) i)))
               (else (lambda (env) (vector-ref (zinc-up env depth) i))))))
      ((keyword) (error "Syntactic keyword used as a variable:" sym))
      (else
       (let ((b (cadr r)))
         (lambda (env)
           (let ((v (car b)))
             (if (eq? v zinc-unbound) (zinc-unbound-error sym) v))))))))

(define (zinc-compile-pair x scope)
  (let ((head (car x)))
    (cond ((zinc-keyword? head) (zinc-apply-keyword head x scope))
          ((symbol? head)
           (zinc-check-name! head)
           (let ((r (zinc-resolve head scope)))
             (if (eq? (car r) 'keyword)
                 (zinc-apply-keyword (cadr r) x scope)
                 (zinc-compile-application x scope))))
          (else (zinc-compile-application x scope)))))

(define (zinc-apply-keyword k x scope)
  (case (zinc-keyword-kind k)
    ((special) ((zinc-keyword-proc k) x scope))
    ((expander) (zinc-compile ((zinc-keyword-proc k) x scope) scope))
    (else (error (string-append (symbol->string (zinc-keyword-name k))
                                " is not allowed in Zinc Scheme")))))

;; Operator first, then operands left to right. A (quote procedure) operator (from our own
;; expansions) is called directly.
(define (zinc-compile-application x scope)
  (if (< (zinc-length x) 1) (error "Combination must be a proper list"))
  (let* ((fform (car x))
         (const-f (and (pair? fform) (eq? (car fform) (zk 'quote)) (pair? (cdr fform))
                       (procedure? (cadr fform))
                       (cadr fform)))
         (f (if const-f #f (zinc-compile fform scope)))
         (args (map (lambda (a) (zinc-compile a scope)) (cdr x))))
    (case (length args)
      ((0) (if const-f
               (lambda (env) (const-f))
               (lambda (env) ((f env)))))
      ((1) (let ((a (car args)))
             (if const-f
                 (lambda (env) (const-f (a env)))
                 (lambda (env) (let* ((fv (f env)) (av (a env))) (fv av))))))
      ((2) (let ((a (car args)) (b (cadr args)))
             (if const-f
                 (lambda (env) (let* ((av (a env)) (bv (b env))) (const-f av bv)))
                 (lambda (env) (let* ((fv (f env)) (av (a env)) (bv (b env))) (fv av bv))))))
      ((3) (let ((a (car args)) (b (cadr args)) (c (caddr args)))
             (if const-f
                 (lambda (env) (let* ((av (a env)) (bv (b env)) (cv (c env))) (const-f av bv cv)))
                 (lambda (env)
                   (let* ((fv (f env)) (av (a env)) (bv (b env)) (cv (c env))) (fv av bv cv))))))
      (else
       (lambda (env)
         (let* ((fv (if const-f const-f (f env)))
                (vals (let loop ((as args))
                        (if (null? as) '()
                            (let ((v ((car as) env))) (cons v (loop (cdr as))))))))
           (apply fv vals)))))))

(define (zinc-compile-seq closures)
  (if (null? (cdr closures))
      (car closures)
      (let ((a (car closures)) (rest (zinc-compile-seq (cdr closures))))
        (lambda (env) (a env) (rest env)))))

(define (zinc-compile-forms forms scope)
  (if (null? forms)
      (lambda (env) (void))
      (zinc-compile-seq (map (lambda (f) (zinc-compile f scope)) forms))))

;; -- bodies: internal definitions ---------------------------------------------------------------
(define (zinc-head-keyword f scope)
  (and (pair? f)
       (let ((h (car f)))
         (cond ((zinc-keyword? h) h)
               ((symbol? h)
                (let ((r (zinc-resolve h scope)))
                  (and (eq? (car r) 'keyword) (cadr r))))
               (else #f)))))

(define (zinc-expand-head f scope)
  (let ((k (zinc-head-keyword f scope)))
    (if (and k (eq? (zinc-keyword-kind k) 'expander))
        (zinc-expand-head ((zinc-keyword-proc k) f scope) scope)
        f)))

;; The variable a (define ...) form binds, looking through curried heads.
(define (zinc-define-name f)
  (let loop ((target (if (pair? (cdr f)) (cadr f) (zinc-ill-formed 'define))))
    (cond ((symbol? target) target)
          ((and (pair? target) (pair? (car target))) (loop (car target)))
          ((and (pair? target) (symbol? (car target))) (car target))
          (else (zinc-ill-formed 'define)))))

;; Expands macro uses at the head of each body form, splices begin, registers internal
;; defines in scope (so every closure of the body sees them) and processes define-syntax.
(define (zinc-scan-body forms scope)
  (let loop ((forms forms) (acc '()))
    (if (null? forms)
        (reverse acc)
        (let* ((f (zinc-expand-head (car forms) scope))
               (k (zinc-head-keyword f scope)))
          (cond ((eq? k (zk 'begin))
                 (loop (append (cdr f) (cdr forms)) acc))
                ((eq? k (zk 'define))
                 (zinc-scope-add! scope (zinc-define-name f) #t)
                 (loop (cdr forms) (cons f acc)))
                ((or (eq? k (zk 'define-syntax)) (eq? k (zk 'define-macro)))
                 ((zinc-keyword-proc k) f scope)
                 (loop (cdr forms) acc))
                (else (loop (cdr forms) (cons f acc))))))))

(define (zinc-compile-body forms scope)
  (let ((scanned (zinc-scan-body forms scope)))
    (if (null? scanned) (error "empty body"))
    (zinc-compile-seq (map (lambda (f) (zinc-compile f scope)) scanned))))

;; A global define removes any user macro or syntax entry of the same name, so the name is a
;; variable from then on. Internal expansions use zinc-core-keywords and are unaffected.
(define (zinc-forget-syntax! sym)
  (if (table-ref zinc-syntax sym #f) (table-set! zinc-syntax sym)))

;; -- core special forms -------------------------------------------------------------------------
(define-macro (zinc-defspecial name . lam)
  `(zinc-defkeyword! ',name 'special ,@lam))

(define-macro (zinc-defexpander name . lam)
  `(zinc-defkeyword! ',name 'expander ,@lam))

(define (zinc-init-core-forms!)
  (zinc-defspecial quote
    (lambda (x scope)
      (if (not (= (zinc-length x) 2)) (zinc-ill-formed 'quote))
      (let ((d (cadr x))) (lambda (env) d))))

  (zinc-defspecial if
    (lambda (x scope)
      (let ((n (zinc-length x)))
        (if (not (or (= n 3) (= n 4))) (zinc-ill-formed 'if))
        (let ((t (zinc-compile (cadr x) scope)) (c (zinc-compile (caddr x) scope)))
          (if (= n 4)
              (let ((a (zinc-compile (cadddr x) scope)))
                (lambda (env) (if (t env) (c env) (a env))))
              (lambda (env) (if (t env) (c env) (void))))))))

  (zinc-defspecial set!
    (lambda (x scope)
      (if (not (and (= (zinc-length x) 3) (symbol? (cadr x)))) (zinc-ill-formed 'set!))
      (let* ((sym (cadr x)) (v (zinc-compile (caddr x) scope)))
        (zinc-check-name! sym)
        (let ((r (zinc-resolve sym scope)))
          (case (car r)
            ((var)
             (let ((depth (cadr r)) (i (caddr r)))
               (lambda (env) (vector-set! (zinc-up env depth) i (v env)) (void))))
            ((keyword) (error "Syntactic keyword used as a variable:" sym))
            (else
             (let ((b (cadr r)))
               (lambda (env)
                 (let ((val (v env)))
                   (if (eq? (car b) zinc-unbound) (zinc-unbound-error sym))
                   (set-car! b val)
                   (void))))))))))

  (zinc-defspecial define
    (lambda (x scope)
      (if (< (zinc-length x) 2) (zinc-ill-formed 'define))
      (let ((target (cadr x)))
        (cond
         ((pair? target)
          ;; (define (name . formals) body ...), also curried ((name a) b)
          (zinc-compile
           (list (zk 'define) (car target)
                 (cons (zk 'lambda) (cons (cdr target) (cddr x))))
           scope))
         ((symbol? target)
          (if (> (zinc-length x) 3) (zinc-ill-formed 'define))
          (zinc-check-name! target)
          (let ((v (if (pair? (cddr x))
                       (zinc-compile (caddr x) scope)
                       (lambda (env) (void)))))
            (if (not scope)
                (let ((b (zinc-global-box target)))
                  (zinc-forget-syntax! target)
                  (lambda (env) (set-car! b (v env)) (void)))
                (let ((i (zinc-scope-index scope target)))
                  (if (not i) (error "define: not allowed here:" target))
                  (lambda (env) (vector-set! env i (v env)) (void))))))
         (else (zinc-ill-formed 'define))))))

  (zinc-defspecial lambda
    (lambda (x scope)
      (if (< (zinc-length x) 3) (zinc-ill-formed 'lambda))
      (zinc-compile-lambda (cadr x) (cddr x) scope)))

  (zinc-defspecial begin
    (lambda (x scope)
      (if (< (zinc-length x) 1) (zinc-ill-formed 'begin))
      (zinc-compile-forms (cdr x) scope)))

  (zinc-defspecial let
    (lambda (x scope)
      (if (< (zinc-length x) 3) (zinc-ill-formed 'let))
      (if (symbol? (cadr x))
          (zinc-compile-named-let x scope)
          (zinc-compile-let x scope))))

  (zinc-defspecial letrec (lambda (x scope) (zinc-compile-letrec x scope 'letrec)))
  (zinc-defspecial letrec* (lambda (x scope) (zinc-compile-letrec x scope 'letrec*)))

  (zinc-defspecial and
    (lambda (x scope)
      (if (< (zinc-length x) 1) (zinc-ill-formed 'and))
      (if (null? (cdr x))
          (lambda (env) #t)
          (let build ((cs (map (lambda (f) (zinc-compile f scope)) (cdr x))))
            (if (null? (cdr cs))
                (car cs)
                (let ((a (car cs)) (rest (build (cdr cs))))
                  (lambda (env) (if (a env) (rest env) #f))))))))

  (zinc-defspecial or
    (lambda (x scope)
      (if (< (zinc-length x) 1) (zinc-ill-formed 'or))
      (if (null? (cdr x))
          (lambda (env) #f)
          (let build ((cs (map (lambda (f) (zinc-compile f scope)) (cdr x))))
            (if (null? (cdr cs))
                (car cs)
                (let ((a (car cs)) (rest (build (cdr cs))))
                  (lambda (env) (or (a env) (rest env)))))))))

  (zinc-defspecial define-syntax
    (lambda (x scope)
      (if (not (and (= (zinc-length x) 3) (symbol? (cadr x)))) (zinc-ill-formed 'define-syntax))
      (zinc-bind-macro! (cadr x) (zinc-make-transformer (caddr x)) scope)
      (lambda (env) (void))))

  (zinc-defspecial define-macro
    (lambda (x scope)
      (if (< (zinc-length x) 3) (zinc-ill-formed 'define-macro))
      ;; The transformer is user code, compiled and run here in the global scope, so it is
      ;; as contained as any other program.
      (let* ((target (cadr x))
             (name (if (pair? target) (car target) target)))
        (if (not (symbol? name)) (zinc-ill-formed 'define-macro))
        (let* ((code (if (pair? target)
                         (zinc-compile-lambda (cdr target) (cddr x) #f)
                         (zinc-compile (caddr x) #f)))
               (proc (code #f)))
          (zinc-bind-macro! name
                            (make-zinc-keyword name 'expander
                                               (lambda (form s) (apply proc (cdr form))))
                            scope)
          (lambda (env) (void))))))

  (zinc-defspecial let-syntax (lambda (x scope) (zinc-compile-let-syntax x scope)))
  (zinc-defspecial letrec-syntax (lambda (x scope) (zinc-compile-let-syntax x scope))))

;; -- lambda and let -----------------------------------------------------------------------------
(define (zinc-parse-formals formals who)
  (let loop ((f formals) (reqs '()))
    (cond ((null? f) (cons (reverse reqs) #f))
          ((symbol? f) (zinc-check-name! f) (cons (reverse reqs) f))
          ((and (pair? f) (symbol? (car f)))
           (zinc-check-name! (car f))
           (loop (cdr f) (cons (car f) reqs)))
          (else (zinc-ill-formed who)))))

(define (zinc-make-frame env size nreq rest? args)
  (let ((fr (make-vector size zinc-unassigned)))
    (vector-set! fr 0 env)
    (let loop ((i 1) (n nreq) (as args))
      (cond ((> n 0)
             (if (pair? as)
                 (begin (vector-set! fr i (car as)) (loop (+ i 1) (- n 1) (cdr as)))
                 (zinc-arity-error)))
            (rest? (vector-set! fr i as) fr)
            ((null? as) fr)
            (else (zinc-arity-error))))))

(define (zinc-compile-lambda formals body scope)
  (let* ((parsed (zinc-parse-formals formals 'lambda))
         (reqs (car parsed))
         (rest (cdr parsed))
         (nreq (length reqs))
         (nscope (make-zinc-scope (append reqs (if rest (list rest) '())) '() '() scope))
         (code (zinc-compile-body body nscope))
         (size (zinc-scope-size nscope))
         (extra (- size 1 nreq (if rest 1 0))))
    (cond
     ((and (not rest) (= extra 0))
      (case nreq
        ((0) (lambda (env) (lambda () (code (vector env)))))
        ((1) (lambda (env) (lambda (a) (code (vector env a)))))
        ((2) (lambda (env) (lambda (a b) (code (vector env a b)))))
        ((3) (lambda (env) (lambda (a b c) (code (vector env a b c)))))
        (else (lambda (env)
                (lambda args (code (zinc-make-frame env size nreq #f args)))))))
     ((and (not rest) (<= nreq 2))
      (let ((new (lambda (env) (let ((fr (make-vector size zinc-unassigned)))
                                 (vector-set! fr 0 env) fr))))
        (case nreq
          ((0) (lambda (env) (lambda () (code (new env)))))
          ((1) (lambda (env)
                 (lambda (a) (let ((fr (new env))) (vector-set! fr 1 a) (code fr)))))
          (else (lambda (env)
                  (lambda (a b)
                    (let ((fr (new env))) (vector-set! fr 1 a) (vector-set! fr 2 b) (code fr))))))))
     (else
      (lambda (env)
        (lambda args (code (zinc-make-frame env size nreq (and rest #t) args))))))))

;; Builds the closure for a frame whose first slots come from init closures run in the outer
;; environment; the body is compiled in nscope.
(define (zinc-finish-let inits nscope body)
  (let* ((code (zinc-compile-body body nscope))
         (size (zinc-scope-size nscope))
         (n (length inits)))
    (cond
     ((and (= n 0) (= size 1)) (lambda (env) (code (vector env))))
     ((and (= n 1) (= size 2))
      (let ((a (car inits))) (lambda (env) (code (vector env (a env))))))
     ((and (= n 2) (= size 3))
      (let ((a (car inits)) (b (cadr inits)))
        (lambda (env) (let* ((av (a env)) (bv (b env))) (code (vector env av bv))))))
     (else
      (lambda (env)
        (let ((fr (make-vector size zinc-unassigned)))
          (vector-set! fr 0 env)
          (let loop ((is inits) (i 1))
            (if (pair? is)
                (begin (vector-set! fr i ((car is) env)) (loop (cdr is) (+ i 1)))))
          (code fr)))))))

(define (zinc-parse-bindings bindings who)
  (if (< (zinc-length bindings) 0) (zinc-ill-formed who))
  (for-each (lambda (b)
              (if (not (and (pair? b) (symbol? (car b)) (= (zinc-length b) 2)))
                  (zinc-ill-formed who))
              (zinc-check-name! (car b)))
            bindings)
  bindings)

(define (zinc-compile-let x scope)
  (let* ((bindings (zinc-parse-bindings (cadr x) 'let))
         (vars (map car bindings))
         (inits (map (lambda (b) (zinc-compile (cadr b) scope)) bindings))
         (nscope (make-zinc-scope vars '() '() scope)))
    (zinc-finish-let inits nscope (cddr x))))

(define (zinc-compile-named-let x scope)
  (if (< (zinc-length x) 4) (zinc-ill-formed 'let))
  (let* ((name (cadr x))
         (bindings (zinc-parse-bindings (caddr x) 'let))
         (body (cdddr x)))
    (zinc-compile
     (cons (list (zk 'letrec*)
                 (list (list name (cons (zk 'lambda) (cons (map car bindings) body))))
                 name)
           (map cadr bindings))
     scope)))

(define (zinc-compile-letrec x scope who)
  (let* ((bindings (zinc-parse-bindings (cadr x) who))
         (vars (map car bindings))
         (nscope (make-zinc-scope vars vars '() scope))
         (inits (map (lambda (b) (zinc-compile (cadr b) nscope)) bindings))
         (code (zinc-compile-body (cddr x) nscope))
         (size (zinc-scope-size nscope)))
    (lambda (env)
      (let ((fr (make-vector size zinc-unassigned)))
        (vector-set! fr 0 env)
        (let loop ((is inits) (i 1))
          (if (pair? is)
              (begin (vector-set! fr i ((car is) fr)) (loop (cdr is) (+ i 1)))))
        (code fr)))))

(define (zinc-compile-let-syntax x scope)
  (if (< (zinc-length x) 3) (zinc-ill-formed 'let-syntax))
  (let ((nscope (make-zinc-scope '() '() '() scope)))
    (for-each (lambda (b)
                (if (not (and (pair? b) (symbol? (car b)) (= (zinc-length b) 2)))
                    (zinc-ill-formed 'let-syntax))
                (zinc-bind-macro! (car b) (zinc-make-transformer (cadr b)) nscope))
              (cadr x))
    (zinc-finish-let '() nscope (cddr x))))

(define (zinc-bind-macro! name kw scope)
  (if scope
      (zinc-scope-macros-set! scope (cons (cons name kw) (zinc-scope-macros scope)))
      (table-set! zinc-syntax name kw)))

;; ---- syntax-rules (non-hygienic) ------------------------------------------------------------
(define-record-type zinc-seq
  (make-zinc-seq items)
  zinc-seq?
  (items zinc-seq-items))

(define (zinc-make-transformer spec)
  (if (not (and (pair? spec) (eq? (car spec) 'syntax-rules) (pair? (cdr spec))))
      (error "define-syntax: only (syntax-rules ...) transformers are supported"))
  (let* ((custom (symbol? (cadr spec)))
         (ellipsis (if custom (cadr spec) '...))
         (rest (if custom (cddr spec) (cdr spec)))
         (literals (car rest))
         (rules (cdr rest)))
    (for-each (lambda (r)
                (if (not (and (pair? r) (pair? (cdr r)) (null? (cddr r)) (pair? (car r))))
                    (error "syntax-rules: bad rule")))
              rules)
    (make-zinc-keyword
     'syntax-rules 'expander
     (lambda (form scope)
       (let loop ((rs rules))
         (if (null? rs)
             (error "no syntax-rules clause matches:" (if (pair? form) (car form) form))
             (let ((b (zinc-sr-match (cdar (car rs)) (cdr form) literals ellipsis '())))
               (if b
                   (zinc-sr-expand (cadr (car rs)) b ellipsis)
                   (loop (cdr rs))))))))))

(define (zinc-sr-pair-count x)
  (let loop ((x x) (n 0)) (if (pair? x) (loop (cdr x) (+ n 1)) n)))

(define (zinc-sr-pattern-vars pat literals ellipsis)
  (cond ((symbol? pat)
         (if (or (eq? pat ellipsis) (eq? pat '_) (memq pat literals)) '() (list pat)))
        ((pair? pat) (append (zinc-sr-pattern-vars (car pat) literals ellipsis)
                             (zinc-sr-pattern-vars (cdr pat) literals ellipsis)))
        ((vector? pat) (zinc-sr-pattern-vars (vector->list pat) literals ellipsis))
        (else '())))

;; -> bindings ((var . value) ...) or #f. A variable under an ellipsis is bound to a zinc-seq.
(define (zinc-sr-match pat form literals ellipsis binds)
  (cond
   ((symbol? pat)
    (cond ((memq pat literals) (and (eq? form pat) binds))
          ((eq? pat '_) binds)
          (else (cons (cons pat form) binds))))
   ((pair? pat)
    (if (and (pair? (cdr pat)) (eq? (cadr pat) ellipsis))
        (let* ((after (cddr pat))
               (min-after (zinc-sr-pair-count after))
               (avail (zinc-sr-pair-count form))
               (n (- avail min-after)))
          (and (>= n 0)
               (let loop ((i 0) (f form) (matches '()))
                 (if (< i n)
                     (let ((b (zinc-sr-match (car pat) (car f) literals ellipsis '())))
                       (and b (loop (+ i 1) (cdr f) (cons b matches))))
                     (let* ((matches (reverse matches))
                            (vars (zinc-sr-pattern-vars (car pat) literals ellipsis))
                            (seqs (map (lambda (v)
                                         (cons v (make-zinc-seq
                                                  (map (lambda (b) (cdr (assq v b))) matches))))
                                       vars)))
                       (zinc-sr-match after f literals ellipsis (append seqs binds)))))))
        (and (pair? form)
             (let ((b (zinc-sr-match (car pat) (car form) literals ellipsis binds)))
               (and b (zinc-sr-match (cdr pat) (cdr form) literals ellipsis b))))))
   ((null? pat) (and (null? form) binds))
   ((vector? pat)
    (and (vector? form)
         (zinc-sr-match (vector->list pat) (vector->list form) literals ellipsis binds)))
   (else (and (equal? pat form) binds))))

(define (zinc-sr-template-vars t binds)
  (cond ((symbol? t) (let ((b (assq t binds))) (if b (list t) '())))
        ((pair? t) (append (zinc-sr-template-vars (car t) binds)
                           (zinc-sr-template-vars (cdr t) binds)))
        ((vector? t) (zinc-sr-template-vars (vector->list t) binds))
        (else '())))

(define (zinc-sr-expand t binds ellipsis)
  (cond
   ((symbol? t)
    (let ((b (assq t binds)))
      (cond ((not b) t)
            ((zinc-seq? (cdr b)) (error "syntax-rules: variable used without ... :" t))
            (else (cdr b)))))
   ((pair? t)
    (cond
     ((and ellipsis (eq? (car t) ellipsis) (pair? (cdr t)))
      ;; (... ...) escapes the ellipsis
      (zinc-sr-expand (cadr t) binds #f))
     ((and ellipsis (pair? (cdr t)) (eq? (cadr t) ellipsis))
      (let loop ((rest (cddr t)) (depth 1))
        (if (and (pair? rest) (eq? (car rest) ellipsis))
            (loop (cdr rest) (+ depth 1))
            (append (zinc-sr-expand-ellipsis (car t) binds ellipsis depth)
                    (zinc-sr-expand rest binds ellipsis)))))
     (else (cons (zinc-sr-expand (car t) binds ellipsis)
                 (zinc-sr-expand (cdr t) binds ellipsis)))))
   ((vector? t) (list->vector (zinc-sr-expand (vector->list t) binds ellipsis)))
   (else t)))

(define (zinc-sr-expand-ellipsis t binds ellipsis depth)
  (let* ((vars (filter (lambda (v) (zinc-seq? (cdr (assq v binds))))
                       (zinc-sr-template-vars t binds)))
         (lens (map (lambda (v) (length (zinc-seq-items (cdr (assq v binds))))) vars)))
    (if (null? vars) (error "syntax-rules: no variable to repeat before ..."))
    (let ((n (car lens)))
      (if (not (every (lambda (l) (= l n)) lens))
          (error "syntax-rules: ellipsis variables have different lengths"))
      (let loop ((i 0) (acc '()))
        (if (= i n)
            (reverse acc)
            (let* ((b (append (map (lambda (v)
                                     (cons v (list-ref (zinc-seq-items (cdr (assq v binds))) i)))
                                   vars)
                              binds))
                   (items (if (> depth 1)
                              (zinc-sr-expand-ellipsis t b ellipsis (- depth 1))
                              (list (zinc-sr-expand t b ellipsis)))))
              (loop (+ i 1) (append (reverse items) acc))))))))

;; ---- Derived forms ----------------------------------------------------------------------------
(define (zinc-unquote-tag? x tag) (and (pair? x) (eq? (car x) tag) (pair? (cdr x))))

(define (zinc-qq x depth)
  (cond
   ((pair? x)
    (cond
     ((zinc-unquote-tag? x 'unquote)
      (if (= depth 1)
          (cadr x)
          (list (zq list) (zq 'unquote) (zinc-qq (cadr x) (- depth 1)))))
     ((zinc-unquote-tag? x 'unquote-splicing)
      (if (= depth 1)
          (error "unquote-splicing: not in a list")
          (list (zq list) (zq 'unquote-splicing) (zinc-qq (cadr x) (- depth 1)))))
     ((zinc-unquote-tag? x 'quasiquote)
      (list (zq list) (zq 'quasiquote) (zinc-qq (cadr x) (+ depth 1))))
     ((and (= depth 1) (zinc-unquote-tag? (car x) 'unquote-splicing))
      (list (zq append) (cadar x) (zinc-qq (cdr x) depth)))
     (else (list (zq cons) (zinc-qq (car x) depth) (zinc-qq (cdr x) depth)))))
   ((vector? x) (list (zq list->vector) (zinc-qq (vector->list x) depth)))
   (else (zq x))))

(define (zinc-expand-cond clauses)
  (if (null? clauses)
      (zq (void))
      (let ((c (car clauses)) (rest (cdr clauses)))
        (cond
         ((not (and (pair? c) (>= (zinc-length c) 1))) (zinc-ill-formed 'cond))
         ((eq? (car c) 'else) (cons (zk 'begin) (cdr c)))
         ((null? (cdr c)) (list (zk 'or) (car c) (zinc-expand-cond rest)))
         ((and (eq? (cadr c) '=>) (pair? (cddr c)))
          (let ((t (zinc-gensym "cond-test")))
            (list (zk 'let) (list (list t (car c)))
                  (list (zk 'if) t (list (caddr c) t) (zinc-expand-cond rest)))))
         (else (list (zk 'if) (car c) (cons (zk 'begin) (cdr c)) (zinc-expand-cond rest)))))))

(define (zinc-expand-case x)
  (if (< (zinc-length x) 2) (zinc-ill-formed 'case))
  (let ((t (zinc-gensym "case-key")))
    (list (zk 'let) (list (list t (cadr x)))
          (let loop ((cl (cddr x)))
            (if (null? cl)
                (zq (void))
                (let* ((c (car cl))
                       (data (car c))
                       (body (cdr c))
                       (action (if (and (pair? body) (eq? (car body) '=>) (pair? (cdr body)))
                                   (list (cadr body) t)
                                   (cons (zk 'begin) body))))
                  (if (eq? data 'else)
                      action
                      (list (zk 'if)
                            (if (and (pair? data) (null? (cdr data)))
                                (list (zq eqv?) t (zq (car data)))
                                (list (zq memv) t (zq data)))
                            action
                            (loop (cdr cl))))))))))

(define (zinc-expand-do x)
  (if (< (zinc-length x) 3) (zinc-ill-formed 'do))
  (let* ((specs (cadr x))
         (test-clause (caddr x))
         (body (cdddr x))
         (loop (zinc-gensym "do-loop")))
    (for-each (lambda (s) (if (not (and (pair? s) (pair? (cdr s)))) (zinc-ill-formed 'do))) specs)
    (list (zk 'let) loop (map (lambda (s) (list (car s) (cadr s))) specs)
          (list (zk 'if) (car test-clause)
                (cons (zk 'begin) (cdr test-clause))
                (cons (zk 'begin)
                      (append body
                              (list (cons loop
                                          (map (lambda (s) (if (pair? (cddr s)) (caddr s) (car s)))
                                               specs)))))))))

(define (zinc-formals-symbols f)
  (cond ((null? f) '())
        ((symbol? f) (list f))
        ((pair? f) (cons (car f) (zinc-formals-symbols (cdr f))))
        (else (zinc-ill-formed 'formals))))

;; -> (new-formals . ((old . new) ...)): the same shape with fresh names
(define (zinc-rename-formals f)
  (cond ((null? f) (cons '() '()))
        ((symbol? f) (let ((n (zinc-gensym "v"))) (cons n (list (cons f n)))))
        ((pair? f)
         (let ((a (zinc-rename-formals (car f))) (d (zinc-rename-formals (cdr f))))
           (cons (cons (car a) (car d)) (append (cdr a) (cdr d)))))
        (else (zinc-ill-formed 'formals))))

(define (zinc-cwv producer-form formals body-forms)
  (list (zq call-with-values)
        (list (zk 'lambda) '() producer-form)
        (cons (zk 'lambda) (cons formals body-forms))))

(define (zinc-expand-let-values x)
  (if (< (zinc-length x) 3) (zinc-ill-formed 'let-values))
  (let loop ((bs (cadr x)) (renames '()))
    (if (null? bs)
        (cons (zk 'let) (cons (map (lambda (p) (list (car p) (cdr p))) renames) (cddr x)))
        (let ((r (zinc-rename-formals (caar bs))))
          (zinc-cwv (cadar bs) (car r) (list (loop (cdr bs) (append (cdr r) renames))))))))

(define (zinc-expand-let*-values x)
  (if (< (zinc-length x) 3) (zinc-ill-formed 'let*-values))
  (let loop ((bs (cadr x)))
    (if (null? bs)
        (cons (zk 'let) (cons '() (cddr x)))
        (zinc-cwv (cadar bs) (caar bs) (list (loop (cdr bs)))))))

(define (zinc-expand-define-values x)
  (if (not (= (zinc-length x) 3)) (zinc-ill-formed 'define-values))
  (let* ((formals (cadr x))
         (r (zinc-rename-formals formals)))
    (cons (zk 'begin)
          (append (map (lambda (v) (list (zk 'define) v #f)) (zinc-formals-symbols formals))
                  (list (zinc-cwv (caddr x) (car r)
                                  (append
                                   (map (lambda (p) (list (zk 'set!) (car p) (cdr p))) (cdr r))
                                   (list (zq (void))))))))))

;; -- records ----------------------------------------------------------------------------------------
(define-record-type zinc-rtd
  (make-zinc-rtd name fields)
  zinc-rtd?
  (name zinc-rtd-name)
  (fields zinc-rtd-fields))

(define-record-type zinc-rec
  (make-zinc-rec rtd vals)
  zinc-rec?
  (rtd zinc-rec-rtd)
  (vals zinc-rec-vals))

(define (zinc-field-index rtd field)
  (let loop ((fs (zinc-rtd-fields rtd)) (i 0))
    (cond ((null? fs) (error "record: unknown field" field))
          ((eq? (car fs) field) i)
          (else (loop (cdr fs) (+ i 1))))))

(define (zinc-rtd-constructor rtd cfields)
  (let* ((n (length cfields))
         (size (length (zinc-rtd-fields rtd)))
         (idxs (map (lambda (f) (zinc-field-index rtd f)) cfields)))
    (lambda args
      (if (not (= (length args) n)) (zinc-arity-error))
      (let ((vals (make-vector size #f)))
        (let loop ((is idxs) (as args))
          (if (pair? is)
              (begin (vector-set! vals (car is) (car as)) (loop (cdr is) (cdr as)))))
        (make-zinc-rec rtd vals)))))

(define (zinc-rtd-predicate rtd)
  (lambda (x) (and (zinc-rec? x) (eq? (zinc-rec-rtd x) rtd))))

(define (zinc-rtd-accessor rtd field)
  (let ((i (zinc-field-index rtd field)))
    (lambda (r)
      (if (and (zinc-rec? r) (eq? (zinc-rec-rtd r) rtd))
          (vector-ref (zinc-rec-vals r) i)
          (error "record accessor: wrong record type:" field)))))

(define (zinc-rtd-modifier rtd field)
  (let ((i (zinc-field-index rtd field)))
    (lambda (r v)
      (if (and (zinc-rec? r) (eq? (zinc-rec-rtd r) rtd))
          (begin (vector-set! (zinc-rec-vals r) i v) (void))
          (error "record modifier: wrong record type:" field)))))

(define (zinc-expand-define-record-type x)
  (if (< (zinc-length x) 4) (zinc-ill-formed 'define-record-type))
  (let* ((tname (if (pair? (cadr x)) (car (cadr x)) (cadr x)))
         (ctor (caddr x))
         (pred (cadddr x))
         (specs (cddddr x))
         (fields (map (lambda (s) (if (pair? s) (car s) s)) specs))
         (def (lambda (name form) (list (zk 'define) name form))))
    (if (not (symbol? tname)) (zinc-ill-formed 'define-record-type))
    (cons (zk 'begin)
          (append
           (list (def tname (list (zq make-zinc-rtd) (zq tname) (zq fields))))
           (cond ((symbol? ctor)
                  (list (def ctor (list (zq zinc-rtd-constructor) tname (zq fields)))))
                 ((pair? ctor)
                  (list (def (car ctor) (list (zq zinc-rtd-constructor) tname (zq (cdr ctor))))))
                 (else '()))
           (if (symbol? pred)
               (list (def pred (list (zq zinc-rtd-predicate) tname)))
               '())
           (apply append
                  (map (lambda (s)
                         (if (pair? s)
                             (append
                              (if (pair? (cdr s))
                                  (list (def (cadr s)
                                             (list (zq zinc-rtd-accessor) tname (zq (car s)))))
                                  '())
                              (if (and (pair? (cdr s)) (pair? (cddr s)))
                                  (list (def (caddr s)
                                             (list (zq zinc-rtd-modifier) tname (zq (car s)))))
                                  '()))
                             '()))
                       specs))))))

;; -- promises -----------------------------------------------------------------------------------------
(define-record-type zinc-promise
  (make-zinc-promise box)
  zinc-promise?
  (box zinc-promise-box zinc-promise-box-set!))

;; box = (done? . value-or-thunk)
(define (zinc-delay-force thunk) (make-zinc-promise (cons #f thunk)))
(define (zinc-make-promise v)
  (if (zinc-promise? v) v (make-zinc-promise (cons #t v))))
(define (zinc-delay thunk)
  (zinc-delay-force (lambda () (zinc-make-promise (thunk)))))

(define (zinc-force p)
  (if (not (zinc-promise? p))
      p
      (let loop ()
        (let ((b (zinc-promise-box p)))
          (if (car b)
              (cdr b)
              (let* ((p2 ((cdr b))) (b2 (zinc-promise-box p2)))
                (if (not (car (zinc-promise-box p)))
                    (begin
                      (set-car! (zinc-promise-box p) (car b2))
                      (set-cdr! (zinc-promise-box p) (cdr b2))
                      (zinc-promise-box-set! p2 (zinc-promise-box p))))
                (loop)))))))

;; -- parameterize, guard, case-lambda ---------------------------------------------------------------------
(define (zinc-parameterize params vals thunk)
  (if (null? params)
      (thunk)
      (parameterize (((car params) (car vals)))
        (zinc-parameterize (cdr params) (cdr vals) thunk))))

(define zinc-no-match (list 'no-match))

(define (zinc-raise-continuable e) (r7rs-raise-continuable e))

(define (zinc-do-guard body handler)
  ((call-with-current-continuation
    (lambda (guard-k)
      (r7rs-with-exception-handler
       (lambda (condition)
         ((call-with-current-continuation
           (lambda (handler-k)
             (guard-k
              (lambda ()
                (let ((r (handler condition)))
                  (if (eq? r zinc-no-match)
                      (handler-k (lambda () (zinc-raise-continuable condition)))
                      r))))))))
       (lambda ()
         (call-with-values body
           (lambda args (guard-k (lambda () (apply values args)))))))))))

(define (zinc-make-case-lambda arities . procs)
  (lambda args
    (let ((n (length args)))
      (let loop ((as arities) (ps procs))
        (cond ((null? as) (error "case-lambda: no clause matches the arguments"))
              ((let ((a (car as))) (if (cdr a) (>= n (car a)) (= n (car a))))
               (apply (car ps) args))
              (else (loop (cdr as) (cdr ps))))))))

(define (zinc-init-derived-forms!)
  (zinc-defexpander let*
    (lambda (x scope)
      (if (< (zinc-length x) 3) (zinc-ill-formed 'let*))
      (let ((bindings (zinc-parse-bindings (cadr x) 'let*)))
        (if (or (null? bindings) (null? (cdr bindings)))
            (cons (zk 'let) (cdr x))
            (list (zk 'let) (list (car bindings))
                  (cons (zk 'let*) (cons (cdr bindings) (cddr x))))))))
  (zinc-defexpander cond (lambda (x scope) (zinc-expand-cond (cdr x))))
  (zinc-defexpander case (lambda (x scope) (zinc-expand-case x)))
  (zinc-defexpander when
    (lambda (x scope)
      (if (< (zinc-length x) 2) (zinc-ill-formed 'when))
      (list (zk 'if) (cadr x) (cons (zk 'begin) (cddr x)) (zq (void)))))
  (zinc-defexpander unless
    (lambda (x scope)
      (if (< (zinc-length x) 2) (zinc-ill-formed 'unless))
      (list (zk 'if) (cadr x) (zq (void)) (cons (zk 'begin) (cddr x)))))
  (zinc-defexpander do (lambda (x scope) (zinc-expand-do x)))
  (zinc-defexpander quasiquote
    (lambda (x scope)
      (if (not (= (zinc-length x) 2)) (zinc-ill-formed 'quasiquote))
      (zinc-qq (cadr x) 1)))
  (zinc-defexpander let-values (lambda (x scope) (zinc-expand-let-values x)))
  (zinc-defexpander let*-values (lambda (x scope) (zinc-expand-let*-values x)))
  (zinc-defexpander define-values (lambda (x scope) (zinc-expand-define-values x)))
  (zinc-defexpander receive
    (lambda (x scope)
      (if (< (zinc-length x) 4) (zinc-ill-formed 'receive))
      (zinc-cwv (caddr x) (cadr x) (cdddr x))))
  (zinc-defexpander case-lambda
    (lambda (x scope)
      (let ((clauses (cdr x)))
        (for-each (lambda (c)
                    (if (not (and (pair? c) (< 1 (zinc-length c)))) (zinc-ill-formed 'case-lambda)))
                  clauses)
        (cons (zq zinc-make-case-lambda)
              (cons (zq (map (lambda (c)
                               (let ((p (zinc-parse-formals (car c) 'case-lambda)))
                                 (cons (length (car p)) (and (cdr p) #t))))
                             clauses))
                    (map (lambda (c) (cons (zk 'lambda) c)) clauses))))))
  (zinc-defexpander delay
    (lambda (x scope)
      (if (not (= (zinc-length x) 2)) (zinc-ill-formed 'delay))
      (list (zq zinc-delay) (list (zk 'lambda) '() (cadr x)))))
  (zinc-defexpander delay-force
    (lambda (x scope)
      (if (not (= (zinc-length x) 2)) (zinc-ill-formed 'delay-force))
      (list (zq zinc-delay-force) (list (zk 'lambda) '() (cadr x)))))
  (zinc-defexpander parameterize
    (lambda (x scope)
      (if (< (zinc-length x) 3) (zinc-ill-formed 'parameterize))
      (for-each (lambda (b) (if (not (= (zinc-length b) 2)) (zinc-ill-formed 'parameterize)))
                (cadr x))
      (list (zq zinc-parameterize)
            (cons (zq list) (map car (cadr x)))
            (cons (zq list) (map cadr (cadr x)))
            (cons (zk 'lambda) (cons '() (cddr x))))))
  (zinc-defexpander guard
    (lambda (x scope)
      (if (< (zinc-length x) 3) (zinc-ill-formed 'guard))
      (let* ((spec (cadr x))
             (var (car spec))
             (clauses (cdr spec))
             (has-else (and (pair? clauses)
                            (let ((l (car (last-pair clauses))))
                              (and (pair? l) (eq? (car l) 'else))))))
        (list (zq zinc-do-guard)
              (cons (zk 'lambda) (cons '() (cddr x)))
              (list (zk 'lambda) (list var)
                    (zinc-expand-cond (if has-else
                                          clauses
                                          (append clauses
                                                  (list (list 'else (zq zinc-no-match)))))))))))
  (zinc-defexpander define-record-type (lambda (x scope) (zinc-expand-define-record-type x)))
  (zinc-defexpander let1
    (lambda (x scope)
      (if (< (zinc-length x) 4) (zinc-ill-formed 'let1))
      (cons (zk 'let) (cons (list (list (cadr x) (caddr x))) (cdddr x)))))
  (zinc-defexpander inc!
    (lambda (x scope)
      (if (not (memv (zinc-length x) '(2 3))) (zinc-ill-formed 'inc!))
      (list (zk 'set!) (cadr x) (list (zq +) (cadr x) (if (pair? (cddr x)) (caddr x) 1)))))
  (zinc-defexpander dec!
    (lambda (x scope)
      (if (not (memv (zinc-length x) '(2 3))) (zinc-ill-formed 'dec!))
      (list (zk 'set!) (cadr x) (list (zq -) (cadr x) (if (pair? (cddr x)) (caddr x) 1)))))
  (zinc-defexpander dotimes
    (lambda (x scope)
      (if (or (< (zinc-length x) 2) (not (= (zinc-length (cadr x)) 2))) (zinc-ill-formed 'dotimes))
      (let ((i (car (cadr x))) (limit (zinc-gensym "limit")))
        (list (zk 'let) (list (list limit (cadr (cadr x))))
              (cons (zk 'do) (cons (list (list i 0 (list (zq +) i 1)))
                                   (cons (list (list (zq >=) i limit)) (cddr x)))))))))

;; Gambit special forms that user code must never get. As denied keywords they fail before
;; their operands are evaluated.
(define (zinc-init-denied-forms!)
  (for-each (lambda (name) (zinc-defkeyword! name 'denied #f))
            '(import export define-library include include-ci declare namespace c-lambda
              c-declare c-initialize c-define c-define-type define-structure define-type
              define-type-of-thread eval-when cond-expand define-cond-expand-feature)))

;; ---- The allowlist ------------------------------------------------------------------------------
;; zinc-groups: ((title name ...) ...) in display order; zinc-builtins: name -> group title;
;; zinc-builtin-values: name -> the original procedure (to tell redefinitions in (help)).
(define zinc-groups '())
(define zinc-builtins (make-table test: eq?))
(define zinc-builtin-values (make-table test: eq?))

(define (zinc-register-group! title entries)
  ;; entries: ((name . value) ...)
  (for-each (lambda (e)
              (zinc-global-set! (car e) (cdr e))
              (table-set! zinc-builtins (car e) title))
            entries)
  (set! zinc-groups
        (append zinc-groups (list (cons title (map car entries))))))

(define-macro (zinc-allow title . items)
  `(zinc-register-group!
    ,title
    (list ,@(map (lambda (item)
                   (if (pair? item)
                       `(cons ',(car item) ,(cadr item))
                       `(cons ',item ,item)))
                 items))))

;; -- shims over Gambit -----------------------------------------------------------------------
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

(define (zinc-string-index s pred)
  (let ((test (if (char? pred) (lambda (c) (char=? c pred)) pred))
        (n (string-length s)))
    (let loop ((i 0))
      (cond ((= i n) #f) ((test (string-ref s i)) i) (else (loop (+ i 1)))))))

(define (zinc-fold-left f init . lists)
  (if (and (pair? lists) (null? (cdr lists)))
      (let loop ((acc init) (l (car lists)))
        (if (null? l) acc (loop (f acc (car l)) (cdr l))))
      (let loop ((acc init) (ls lists))
        (if (any null? ls)
            acc
            (loop (apply f acc (map car ls)) (map cdr ls))))))

(define (zinc-reduce f ridentity l)
  (if (null? l) ridentity
      (let loop ((acc (car l)) (l (cdr l)))
        (if (null? l) acc (loop (f (car l) acc) (cdr l))))))

(define (zinc-list-index pred l)
  (let loop ((l l) (i 0))
    (cond ((null? l) #f) ((pred (car l)) i) (else (loop (cdr l) (+ i 1))))))

(define (zinc-assp pred alist)
  (let loop ((l alist))
    (cond ((null? l) #f) ((pred (caar l)) (car l)) (else (loop (cdr l))))))

(define (zinc-append-map f . ls) (apply append (apply map f ls)))
(define (zinc-filter-map f l)
  (let loop ((l l) (acc '()))
    (if (null? l) (reverse acc)
        (let ((v (f (car l)))) (loop (cdr l) (if v (cons v acc) acc))))))
(define (zinc-delete-duplicates l . rest)
  (let ((same? (if (pair? rest) (car rest) equal?)))
    (let loop ((l l) (acc '()))
      (cond ((null? l) (reverse acc))
            ((any (lambda (y) (same? y (car l))) acc) (loop (cdr l) acc))
            (else (loop (cdr l) (cons (car l) acc)))))))

(define (zinc-remove-obj same?)
  (lambda (obj l) (filter (lambda (x) (not (same? x obj))) l)))

(define (zinc-vector-sort less v) (list->vector (list-sort less (vector->list v))))
(define (zinc-vector-sort! less v)
  (let ((sorted (zinc-vector-sort less v)))
    (let loop ((i 0))
      (if (< i (vector-length v))
          (begin (vector-set! v i (vector-ref sorted i)) (loop (+ i 1)))))))

(define (zinc-map-with-index f l)
  (let loop ((l l) (i 0) (acc '()))
    (if (null? l) (reverse acc) (loop (cdr l) (+ i 1) (cons (f i (car l)) acc)))))
(define (zinc-intersperse sep l)
  (if (or (null? l) (null? (cdr l))) l
      (cons (car l) (let loop ((l (cdr l)))
                      (if (null? l) '() (cons sep (cons (car l) (loop (cdr l)))))))))

(define (zinc-div x y)
  (if (> y 0) (floor (/ x y)) (ceiling (/ x y))))
(define (zinc-mod x y) (- x (* y (zinc-div x y))))
(define (zinc-div-and-mod x y) (let ((d (zinc-div x y))) (values d (- x (* y d)))))

(define (zinc-gensym-proc . args) (zinc-gensym "g"))
(define (zinc-raise e) (raise e))
(define (zinc-identity x) x)

;; -- ports: only the capture port and string ports the program opened -------------------------------
(define (zinc-port-arg who rest)
  (cond ((null? rest) #f)
        ((and (null? (cdr rest)) (zinc-safe-port? (car rest))) (car rest))
        (else (error (string-append who ": only string ports are available")))))

(define (zinc-display x . rest)
  (let ((p (zinc-port-arg "display" rest))) (if p (display x p) (display x))))
(define (zinc-write x . rest)
  (let ((p (zinc-port-arg "write" rest))) (if p (write x p) (write x))))
(define (zinc-write-shared x . rest)
  (let ((p (zinc-port-arg "write-shared" rest))) (if p (write-shared x p) (write-shared x))))
(define (zinc-write-simple x . rest)
  (let ((p (zinc-port-arg "write-simple" rest))) (if p (write-simple x p) (write-simple x))))
(define (zinc-newline . rest)
  (let ((p (zinc-port-arg "newline" rest))) (if p (newline p) (newline))))
(define (zinc-write-char c . rest)
  (let ((p (zinc-port-arg "write-char" rest))) (if p (write-char c p) (write-char c))))
(define (zinc-write-string s . rest)
  (let ((p (zinc-port-arg "write-string" rest))) (if p (write-string s p) (write-string s))))
(define (zinc-print . args) (for-each display args) (newline))

(define (zinc-read-char . rest)
  (let ((p (zinc-port-arg "read-char" rest))) (if p (read-char p) (read-char))))
(define (zinc-peek-char . rest)
  (let ((p (zinc-port-arg "peek-char" rest))) (if p (peek-char p) (peek-char))))
(define (zinc-read-line . rest)
  (let ((p (zinc-port-arg "read-line" rest))) (if p (read-line p) (read-line))))
(define (zinc-read-string k . rest)
  (let ((p (zinc-port-arg "read-string" rest))) (if p (read-string k p) (read-string k))))
(define (zinc-char-ready? . rest)
  (let ((p (zinc-port-arg "char-ready?" rest))) (if p (char-ready? p) (char-ready?))))
(define (zinc-read . rest)
  (let* ((p (zinc-port-arg "read" rest))
         (d (if p (read p) (read))))
    (zinc-check-datum! d)
    d))
(define (zinc-read-from-string s)
  (let ((d (read (open-input-string s))))
    (zinc-check-datum! d)
    d))

(define (zinc-open-input-string s) (zinc-register-port! (open-input-string s) 'input))
(define (zinc-open-output-string) (zinc-register-port! (open-output-string) ""))
(define (zinc-get-output-string p)
  (let ((acc (and (zinc-safe-port? p) (table-ref zinc-safe-ports p #f))))
    (if (not (string? acc))
        (error "get-output-string: expected a string port opened by open-output-string")
        (let ((all (string-append acc (get-output-string p))))
          (table-set! zinc-safe-ports p all)
          all))))
(define (zinc-call-with-output-string . args)
  (let ((proc (car (last-pair args))) (p (zinc-open-output-string)))
    (proc p)
    (zinc-get-output-string p)))
(define (zinc-with-output-to-string thunk)
  (let ((p (zinc-open-output-string)))
    (parameterize ((current-output-port p)) (thunk))
    (zinc-get-output-string p)))
(define (zinc-write-to-string x)
  (call-with-output-string "" (lambda (p) (write x p))))
(define (zinc-current-output-port) (current-output-port))

;; -- hashtables over Gambit tables ---------------------------------------------------------------------
(define zinc-absent (list 'absent))
(define (zinc-make-eq-hashtable . _) (make-table test: eq?))
(define (zinc-make-eqv-hashtable . _) (make-table test: eqv?))
(define (zinc-make-hashtable hash equiv . _)
  (cond ((eq? equiv (table-ref zinc-builtin-values 'eq? #f)) (make-table test: eq?))
        ((eq? equiv (table-ref zinc-builtin-values 'eqv? #f)) (make-table test: eqv?))
        ((or (eq? equiv (table-ref zinc-builtin-values 'equal? #f))
             (eq? equiv (table-ref zinc-builtin-values 'string=? #f)))
         (make-table test: equal?))
        (else (error "make-hashtable: the equivalence must be eq?, eqv?, equal? or string=?"))))
(define (zinc-hashtable-ref t k default) (table-ref t k default))
(define (zinc-hashtable-set! t k v) (table-set! t k v))
(define (zinc-hashtable-delete! t k) (table-set! t k))
(define (zinc-hashtable-contains? t k) (not (eq? (table-ref t k zinc-absent) zinc-absent)))
(define (zinc-hashtable-update! t k proc default) (table-set! t k (proc (table-ref t k default))))
(define (zinc-hashtable-keys t) (list->vector (map car (table->list t))))
(define (zinc-hashtable-entries t)
  (let ((l (table->list t)))
    (values (list->vector (map car l)) (list->vector (map cdr l)))))
(define (zinc-hashtable-clear! t) (for-each (lambda (p) (table-set! t (car p))) (table->list t)))

;; -- help ---------------------------------------------------------------------------------------------
(define zinc-help-intro
  (string-append
   "Zinc Scheme REPL (Gambit, experimental)\n\n"
   "Write Scheme in the cell and press Run (Ctrl+Return). Every form runs in order; text from\n"
   "display, write and print appears first, then the value of the last form.\n"
   "Definitions persist between runs of the same cell until a timeout (10 s), Stop or crash.\n"
   "The cell cannot read files, the network, the note or the host: it only sees the names below.\n\n"
   "  (help)          this overview\n"
   "  (help 'name)    whether name is available, and what it is\n\n"
   "Available names:\n"))

(define (zinc-wrap-names names width)
  (let loop ((ns names) (line "  ") (lines '()))
    (cond ((null? ns) (reverse (cons line lines)))
          ((and (> (string-length line) 2)
                (> (+ (string-length line) 1 (string-length (symbol->string (car ns)))) width))
           (loop ns "  " (cons line lines)))
          (else (loop (cdr ns)
                      (if (> (string-length line) 2)
                          (string-append line " " (symbol->string (car ns)))
                          (string-append line (symbol->string (car ns))))
                      lines)))))

(define (zinc-help-overview)
  (apply string-append
         zinc-help-intro
         (map (lambda (g)
                (apply string-append (car g) ":\n"
                       (map (lambda (l) (string-append l "\n"))
                            (zinc-wrap-names (cdr g) 88))))
              zinc-groups)))

;; The public syntax names, for (help); the compiler recognises them through zinc-syntax.
(define zinc-syntax-names
  '(define begin quote lambda if set! cond case and or let let* letrec letrec* let-values
    let*-values when unless do case-lambda quasiquote unquote unquote-splicing let1 receive
    define-values define-record-type define-syntax let-syntax letrec-syntax syntax-rules
    define-macro delay delay-force parameterize guard dotimes inc! dec!))

(define (zinc-describe-name name)
  (let ((group (table-ref zinc-builtins name #f))
        (box (table-ref zinc-globals name #f))
        (text (symbol->string name)))
    (cond ((and (memq name zinc-syntax-names) (table-ref zinc-syntax name #f))
           (string-append text ": built-in syntax."))
          ((and group (eq? (car box) (table-ref zinc-builtin-values name #f)))
           (string-append text ": built-in procedure ("
                          (list->string (map char-downcase (string->list group))) ")."))
          ((and box (not (eq? (car box) zinc-unbound)))
           (let ((v (car box)))
             (if (procedure? v)
                 (string-append text ": procedure defined in this cell.")
                 (string-append text ": variable defined in this cell, currently "
                                (zinc-written v) "."))))
          ((table-ref zinc-syntax name #f) (string-append text ": macro defined in this cell."))
          (else (string-append text ": not available in Zinc. Run (help) for the list of names.")))))

;; call/cc whose continuations refuse to be invoked after the evaluation that captured them
;; has finished. Escapes and re-entry inside one evaluation work as usual.
(define (zinc-call/cc receiver)
  (let ((generation zinc-generation))
    (call-with-current-continuation
     (lambda (k)
       (receiver
        (lambda args
          (if (not (eqv? generation zinc-generation))
              (error "continuation from an earlier evaluation cannot be resumed"))
          (apply k args)))))))

(define (zinc-help . args)
  (cond ((null? args) (display (zinc-help-overview)))
        ((symbol? (car args)) (display (zinc-describe-name (car args))) (newline))
        ((string? (car args)) (display (zinc-describe-name (string->symbol (car args)))) (newline))
        (else (error "help: expected a symbol such as 'car")))
  (void))

(define (zinc-build-env!)
  (zinc-init-core-forms!)
  (zinc-init-derived-forms!)
  (zinc-init-denied-forms!)
  ;; user-visible syntax table: every core keyword
  (table-for-each (lambda (name kw) (table-set! zinc-syntax name kw)) zinc-core-keywords)
  (set! zinc-groups (list (cons "Syntax" zinc-syntax-names)))
  (zinc-allow "Equality and booleans"
    eqv? eq? equal? procedure? not boolean? boolean=?)
  (zinc-allow "Numbers"
    number? complex? real? rational? integer? exact? inexact? exact-integer? = < > <= >= zero?
    positive? negative? odd? even? finite? infinite? nan? max min + * - / abs
    (div zinc-div) (mod zinc-mod) (div-and-mod zinc-div-and-mod)
    floor/ floor-quotient floor-remainder truncate/ truncate-quotient truncate-remainder
    quotient remainder modulo numerator denominator floor ceiling truncate round exp log sin
    cos tan asin acos atan sqrt exact-integer-sqrt square gcd lcm expt number->string
    string->number exact inexact exact->inexact inexact->exact random-integer random-real
    bitwise-not bitwise-and bitwise-ior bitwise-xor arithmetic-shift)
  (zinc-allow "Pairs and lists"
    pair? cons car cdr set-car! set-cdr! caar cadr cdar cddr caaar caadr cadar caddr cdaar
    cdadr cddar cdddr null? list? list length append reverse list-tail list-ref list-copy
    map for-each find filter partition (fold-left zinc-fold-left) fold-right fold
    (reduce zinc-reduce) (remp remove) (remove (zinc-remove-obj equal?))
    (remv (zinc-remove-obj eqv?)) (remq (zinc-remove-obj eq?)) (memp find-tail) member memv
    memq (assp zinc-assp) assoc assv assq cons* iota make-list last-pair
    (list-index zinc-list-index) (append-map zinc-append-map) (filter-map zinc-filter-map)
    (delete-duplicates zinc-delete-duplicates) any every (for-all every) (exists any)
    list-sort (vector-sort zinc-vector-sort) (vector-sort! zinc-vector-sort!)
    (map-with-index zinc-map-with-index) (intersperse zinc-intersperse)
    (identity zinc-identity))
  (zinc-allow "Symbols and characters"
    symbol? symbol->string symbol=? string->symbol (gensym zinc-gensym-proc)
    char? char->integer integer->char char=? char<? char>? char<=? char>=? char-ci=?
    char-alphabetic? char-numeric? char-whitespace? char-upper-case? char-lower-case?
    char-upcase char-downcase digit-value)
  (zinc-allow "Strings"
    string? make-string string string-length string-ref string-set! string=? string<?
    string>? string<=? string>=? substring string-append string->list list->string
    string-for-each string-map string-copy string-fill! string-upcase string-downcase
    string-ci=? string-ci<? string-ci>? string-ci<=? string-ci>=? string-contains
    string-prefix? string-suffix? (string-index zinc-string-index)
    (string-split zinc-string-split) (string-join zinc-string-join)
    (write-to-string zinc-write-to-string) (read-from-string zinc-read-from-string))
  (zinc-allow "Vectors"
    vector? make-vector vector vector-length vector-ref vector-set! vector->list list->vector
    vector-fill! vector-map vector-for-each vector-append vector-copy subvector)
  (zinc-allow "Hashtables"
    (make-eq-hashtable zinc-make-eq-hashtable) (make-eqv-hashtable zinc-make-eqv-hashtable)
    (make-hashtable zinc-make-hashtable) (hashtable? table?) (hashtable-size table-length)
    (hashtable-ref zinc-hashtable-ref) (hashtable-set! zinc-hashtable-set!)
    (hashtable-delete! zinc-hashtable-delete!) (hashtable-contains? zinc-hashtable-contains?)
    (hashtable-update! zinc-hashtable-update!) (hashtable-copy table-copy)
    (hashtable-clear! zinc-hashtable-clear!) (hashtable-keys zinc-hashtable-keys)
    (hashtable-entries zinc-hashtable-entries) (equal-hash equal?-hash)
    (string-hash string=?-hash) (symbol-hash eq?-hash))
  (zinc-allow "Control"
    apply (call-with-current-continuation zinc-call/cc)
    (call/cc zinc-call/cc) dynamic-wind values call-with-values
    (with-exception-handler r7rs-with-exception-handler) (raise zinc-raise) (raise-continuable zinc-raise-continuable)
    make-parameter (force zinc-force) (make-promise zinc-make-promise) (promise? zinc-promise?)
    (error-object? zinc-error-object?) (error-object-message zinc-error-object-message)
    (error-object-irritants zinc-error-object-irritants))
  (zinc-allow "Output"
    (display zinc-display) (write zinc-write) (newline zinc-newline)
    (write-char zinc-write-char) (write-string zinc-write-string)
    (write-shared zinc-write-shared) (write-simple zinc-write-simple) (print zinc-print)
    error)
  (zinc-allow "String ports"
    (open-input-string zinc-open-input-string) (open-output-string zinc-open-output-string)
    (get-output-string zinc-get-output-string)
    (call-with-output-string zinc-call-with-output-string)
    (with-output-to-string zinc-with-output-to-string)
    (current-output-port zinc-current-output-port)
    (read zinc-read) (read-char zinc-read-char) (peek-char zinc-peek-char)
    (read-line zinc-read-line) (read-string zinc-read-string) (char-ready? zinc-char-ready?)
    eof-object eof-object?)
  (zinc-allow "Help" (help zinc-help))
  ;; Remember the original value of every builtin for (help) and make-hashtable.
  (table-for-each (lambda (name group)
                    (table-set! zinc-builtin-values name (car (zinc-global-box name))))
                  zinc-builtins))

(define zinc-env-ready #f)
(define (zinc-ensure-env!)
  (if (not zinc-env-ready)
      (begin (zinc-build-env!) (set! zinc-env-ready #t))))

;; ---- Evaluating -----------------------------------------------------------------------------------
(define (zinc-eval-toplevel datum)
  ((zinc-compile datum #f) #f))

;; ---- Extension command library (one-shot runs only) -----------------------------------------
(define-record-type zinc-result
  (make-zinc-result kind text)
  zinc-result?
  (kind zinc-result-kind)
  (text zinc-result-text))

(define zinc-commands (make-table test: equal?))
(define zinc-cap-read #f)
(define zinc-cap-replace #f)
(define zinc-input-command "")
(define zinc-input-selection "")

(define (zinc-install-library!)
  (zinc-register-group!
   "Zinc commands"
   (list
    (cons 'define-command
          (lambda (name proc)
            (if (not (string? name)) (error "define-command: expected a string" name))
            (if (not (procedure? proc)) (error "define-command: expected a procedure" proc))
            (if (table-ref zinc-commands name #f)
                (error "define-command: command already defined" name))
            (table-set! zinc-commands name proc)))
    (cons 'command-name (lambda () zinc-input-command))
    (cons 'selection
          (lambda ()
            (if (not zinc-cap-read)
                (raise (make-zinc-capability-error
                        "selection: command lacks the selection.read capability")))
            zinc-input-selection))
    (cons 'message
          (lambda (text)
            (if (not (string? text)) (error "message: expected a string" text))
            (make-zinc-result "message" text)))
    (cons 'replace-selection
          (lambda (text)
            (if (not (string? text)) (error "replace-selection: expected a string" text))
            (if (not zinc-cap-replace)
                (raise (make-zinc-capability-error
                        "replace-selection: command lacks the selection.replace capability")))
            (make-zinc-result "replaceSelection" text)))
    (cons 'zinc-result? zinc-result?))))

;; Evaluates every form, finds the command, runs it and checks its result. Sets zinc-fields.
(define (zinc-command-thunk source entry command)
  (lambda ()
    (zinc-ensure-env!)
    (zinc-install-library!)
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-set-error! "syntax-error" (cddr parsed) (cadr parsed))
          (let loop ((forms (cdr parsed)))
            (if (pair? forms)
                (let ((failed (zinc-guard (lambda () (zinc-eval-toplevel (cdar forms)) #f)
                                          (lambda (e) (list e)))))
                  (if failed
                      (zinc-fail! (car failed) (caar forms))
                      (loop (cdr forms))))
                (let ((proc (table-ref zinc-commands command #f)))
                  (if (not proc)
                      (zinc-set-error!
                       "unknown-command"
                       (string-append entry " defines no command "
                                      (zinc-written command))
                       0)
                      (let ((r (zinc-guard (lambda () (list 'ok (proc)))
                                           (lambda (e) (list 'err e)))))
                        (cond ((eq? (car r) 'err) (zinc-fail! (cadr r) 0))
                              ((zinc-result? (cadr r))
                               (zinc-set-field! 0 "ok")
                               (zinc-set-field! 4 (zinc-result-kind (cadr r)))
                               (zinc-set-field! 5 (zinc-result-text (cadr r))))
                              (else
                               (zinc-set-error!
                                "invalid-result"
                                (string-append
                                 "command returned "
                                 (zinc-written (cadr r))
                                 " instead of (message ...) or (replace-selection ...)")
                                0))))))))))))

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
                                   read? replace? selection selection-len log-limit timeout-ms)
  (unsigned-int64 int unsigned-int64 int unsigned-int64 int int int unsigned-int64 int int int)
  int "zinc_gambit_run_command" ""
  (zinc-entry
   (lambda ()
     (zinc-reset-fields!)
     (zinc-begin-output! log-limit)
     (let ((source (zinc-in-string source source-len))
           (entry (zinc-in-string entry entry-len))
           (command (zinc-in-string command command-len))
           (selection (zinc-in-string selection selection-len)))
       (set! zinc-cap-read (not (= read? 0)))
       (set! zinc-cap-replace (not (= replace? 0)))
       (set! zinc-input-command command)
       (set! zinc-input-selection selection)
       (zinc-finish!
        (zinc-run-with-deadline! (zinc-command-thunk source entry command) timeout-ms))))))

;; ---- REPL ---------------------------------------------------------------------------------------
(define zinc-repl-value-limit 0)

(define (zinc-void? v) (eq? v (void)))

(define (zinc-repl-thunk source)
  (lambda ()
    (zinc-ensure-env!)
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-set-error! "syntax-error" (cddr parsed) (cadr parsed))
          (let loop ((forms (cdr parsed)) (value (void)))
            (if (pair? forms)
                (let ((r (zinc-guard (lambda () (list 'ok (zinc-eval-toplevel (cdar forms))))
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
       (zinc-finish! (zinc-run-with-deadline! (zinc-repl-thunk source) timeout-ms))))))

;; Size in bytes of field i as UTF-8; zinc_gambit_field_copy then writes those bytes.
(c-define (zinc-gambit-field-size i) (int) int "zinc_gambit_field_size" ""
  (zinc-field-size i))

(c-define (zinc-gambit-field-copy address) (unsigned-int64) int "zinc_gambit_field_copy" ""
  (zinc-field-copy! address))
