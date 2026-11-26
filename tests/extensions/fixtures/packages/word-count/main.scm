;; Count selected words: reports how many whitespace-separated words are selected.

(define (whitespace? c)
  (or (char=? c #\space) (char=? c #\tab) (char=? c #\newline) (char=? c #\return)))

(define (count-words text)
  (let loop ((chars (string->list text)) (in-word #f) (count 0))
    (cond ((null? chars) count)
          ((whitespace? (car chars)) (loop (cdr chars) #f count))
          (in-word (loop (cdr chars) #t count))
          (else (loop (cdr chars) #t (+ count 1))))))

(define-command "count"
  (lambda ()
    (let ((n (count-words (selection))))
      (message (string-append (number->string n) (if (= n 1) " word" " words"))))))
