; SPDX-License-Identifier: GPL-3.0-or-later
; Object names that collide when joined with '_' (link a_b c vs link a b_c).
(define (domain t)
 (:requirements :strips :typing :contingent)
 (:types node)
 (:predicates (at ?n - node) (link ?x - node ?y - node) (shiny ?n - node))

 (:action move :parameters (?x - node ?y - node)
   :precondition (and (at ?x) (link ?x ?y))
   :effect (and (not (at ?x)) (at ?y)))
 (:action inspect :parameters (?n - node) :precondition (at ?n) :observe (shiny ?n))
)
