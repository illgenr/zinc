;; Glue between C++ and the Gambit interpreter (compiled with gsc, see cmake/ZincGambit.cmake).
;; zinc_gambit_eval_string reads every form of a UTF-8 Scheme source string, evaluates each
;; one with the interpreter (eval), and returns the printed value of the last one. Errors
;; are returned as "error: <message>" so C++ never sees a Scheme exception.

(define (zinc-glue-eval-source src)
  (define (display-to-string obj)
    (call-with-output-string "" (lambda (port) (write obj port))))
  (call-with-current-continuation
   (lambda (k)
     (with-exception-catcher
      (lambda (e)
        (k (string-append "error: "
                          (call-with-output-string ""
                            (lambda (port) (display-exception e port))))))
      (lambda ()
        (let ((port (open-input-string src)))
          (let loop ((last (void)))
            (let ((form (read port)))
              (if (eof-object? form)
                  (display-to-string last)
                  (loop (eval form)))))))))))

(c-define (zinc-gambit-eval-string src) (UTF-8-string) UTF-8-string
  "zinc_gambit_eval_string" ""
  (zinc-glue-eval-source src))
