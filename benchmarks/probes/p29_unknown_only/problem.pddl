; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem p)
 (:domain t)
 (:objects l1 l2 l3 l4 - loc)
 (:init (at l1) (adj l1 l2) (adj l2 l1) (adj l1 l3) (adj l3 l1) (adj l2 l4) (adj l3 l4) (passable l1) (passable l3) (passable l4) (treasure-at l4) (unknown (passable l2)))
 (:goal (has-treasure))
)
