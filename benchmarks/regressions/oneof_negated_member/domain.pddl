; SPDX-License-Identifier: GPL-3.0-or-later
; Exactly one of "not p" and "q" holds, so observing (p) tells the value of (q).
(define (domain oneof-negated-member)
  (:requirements :strips :negative-preconditions :contingent)
  (:predicates (p) (q) (done))

  (:action look
    :parameters ()
    :observe (p))
  (:action with-q
    :parameters ()
    :precondition (q)
    :effect (done))
  (:action without-q
    :parameters ()
    :precondition (not (q))
    :effect (done)))
