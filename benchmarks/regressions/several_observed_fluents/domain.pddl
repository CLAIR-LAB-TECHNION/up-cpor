; SPDX-License-Identifier: GPL-3.0-or-later
; One sensing action observes two fluents.
(define (domain several-observed-fluents)
  (:requirements :strips :contingent)
  (:predicates (p) (q) (done))

  (:action look
    :parameters ()
    :observe (and (p) (q)))
  (:action with-p
    :parameters ()
    :precondition (p)
    :effect (done))
  (:action with-q
    :parameters ()
    :precondition (q)
    :effect (done)))
