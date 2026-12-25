; 6 rocks, each independently good or bad; exactly one of the first three and
; exactly one of the last three is good. Sample both good ones.
(define (problem rocks-6)
  (:domain rocks)
  (:objects s0 s1 s2 s3 s4 s5 s6 - spot r1 r2 r3 r4 r5 r6 - rock)
  (:init (at s0)
         (step s0 s1) (step s1 s0) (step s1 s2) (step s2 s1) (step s2 s3) (step s3 s2)
         (step s3 s4) (step s4 s3) (step s4 s5) (step s5 s4) (step s5 s6) (step s6 s5)
         (lies r1 s1) (lies r2 s2) (lies r3 s3) (lies r4 s4) (lies r5 s5) (lies r6 s6)
         (unknown (good r1)) (unknown (good r2)) (unknown (good r3))
         (unknown (good r4)) (unknown (good r5)) (unknown (good r6))
         (oneof (good r1) (good r2) (good r3))
         (oneof (good r4) (good r5) (good r6)))
  (:goal (and (or (sampled r1) (sampled r2) (sampled r3)) (or (sampled r4) (sampled r5) (sampled r6)))))
