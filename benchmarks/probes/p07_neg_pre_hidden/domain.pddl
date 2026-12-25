; SPDX-License-Identifier: GPL-3.0-or-later
; Negative precondition on hidden (sensed) fluent.
(define (domain t)
 (:requirements :strips :typing :negative-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (blocked ?l - loc) (has-treasure) (treasure-at ?l - loc))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b) (not (blocked ?b)))
   :effect (and (not (at ?a)) (at ?b)))
 (:action peek :parameters (?a - loc ?b - loc) :precondition (and (at ?a) (adj ?a ?b)) :observe (blocked ?b))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
