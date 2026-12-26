; SPDX-License-Identifier: GPL-3.0-or-later
; An open box closes when it is stacked on a closed one. With a single box, the condition of this effect is a
; contradiction, so `stack` does not close it.
(define (domain contradictory-effect)
  (:requirements :typing :negative-preconditions :conditional-effects :universal-preconditions :contingent)
  (:types box)
  (:predicates (open ?b - box) (tidy) (done))

  (:action look
    :parameters (?b - box)
    :observe (open ?b))
  (:action close
    :parameters (?b - box)
    :precondition (open ?b)
    :effect (not (open ?b)))
  (:action stack
    :parameters ()
    :effect (and (tidy) (forall (?a ?b - box) (when (and (open ?a) (not (open ?b))) (not (open ?a))))))
  (:action finish
    :parameters (?b - box)
    :precondition (and (tidy) (not (open ?b)))
    :effect (done)))
