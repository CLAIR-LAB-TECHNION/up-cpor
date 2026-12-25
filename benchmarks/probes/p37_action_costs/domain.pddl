; SPDX-License-Identifier: GPL-3.0-or-later
; Action costs (total-cost + metric).
(define (domain t)
 (:requirements :strips :typing :action-costs :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure))
 (:functions (total-cost) - number)

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b) (increase (total-cost) 1)))
 (:action look :parameters (?l - loc) :precondition (at ?l) :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
