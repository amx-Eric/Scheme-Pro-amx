(define-syntax my-if
  (syntax-rules ()
    ((my-if test a b) (if test a b))))
(define-syntax my-or
  (syntax-rules ()
    ((my-or) #f)
    ((my-or e) e)
    ((my-or e1 e2 ...)
     (let ((t e1)) (if t t (my-or e2 ...))))))
(define (loop n)
  (my-if (= n 0) 'done (begin (my-or #f (loop (- n 1))))))
(loop 1000000)
