; SPDX-License-Identifier: GPL-3.0-or-later
; Equality: positive (= ?x ?y) in precondition.
(define (domain t)
 (:requirements :strips :typing :equality :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc ?m - loc)
   :precondition (and (at ?l) (= ?l ?m) (treasure-at ?m))
   :effect (has-treasure))
)
