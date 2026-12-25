; SPDX-License-Identifier: GPL-3.0-or-later
; The oneof makes (left) unknown although it also has an explicit value.
(define (domain oneof-member-with-value)
  (:requirements :strips :contingent)
  (:predicates (left) (right) (done))

  (:action look
    :parameters ()
    :observe (left))
  (:action take-left
    :parameters ()
    :precondition (left)
    :effect (done))
  (:action take-right
    :parameters ()
    :precondition (right)
    :effect (done)))
