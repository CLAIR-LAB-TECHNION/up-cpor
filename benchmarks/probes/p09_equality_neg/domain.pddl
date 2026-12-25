; SPDX-License-Identifier: GPL-3.0-or-later
; Equality: (not (= ?a ?b)) instead of adjacency.
(define (domain t)
 (:requirements :strips :typing :equality :negative-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (treasure-at ?l - loc) (has-treasure))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (not (= ?a ?b)))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc) :precondition (at ?l) :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
