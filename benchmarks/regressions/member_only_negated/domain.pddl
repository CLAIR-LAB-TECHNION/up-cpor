; SPDX-License-Identifier: GPL-3.0-or-later
; (p) and (q) are unknown although the initial constraint only mentions their negations.
(define (domain member-only-negated)
  (:requirements :strips :negative-preconditions :contingent)
  (:predicates (p) (q) (done))

  (:action look
    :parameters ()
    :observe (p))
  (:action without-p
    :parameters ()
    :precondition (not (p))
    :effect (done))
  (:action without-q
    :parameters ()
    :precondition (not (q))
    :effect (done)))
