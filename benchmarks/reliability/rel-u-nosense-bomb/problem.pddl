; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem bomb3)
 (:domain bomb)
 (:objects p1 p2 p3 - pkg)
 (:init (oneof (bomb-in p1) (bomb-in p2) (bomb-in p3)) (unknown (light-on)))
 (:goal (disarmed))
)
