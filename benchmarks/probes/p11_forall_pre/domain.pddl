; SPDX-License-Identifier: GPL-3.0-or-later
; Universal precondition (forall).
(define (domain t)
 (:requirements :strips :typing :negative-preconditions :universal-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (alarm ?x - loc))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action disarm :parameters (?x - loc) :precondition (at ?x) :effect (not (alarm ?x)))
 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l) (forall (?x - loc) (not (alarm ?x))))
   :effect (has-treasure))
)
