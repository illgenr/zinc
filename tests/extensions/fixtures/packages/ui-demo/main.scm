;; UI demo: every command returns data; Zinc draws it.
;;  stats  fills the "stats" panel and the "words" status item from the selection.
;;  shout  asks for a suffix in a dialog, then replaces the selection when it is submitted.
;;  reset  clears the panel and the status item (run by the panel's button).

(define (non-empty? s) (> (string-length s) 0))

(define (count-words text)
  (length (filter non-empty? (string-split text " "))))

(define (count-lines text)
  (length (string-split text "\n")))

(define-command "stats"
  (lambda ()
    (let* ((text (selection))
           (words (count-words text)))
      (effects
       (update-panel 'stats
         (ui-heading "Selection")
         (ui-table '("Metric" "Value")
                   (list (list "Words" (number->string words))
                         (list "Lines" (number->string (count-lines text)))
                         (list "Characters" (number->string (string-length text)))))
         (ui-button "Reset" 'reset))
       (set-status 'words (string-append "Words: " (number->string words)))))))

(define-command "shout"
  (lambda ()
    (if (dialog-button)
        (replace-selection
         (string-append (if (dialog-value 'upper) (string-upcase (selection)) (selection))
                        (dialog-value 'suffix)))
        (show-dialog "Shout"
          (ui-text "Add a suffix to the selected text.")
          (ui-input 'suffix "Suffix" "!")
          (ui-checkbox 'upper "Uppercase" #t)
          (ui-submit "Shout" 'go)))))

(define-command "reset"
  (lambda ()
    (effects
     (update-panel 'stats (ui-text "No data yet."))
     (set-status 'words "Words: -"))))
