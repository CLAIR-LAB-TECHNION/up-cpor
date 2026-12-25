; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem ring-3)
  (:domain ring)
  (:objects r1 r2 r3 - room)
  (:init
    (next r1 r2) (next r2 r3) (next r3 r1)
    (oneof (at r1) (at r2) (at r3))
    (unknown (closed r1)) (unknown (closed r2)) (unknown (closed r3)))
  (:goal (and (locked r1) (locked r2) (locked r3))))
