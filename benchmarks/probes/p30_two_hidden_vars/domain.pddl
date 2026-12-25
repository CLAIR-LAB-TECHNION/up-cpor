; SPDX-License-Identifier: GPL-3.0-or-later
; Two independent oneof groups (nested branching).
(define (domain t)
 (:requirements :strips :typing :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (key-at ?l - loc) (has-key))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action feel :parameters (?l - loc) :precondition (at ?l) :observe (key-at ?l))
 (:action take-key :parameters (?l - loc) :precondition (and (at ?l) (key-at ?l)) :effect (has-key))
 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l) (has-key))
   :effect (has-treasure))
)
