; SPDX-License-Identifier: GPL-3.0-or-later
; Conditional effect with negated condition.
(define (domain t)
 (:requirements :strips :typing :conditional-effects :negative-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (cleared ?l - loc))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))

 (:action sweep :parameters (?l - loc)
   :precondition (at ?l)
   :effect (when (not (treasure-at ?l)) (cleared ?l)))
)
