; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem medical4)
 (:domain medical)
 (:objects d1 d2 d3 d4 - dis)
 (:init (curable d1) (curable d2) (curable d3) (curable d4) (oneof (ill d1) (ill d2) (ill d3) (ill d4)))
 (:goal (healthy))
)
