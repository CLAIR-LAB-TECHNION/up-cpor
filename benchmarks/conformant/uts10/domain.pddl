; SPDX-License-Identifier: GPL-3.0-or-later
; Universal traversal sequence: visit every node of a known graph from an unknown start node.
(define (domain uts)
  (:requirements :strips :typing :conditional-effects :contingent)
  (:types node)
  (:predicates (edge ?a ?b - node) (at ?n - node) (visited ?n - node) (started))

  (:action start
    :parameters ()
    :effect (and (started) (forall (?n - node) (when (at ?n) (visited ?n)))))

  (:action travel
    :parameters (?a ?b - node)
    :precondition (and (started) (edge ?a ?b))
    :effect (when (at ?a) (and (not (at ?a)) (at ?b) (visited ?b)))))
