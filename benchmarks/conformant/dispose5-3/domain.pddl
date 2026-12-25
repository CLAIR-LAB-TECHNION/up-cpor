; SPDX-License-Identifier: GPL-3.0-or-later
; Objects lie at unknown places in a grid. The agent, who does not see them, must bring them to the bin.
(define (domain dispose)
  (:requirements :strips :typing :conditional-effects :contingent)
  (:types cell item)
  (:predicates
    (adjacent ?a ?b - cell) (bin-at ?c - cell) (at ?c - cell)
    (item-at ?i - item ?c - cell) (holding ?i - item) (disposed ?i - item))

  (:action move
    :parameters (?a ?b - cell)
    :precondition (and (at ?a) (adjacent ?a ?b))
    :effect (and (not (at ?a)) (at ?b)))

  (:action pick-up
    :parameters (?i - item ?c - cell)
    :precondition (at ?c)
    :effect (when (item-at ?i ?c) (and (not (item-at ?i ?c)) (holding ?i))))

  (:action drop-in-bin
    :parameters (?i - item ?c - cell)
    :precondition (and (at ?c) (bin-at ?c))
    :effect (when (holding ?i) (and (not (holding ?i)) (disposed ?i)))))
