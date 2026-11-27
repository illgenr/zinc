;; Gambit side of the experimental Gambit extension helper (plan/gambit-scheme.md, phase 1).
;; Compiled with gsc (cmake/ZincGambit.cmake, zinc_gambit_add_scheme) and linked into
;; zinc-extension-host-gambit; src/extensions/SchemeRuntimeGambit.cpp calls the c-define'd entry
;; points at the bottom. The C++ side builds the JSON replies; this file returns plain string
;; fields through zinc_gambit_field.
;;
;; EXPERIMENTAL: not contained. Extension and REPL code runs in Gambit's interpreter with the
;; full Gambit global environment: `load`, files, processes, `exit`, the console port and the
;; `##` internals are all reachable. Only stdin (current-input-port is empty) and
;; current-output-port (captured) are redirected. Containment is the next phase; do not ship
;; this helper.
;;
;; Design:
;;  - Source text is read form by form with Gambit's reader, tracking the line where each
;;    form starts; every form is then run with `eval` in the global interpreter environment.
;;  - Each run happens in a Scheme thread. The primordial thread polls thread-join! every
;;    20 ms, draining the thread's output string port into a capped buffer, until the thread
;;    finishes or the deadline passes (the green-thread scheduler is preemptive, so a loop that
;;    never returns is still interrupted); a timed-out thread is terminated.
;;  - Results are stored in zinc-fields (a vector of strings) read by zinc_gambit_field.

;; ---- Field vector -------------------------------------------------------------------------
;; 0 status: "ok" | "error" | "timeout"      1 code     2 message    3 line ("0" when unknown)
;; 4 kind:   "message" | "replaceSelection" (commands) or "value" (REPL; absent for void)
;; 5 text (result text or written value)     6 output   7 truncated ("1" or "")
(define zinc-fields (make-vector 8 ""))

(define (zinc-set-field! i v) (vector-set! zinc-fields i v))

(define (zinc-reset-fields!)
  (let loop ((i 0))
    (if (< i 8) (begin (zinc-set-field! i "") (loop (+ i 1)))))
  (zinc-set-field! 3 "0"))

(define (zinc-set-error! code message line)
  (zinc-set-field! 0 "error")
  (zinc-set-field! 1 code)
  (zinc-set-field! 2 message)
  (zinc-set-field! 3 (number->string line)))

;; ---- Biwa-compatible shims ---------------------------------------------------------------
;; Gambit 4.9.8 has `list-sort` with the (list-sort less list) argument order already. It
;; lacks string-split, string-join and dotimes (Biwa has all three), shimmed here:
;;  - (string-split str sep): sep is a string (or char); splits at every occurrence like
;;    JavaScript's String.split; "" gives (""); an empty separator gives one string per char.
;;  - (string-join list [sep]): sep defaults to " ".
;;  - (dotimes (i n) body ...).
;; Not shimmed (Biwa-only): format, let1, inc!, dec!, map-with-index, intersperse,
;; string-concat, vector-push!, hashtable-* (Gambit has tables), define-macro quirks.

(define (zinc-match-at? str i sep m)
  (let loop ((k 0))
    (or (= k m)
        (and (char=? (string-ref str (+ i k)) (string-ref sep k))
             (loop (+ k 1))))))

(define (string-split str sep)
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

(define (string-join strs . rest)
  (let ((sep (if (pair? rest) (car rest) " ")))
    (call-with-output-string ""
      (lambda (port)
        (if (pair? strs)
            (begin
              (display (car strs) port)
              (for-each (lambda (s) (display sep port) (display s port)) (cdr strs))))))))

;; Biwa's print: display every argument, then a newline.
(define (print . args)
  (for-each display args)
  (newline))

;; Macros need the interpreter, which is not ready while this module initialises, so dotimes
;; is installed by the first entry point call.
(define zinc-shims-installed #f)

(define (zinc-install-shims!)
  (if (not zinc-shims-installed)
      (begin
        (set! zinc-shims-installed #t)
        (eval '(define-macro (dotimes spec . body)
                 (let ((i (car spec)) (limit (gensym)))
                   `(let ((,limit ,(cadr spec)))
                      (do ((,i 0 (+ ,i 1))) ((>= ,i ,limit)) ,@body))))))))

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

(define (zinc-exception-message e)
  (if (zinc-capability-error? e)
      (zinc-capability-error-message e)
      (zinc-trim-newlines
       (call-with-output-string ""
         (lambda (port) (display-exception e port))))))

(define (zinc-fail! e line)
  (zinc-set-error! (if (zinc-capability-error? e) "capability-denied" "scheme-error")
                   (zinc-exception-message e)
                   line))

;; ---- Reading ------------------------------------------------------------------------------
(define (zinc-skip-blanks! port)
  (let loop ()
    (let ((c (peek-char port)))
      (cond ((eof-object? c) #f)
            ((char-whitespace? c) (read-char port) (loop))
            ((char=? c #\;) (read-line port) (loop))
            (else #f)))))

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
                      (lambda () (list 'form (read port)))
                      (lambda (e) (list 'err (zinc-exception-message e))))))
              (if (eq? (car r) 'err)
                  (cons 'syntax (cons line (cadr r)))
                  (loop (cons (cons line (cadr r)) acc)))))))))

;; ---- Output capture -------------------------------------------------------------------------
;; A string port per run. get-output-string returns what was written since the last call and
;; empties the port, so draining it often keeps memory bounded even for runaway output.
(define zinc-out-port (open-output-string))
(define zinc-out-chunks '())
(define zinc-out-count 0)
(define zinc-out-limit 0)
(define zinc-out-truncated #f)

(define (zinc-begin-output! limit)
  (set! zinc-out-port (open-output-string))
  (set! zinc-out-chunks '())
  (set! zinc-out-count 0)
  (set! zinc-out-limit limit)
  (set! zinc-out-truncated #f))

(define (zinc-drain-output!)
  (let* ((s (get-output-string zinc-out-port))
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
  (let* ((t (make-thread
             (lambda ()
               (parameterize ((current-output-port zinc-out-port)
                              (current-error-port zinc-out-port)
                              (current-input-port (open-input-string "")))
                 (zinc-guard thunk (lambda (e) (zinc-fail! e 0)))))
             'zinc-eval))
         (deadline (+ (real-time) (/ timeout-ms 1000.))))
    (thread-start! t)
    (let loop ()
      (let* ((left (- deadline (real-time)))
             (r (zinc-guard
                 (lambda () (thread-join! t (max 0. (min .02 left)) 'zinc-pending))
                 (lambda (e) 'zinc-failed))))
        (zinc-drain-output!)
        (cond ((not (eq? r 'zinc-pending)) 'done)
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

(define (zinc-define-global! name value)
  (eval (list 'define name (list 'quote value))))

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
  (zinc-define-global! 'define-command
    (lambda (name proc)
      (if (not (string? name)) (error "define-command: expected a string" name))
      (if (not (procedure? proc)) (error "define-command: expected a procedure" proc))
      (if (table-ref zinc-commands name #f)
          (error "define-command: command already defined" name))
      (table-set! zinc-commands name proc)))
  (zinc-define-global! 'command-name (lambda () zinc-input-command))
  (zinc-define-global! 'selection
    (lambda ()
      (if (not zinc-cap-read)
          (raise (make-zinc-capability-error
                  "selection: command lacks the selection.read capability")))
      zinc-input-selection))
  (zinc-define-global! 'message
    (lambda (text)
      (if (not (string? text)) (error "message: expected a string" text))
      (make-zinc-result "message" text)))
  (zinc-define-global! 'replace-selection
    (lambda (text)
      (if (not (string? text)) (error "replace-selection: expected a string" text))
      (if (not zinc-cap-replace)
          (raise (make-zinc-capability-error
                  "replace-selection: command lacks the selection.replace capability")))
      (make-zinc-result "replaceSelection" text))))

;; Evaluates every form, finds the command, runs it and checks its result. Sets zinc-fields.
(define (zinc-command-thunk source entry command)
  (lambda ()
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-set-error! "syntax-error" (cddr parsed) (cadr parsed))
          (let loop ((forms (cdr parsed)))
            (if (pair? forms)
                (let ((failed (zinc-guard (lambda () (eval (cdar forms)) #f)
                                          (lambda (e) (list e)))))
                  (if failed
                      (zinc-fail! (car failed) (caar forms))
                      (loop (cdr forms))))
                (let ((proc (table-ref zinc-commands command #f)))
                  (if (not proc)
                      (zinc-set-error!
                       "unknown-command"
                       (string-append entry " defines no command "
                                      (call-with-output-string "" (lambda (p) (write command p))))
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
                                 (call-with-output-string "" (lambda (p) (write (cadr r) p)))
                                 " instead of (message ...) or (replace-selection ...)")
                                0))))))))))))

(c-define (zinc-gambit-run-command source entry command read? replace? selection
                                   log-limit timeout-ms)
  (UTF-8-string UTF-8-string UTF-8-string int int UTF-8-string int int) int
  "zinc_gambit_run_command" ""
  (zinc-install-shims!)
  (zinc-reset-fields!)
  (zinc-begin-output! log-limit)
  (set! zinc-cap-read (not (= read? 0)))
  (set! zinc-cap-replace (not (= replace? 0)))
  (set! zinc-input-command command)
  (set! zinc-input-selection selection)
  (zinc-install-library!)
  (zinc-finish!
   (zinc-run-with-deadline! (zinc-command-thunk source entry command) timeout-ms)))

;; ---- REPL ---------------------------------------------------------------------------------------
(define zinc-repl-value-limit 0)

(define (zinc-void? v) (eq? v (void)))

(define (zinc-repl-thunk source)
  (lambda ()
    (let ((parsed (zinc-read-forms source)))
      (if (eq? (car parsed) 'syntax)
          (zinc-set-error! "syntax-error" (cddr parsed) (cadr parsed))
          (let loop ((forms (cdr parsed)) (value (void)))
            (if (pair? forms)
                (let ((r (zinc-guard (lambda () (list 'ok (eval (cdar forms))))
                                     (lambda (e) (list 'err e)))))
                  (if (eq? (car r) 'err)
                      (zinc-fail! (cadr r) (caar forms))
                      (loop (cdr forms) (cadr r))))
                (begin
                  (zinc-set-field! 0 "ok")
                  (if (not (zinc-void? value))
                      (let* ((written (call-with-output-string "" (lambda (p) (write value p))))
                             (n (string-length written)))
                        (zinc-set-field! 4 "value")
                        (if (> n zinc-repl-value-limit)
                            (begin (set! zinc-out-truncated #t)
                                   (zinc-set-field! 5 (substring written 0 zinc-repl-value-limit)))
                            (zinc-set-field! 5 written)))))))))))

(c-define (zinc-gambit-repl-init value-limit) (int) int "zinc_gambit_repl_init" ""
  (zinc-install-shims!)
  (set! zinc-repl-value-limit value-limit)
  (zinc-define-global! 'help
    (lambda args
      (display "Zinc Scheme REPL (Gambit, experimental). help is not implemented in this runtime.")
      (newline)))
  0)

(c-define (zinc-gambit-repl-eval source output-limit timeout-ms) (UTF-8-string int int) int
  "zinc_gambit_repl_eval" ""
  (zinc-reset-fields!)
  (zinc-begin-output! output-limit)
  (zinc-finish! (zinc-run-with-deadline! (zinc-repl-thunk source) timeout-ms)))

(c-define (zinc-gambit-field i) (int) UTF-8-string "zinc_gambit_field" ""
  (vector-ref zinc-fields i))
