; SPDX-License-Identifier: GPL-3.0-or-later
; (link a b_c) is false although (link a_b c) is true, so the plan a -> b_c -> g is wrong.
(define (problem p)
 (:domain t)
 (:objects a a_b b_c c x g - node)
 (:init (at a) (link a_b c) (link a x) (link x b_c) (link b_c g) (unknown (shiny g)))
 (:goal (at g))
)
