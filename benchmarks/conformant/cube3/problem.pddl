; SPDX-License-Identifier: GPL-3.0-or-later
; Reach a corner.
(define (problem cube-3)
  (:domain cube)
  (:objects x y z - axis n1 n2 n3 - coordinate)
  (:init
    (next n1 n2) (next n2 n3)
    (oneof (at x n1) (at x n2) (at x n3))
    (oneof (at y n1) (at y n2) (at y n3))
    (oneof (at z n1) (at z n2) (at z n3)))
  (:goal (and (at x n1) (at y n1) (at z n1))))
