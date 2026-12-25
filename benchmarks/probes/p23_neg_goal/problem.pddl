; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem p)
 (:domain t)
 (:objects l1 l2 l3 - loc)
 (:init (at l1) (adj l1 l2) (adj l2 l1) (adj l1 l3) (adj l3 l1) (oneof (treasure-at l2) (treasure-at l3)))
 (:goal (and (has-treasure) (not (at l2)) (not (at l3))))
)
