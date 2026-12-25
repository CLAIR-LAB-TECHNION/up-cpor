; SPDX-License-Identifier: GPL-3.0-or-later
; One of the packages holds a bomb. Dunking it defuses the bomb but clogs the toilet.
(define (domain bomb-in-toilet)
  (:requirements :strips :typing :negative-preconditions :conditional-effects :contingent)
  (:types package)
  (:predicates (bomb-in ?p - package) (clogged) (defused))

  (:action dunk
    :parameters (?p - package)
    :precondition (not (clogged))
    :effect (and (clogged) (when (bomb-in ?p) (defused))))

  (:action flush
    :parameters ()
    :effect (not (clogged))))
