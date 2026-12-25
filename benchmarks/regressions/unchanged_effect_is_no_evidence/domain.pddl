; SPDX-License-Identifier: GPL-3.0-or-later
(define (domain prov)
 (:requirements :strips :conditional-effects :negative-preconditions :contingent)
 (:predicates (c) (e) (g))
 ; e is already true; "when c then e" changes nothing, so observing e afterwards says nothing about c
 (:action a :parameters () :precondition (and) :effect (when (c) (e)))
 (:action sense-e :parameters () :precondition (and) :observe (e))
 (:action finish :parameters () :precondition (c) :effect (g))
 (:action finish2 :parameters () :precondition (not (c)) :effect (g))
)
