; SPDX-License-Identifier: GPL-3.0-or-later
; Reach the center, which takes a detour through a corner.
(define (problem cube-9-center)
  (:domain cube)
  (:objects x y z - axis n1 n2 n3 n4 n5 n6 n7 n8 n9 - coordinate)
  (:init
    (next n1 n2) (next n2 n3) (next n3 n4) (next n4 n5)
    (next n5 n6) (next n6 n7) (next n7 n8) (next n8 n9)
    (oneof (at x n1) (at x n2) (at x n3) (at x n4) (at x n5) (at x n6) (at x n7) (at x n8) (at x n9))
    (oneof (at y n1) (at y n2) (at y n3) (at y n4) (at y n5) (at y n6) (at y n7) (at y n8) (at y n9))
    (oneof (at z n1) (at z n2) (at z n3) (at z n4) (at z n5) (at z n6) (at z n7) (at z n8) (at z n9)))
  (:goal (and (at x n5) (at y n5) (at z n5))))
