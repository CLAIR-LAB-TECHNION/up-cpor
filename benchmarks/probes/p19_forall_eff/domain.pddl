; SPDX-License-Identifier: GPL-3.0-or-later
; Universal effect (forall in effect).
(define (domain t)
 (:requirements :strips :typing :conditional-effects :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (lit ?l - loc))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b) (lit ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action light-all :parameters () :effect (forall (?l - loc) (lit ?l)))
 (:action look :parameters (?l - loc) :precondition (at ?l) :observe (treasure-at ?l))

 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l))
   :effect (has-treasure))
)
