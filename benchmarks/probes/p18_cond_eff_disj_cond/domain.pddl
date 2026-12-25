; SPDX-License-Identifier: GPL-3.0-or-later
; Conditional effect with disjunctive condition.
(define (domain t)
 (:requirements :strips :typing :conditional-effects :disjunctive-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (gold-at ?l - loc) (has-loot))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (at ?l)
   :effect (when (or (treasure-at ?l) (gold-at ?l)) (has-loot)))
)
