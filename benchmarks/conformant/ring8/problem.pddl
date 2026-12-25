; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem ring-8)
  (:domain ring)
  (:objects r1 r2 r3 r4 r5 r6 r7 r8 - room)
  (:init
    (next r1 r2) (next r2 r3) (next r3 r4) (next r4 r5)
    (next r5 r6) (next r6 r7) (next r7 r8) (next r8 r1)
    (oneof
      (at r1) (at r2) (at r3) (at r4) (at r5) (at r6) (at r7) (at r8))
    (unknown (closed r1)) (unknown (closed r2)) (unknown (closed r3)) (unknown (closed r4))
    (unknown (closed r5)) (unknown (closed r6)) (unknown (closed r7)) (unknown (closed r8)))
  (:goal
    (and
      (locked r1) (locked r2) (locked r3) (locked r4)
      (locked r5) (locked r6) (locked r7) (locked r8))))
