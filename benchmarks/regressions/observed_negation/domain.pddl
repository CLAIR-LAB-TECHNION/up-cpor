; SPDX-License-Identifier: GPL-3.0-or-later
; The sensing action observes a negated fluent.
(define (domain observed-negation)
  (:requirements :strips :negative-preconditions :contingent)
  (:predicates (p) (done))

  (:action look
    :parameters ()
    :observe (not (p)))
  (:action with-p
    :parameters ()
    :precondition (p)
    :effect (done))
  (:action without-p
    :parameters ()
    :precondition (not (p))
    :effect (done)))
