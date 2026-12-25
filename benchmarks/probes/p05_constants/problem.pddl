; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem p)
 (:domain t)
 (:objects l2 l3 - loc)
 (:init (at home) (adj home l2) (adj l2 home) (adj home l3) (adj l3 home) (oneof (treasure-at l2) (treasure-at l3)))
 (:goal (and (has-treasure) (at home)))
)
