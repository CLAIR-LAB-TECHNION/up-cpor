; SPDX-License-Identifier: GPL-3.0-or-later
; Conditional universal effect (forall + when on hidden).
(define (domain t)
 (:requirements :strips :typing :conditional-effects :contingent)
 (:types loc)
 (:predicates (at ?l - loc) (adj ?a - loc ?b - loc) (treasure-at ?l - loc) (has-treasure) (beacon ?l - loc))

 (:action move :parameters (?a - loc ?b - loc)
   :precondition (and (at ?a) (adj ?a ?b))
   :effect (and (not (at ?a)) (at ?b)))
 (:action look :parameters (?l - loc)
   :precondition (at ?l)
   :observe (treasure-at ?l))

 (:action scan :parameters ()
   :effect (forall (?l - loc) (when (treasure-at ?l) (beacon ?l))))
 (:action grab :parameters (?l - loc)
   :precondition (and (at ?l) (beacon ?l))
   :effect (has-treasure))
)
