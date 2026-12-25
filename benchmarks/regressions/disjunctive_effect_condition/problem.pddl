; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem disjunctive-effect-condition)
  (:domain disjunctive-effect-condition)
  (:init (oneof (p) (q)))
  (:goal (done)))
