; SPDX-License-Identifier: GPL-3.0-or-later
(define (domain bomb)
 (:requirements :strips :typing :contingent)
 (:types pkg)
 (:predicates (bomb-in ?p - pkg) (disarmed) (light-on))
 (:action dunk :parameters (?p - pkg)
   :precondition (bomb-in ?p)
   :effect (disarmed))
)
