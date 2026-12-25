; SPDX-License-Identifier: GPL-3.0-or-later
; mix writes (p) and (q) both ways. An add wins over a delete, so afterwards (p) has the unknown value of (c), and (q) holds.
(define (domain add-beats-delete)
  (:requirements :strips :negative-preconditions :conditional-effects :contingent)
  (:predicates (c) (p) (q) (mixed) (done))

  (:action mix
    :parameters ()
    :effect (and (mixed) (when (c) (p)) (not (p)) (q) (when (c) (not (q)))))
  (:action look
    :parameters ()
    :observe (p))
  (:action with-p
    :parameters ()
    :precondition (and (mixed) (p))
    :effect (done))
  (:action without-p
    :parameters ()
    :precondition (and (mixed) (not (p)))
    :effect (done)))
