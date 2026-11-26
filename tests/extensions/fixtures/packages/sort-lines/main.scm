;; Sort selected lines: replaces the selection with its lines in ascending order.
;; A trailing newline in the selection stays at the end.

(define (ends-with-newline? s)
  (and (> (string-length s) 0)
       (char=? (string-ref s (- (string-length s) 1)) #\newline)))

(define (sort-lines text)
  (let* ((trailing (ends-with-newline? text))
         (body (if trailing (substring text 0 (- (string-length text) 1)) text))
         (sorted (list-sort string<? (string-split body "\n"))))
    (string-append (string-join sorted "\n") (if trailing "\n" ""))))

(define-command "sort"
  (lambda ()
    (replace-selection (sort-lines (selection)))))
