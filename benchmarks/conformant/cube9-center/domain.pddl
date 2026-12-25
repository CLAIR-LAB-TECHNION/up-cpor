; SPDX-License-Identifier: GPL-3.0-or-later
; An agent at an unknown position in a cube. A step against a wall leaves it where it is.
(define (domain cube)
  (:requirements :strips :typing :conditional-effects :contingent)
  (:types axis coordinate)
  (:predicates (next ?i ?j - coordinate) (at ?a - axis ?i - coordinate))

  (:action up
    :parameters (?a - axis)
    :effect (forall (?i ?j - coordinate)
      (when (and (at ?a ?i) (next ?i ?j)) (and (not (at ?a ?i)) (at ?a ?j)))))

  (:action down
    :parameters (?a - axis)
    :effect (forall (?i ?j - coordinate)
      (when (and (at ?a ?j) (next ?i ?j)) (and (not (at ?a ?j)) (at ?a ?i))))))
