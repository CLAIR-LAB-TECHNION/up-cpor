; SPDX-License-Identifier: GPL-3.0-or-later
; Nested quantifiers: forall containing exists.
(define (domain t)
 (:requirements :strips :typing :quantified-preconditions :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (checked ?l - loc) (lamp ?l - loc ?m - loc))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action check :parameters (?l - loc) :precondition (at ?l) :effect (checked ?l))
 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (treasure-at ?l)
                      (forall (?x - loc) (exists (?y - loc) (and (lamp ?x ?y) (checked ?y)))))
   :effect (has-treasure))
)
