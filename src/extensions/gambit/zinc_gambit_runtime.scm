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
    (help . "(help): lists Zinc's additions. (help 'name): describes one of them.")
    (define-command . "(define-command \"name\" thunk): registers an extension command; the thunk returns (message text) or (replace-selection text). Extension runs only.")
    (command-name . "(command-name): the name of the command being run. Extension runs only.")
    (selection . "(selection): the selected text; needs the selection.read capability. Extension runs only.")
    (replace-selection . "(replace-selection text): a command result that replaces the selection; needs the selection.replace capability. Extension runs only.")
    (message . "(message text): a command result that shows text to the user. Extension runs only.")))

(define zinc-commands-installed #f)

(define (zinc-help . args)
  (cond ((null? args)
         (display "Zinc Scheme REPL: Gambit with full access to this computer.\n")
         (display "Zinc adds: print, help, string-split, string-join")
         (if zinc-commands-installed
             (display ", define-command, command-name, selection, replace-selection, message"))
         (newline)
         (display "Everything else is Gambit Scheme; see ")
         (display zinc-help-url)
         (newline))
        (else
         (let* ((name (car args))
                (entry (and (symbol? name) (assq name zinc-help-entries))))
           (cond ((and entry (or zinc-commands-installed
                                 (memq name '(print help string-split string-join))))
                  (display (cdr entry)) (newline))
                 (else
                  (display name)
                  (display ": not a Zinc addition; see the Gambit manual at ")
                  (display zinc-help-url)
                  (newline)))))))

(define zinc-prelude-ready #f)
(define (zinc-ensure-prelude!)
  (if (not zinc-prelude-ready)
      (begin (##set-module-search-order! '("~~lib" "~~userlib"))  ; gsi's default; not set when embedded
             (zinc-define-global! 'print zinc-print)
             (zinc-define-global! 'help zinc-help)
             (zinc-define-global! 'string-split zinc-string-split)
             (zinc-define-global! 'string-join zinc-string-join)
             (set! zinc-prelude-ready #t))))

;; Evaluates one top-level form in the interaction environment.
(define (zinc-eval-toplevel form) (eval form))

;; ---- Extension command library (one-shot runs only) -----------------------------------------
(define-record-type zinc-result
  (make-zinc-result kind text)
  zinc-result?
  (kind zinc-result-kind)
  (text zinc-result-text))

(define zinc-commands (make-table test: equal?))   ; name -> (proc . line of its define-command)
(define zinc-cap-read #f)
(define zinc-cap-replace #f)
(define zinc-input-command "")
(define zinc-input-selection "")
(define zinc-current-line 0)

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
            (make-zinc-result "replaceSelection" text))))))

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
       (zinc-finish! (zinc-run-with-deadline! (zinc-repl-thunk source) timeout-ms))))))

(c-define (zinc-gambit-run-init source source-len path path-len output-limit)
  (unsigned-int64 int unsigned-int64 int int) int "zinc_gambit_run_init" ""
  (zinc-entry
   (lambda ()
     (zinc-reset-fields!)
     (zinc-begin-output! output-limit)
     (let ((source (zinc-in-string source source-len))
           (path (zinc-in-string path path-len)))
       (zinc-finish! (zinc-run-with-deadline! (zinc-init-thunk source path) 0))))))

;; Size in bytes of field i as UTF-8; zinc_gambit_field_copy then writes those bytes.
(c-define (zinc-gambit-field-size i) (int) int "zinc_gambit_field_size" ""
  (zinc-field-size i))

(c-define (zinc-gambit-field-copy address) (unsigned-int64) int "zinc_gambit_field_copy" ""
  (zinc-field-copy! address))
