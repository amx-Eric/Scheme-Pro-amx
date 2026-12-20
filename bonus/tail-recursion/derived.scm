(define (count n)
  (cond ((= n 0) 'done)
        (else (or #f (begin (count (- n 1)))))))
(count 1000000)
