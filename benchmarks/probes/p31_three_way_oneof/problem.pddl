; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem p)
 (:domain t)
 (:objects l1 l2 l3 l4 l5 - loc)
 (:init (at l1) (adj l1 l2) (adj l2 l1) (adj l1 l3) (adj l3 l1) (adj l1 l4) (adj l4 l1) (adj l1 l5) (adj l5 l1) (oneof (treasure-at l2) (treasure-at l3) (treasure-at l4) (treasure-at l5)))
 (:goal (has-treasure))
)
