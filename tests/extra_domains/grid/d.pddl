; Localize-like with conditional effects on sensing outcomes: a robot on an unknown cell of a 1x5 corridor
; senses whether a wall is to its right; goal: reach the rightmost cell.
(define (domain grid)
  (:requirements :strips :typing :negative-preconditions :conditional-effects :contingent)
  (:types cell)
  (:constants c1 c2 c3 c4 c5 - cell)
  (:predicates (at ?c - cell) (wall-right))
  (:action go-right
    :parameters ()
    :effect (and
      (when (at c1) (and (not (at c1)) (at c2)))
      (when (at c2) (and (not (at c2)) (at c3)))
      (when (at c3) (and (not (at c3)) (at c4)))
      (when (at c4) (and (not (at c4)) (at c5)))))
  (:action check
    :parameters ()
    :effect (and (when (at c5) (wall-right)) (when (not (at c5)) (not (wall-right)))))
  (:action sense-wall
    :parameters ()
    :observe (wall-right)))
