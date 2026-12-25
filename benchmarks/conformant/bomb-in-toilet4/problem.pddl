; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem bomb-in-toilet-4)
  (:domain bomb-in-toilet)
  (:objects p1 p2 p3 p4 - package)
  (:init (oneof (bomb-in p1) (bomb-in p2) (bomb-in p3) (bomb-in p4)))
  (:goal (defused)))
