; SPDX-License-Identifier: GPL-3.0-or-later
; Unconstrained (unknown ...) atoms.
(define (domain t)
 (:requirements :strips :typing :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (passable ?l - loc) (treasure-at ?l - loc) (has-treasure))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b) (passable ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action peek :parameters (?a - loc ?b - loc) :precondition (and (at ?a) (adj ?a ?b)) :observe (passable ?b))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
