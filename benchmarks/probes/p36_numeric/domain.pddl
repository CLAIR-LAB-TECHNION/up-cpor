; SPDX-License-Identifier: GPL-3.0-or-later
; Numeric fluents (fuel).
(define (domain t)
 (:requirements :strips :typing :numeric-fluents :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure))
 (:functions (fuel))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b) (>= (fuel) 1))
   :effect (and (not (at ?a)) (at ?b) (decrease (fuel) 1)))
 (:action look :parameters (?l - loc) :precondition (at ?l) :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
