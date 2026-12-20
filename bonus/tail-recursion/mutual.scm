(letrec ((even-loop (lambda (n) (if (= n 0) #t (odd-loop (- n 1)))))
         (odd-loop (lambda (n) (if (= n 0) #f (even-loop (- n 1))))))
  (list (even-loop 1000000) (odd-loop 1000000)))
