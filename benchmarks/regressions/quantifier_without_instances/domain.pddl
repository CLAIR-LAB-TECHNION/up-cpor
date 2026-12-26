; SPDX-License-Identifier: GPL-3.0-or-later
; There are no pits, so the initial constraint says nothing about (safe), which is known to be true.
(define (domain quantifier-without-instances)
  (:requirements :typing :universal-preconditions :contingent)
  (:types pit)
  (:predicates (safe) (covered ?p - pit) (done))

  (:action walk
    :parameters ()
    :precondition (safe)
    :effect (done)))
