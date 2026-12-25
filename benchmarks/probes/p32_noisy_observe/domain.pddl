; SPDX-License-Identifier: GPL-3.0-or-later
; Probabilistic observation syntax (probabilistic 0.8 ...).
(define (domain t)
 (:requirements :strips :typing :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc) :precondition (at ?l) :observe (probabilistic 0.8 (treasure-at ?l)))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
