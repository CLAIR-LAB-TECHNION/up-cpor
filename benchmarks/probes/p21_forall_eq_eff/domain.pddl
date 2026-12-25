; SPDX-License-Identifier: GPL-3.0-or-later
; forall/when with equality condition (ViPlan navigate pattern).
(define (domain t)
 (:requirements :strips :typing :conditional-effects :equality :negative-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (treasure-at ?l - loc) (has-treasure))

 (:action goto :parameters (?b - loc)
   :effect (and (at ?b) (forall (?x - loc) (when (not (= ?x ?b)) (not (at ?x))))))
 (:action look :parameters (?l - loc) :precondition (at ?l) :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
