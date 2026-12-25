; SPDX-License-Identifier: GPL-3.0-or-later
; The only way to the goal is a conditional effect whose condition is a disjunction of unknown facts.
(define (domain disjunctive-effect-condition)
  (:requirements :strips :disjunctive-preconditions :conditional-effects :contingent)
  (:predicates (p) (q) (done))

  (:action finish
    :parameters ()
    :effect (when (or (p) (q)) (done))))
