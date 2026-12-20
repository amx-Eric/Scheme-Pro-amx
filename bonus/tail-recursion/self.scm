(define hits 0)
(define (loop n)
  (if (= n 0)
      'done
      (begin (set! hits (+ hits 1)) (loop (- n 1)))))
(loop 1000000)
hits
