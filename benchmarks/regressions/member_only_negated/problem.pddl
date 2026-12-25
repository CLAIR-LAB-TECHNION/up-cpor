; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem member-only-negated)
  (:domain member-only-negated)
  (:init (or (not (p)) (not (q))))
  (:goal (done)))
