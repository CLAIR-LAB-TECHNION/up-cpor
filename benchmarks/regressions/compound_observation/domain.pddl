; SPDX-License-Identifier: GPL-3.0-or-later
; The sensing action observes a disjunction.
(define (domain compound-observation)
  (:requirements :strips :negative-preconditions :disjunctive-preconditions :contingent)
  (:predicates (p) (q) (done))

  (:action look
    :parameters ()
    :observe (or (p) (q)))
  (:action with-either
    :parameters ()
    :precondition (or (p) (q))
    :effect (done))
  (:action with-neither
    :parameters ()
    :precondition (and (not (p)) (not (q)))
    :effect (done)))
