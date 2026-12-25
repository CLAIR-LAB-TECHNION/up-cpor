; SPDX-License-Identifier: GPL-3.0-or-later
; Domain constants used in actions/goal.
(define (domain t)
 (:requirements :strips :typing :contingent)
 (:types loc)
 (:constants home - loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))

 (:action go-home :parameters (?a - loc)
   :precondition (and (at ?a) (adj ?a home) (has-treasure))
   :effect (and (not (at ?a)) (at home)))
)
