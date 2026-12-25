; SPDX-License-Identifier: GPL-3.0-or-later
; A safe has one right combination, which nobody knows. Try them all.
(define (domain safe)
  (:requirements :strips :typing :conditional-effects :contingent)
  (:types combination)
  (:predicates (right ?c - combination) (open))

  (:action try
    :parameters (?c - combination)
    :effect (when (right ?c) (open))))
