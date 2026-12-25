; SPDX-License-Identifier: GPL-3.0-or-later
; Untyped objects/parameters.
(define (domain t)
 (:requirements :strips :contingent)
 (:predicates (at ?l) (adj ?a ?b) (treasure-at ?l) (has-treasure))

 (:action move :parameters (?a ?b) :precondition (and (at ?a) (adj ?a ?b)) :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l) :precondition (at ?l) :observe (treasure-at ?l))
 (:action grab :parameters (?l) :precondition (and (at ?l) (treasure-at ?l)) :effect (has-treasure))
)
