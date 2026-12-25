; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem dispose-3-1)
  (:domain dispose)
  (:objects
    c1-1 c1-2 c1-3
    c2-1 c2-2 c2-3
    c3-1 c3-2 c3-3 - cell
    o1 - item)
  (:init
    (at c1-1)
    (bin-at c3-3)
    (adjacent c1-1 c1-2) (adjacent c1-2 c1-1)
    (adjacent c1-1 c2-1) (adjacent c2-1 c1-1)
    (adjacent c1-2 c1-3) (adjacent c1-3 c1-2)
    (adjacent c1-2 c2-2) (adjacent c2-2 c1-2)
    (adjacent c1-3 c2-3) (adjacent c2-3 c1-3)
    (adjacent c2-1 c2-2) (adjacent c2-2 c2-1)
    (adjacent c2-1 c3-1) (adjacent c3-1 c2-1)
    (adjacent c2-2 c2-3) (adjacent c2-3 c2-2)
    (adjacent c2-2 c3-2) (adjacent c3-2 c2-2)
    (adjacent c2-3 c3-3) (adjacent c3-3 c2-3)
    (adjacent c3-1 c3-2) (adjacent c3-2 c3-1)
    (adjacent c3-2 c3-3) (adjacent c3-3 c3-2)
    (oneof
      (item-at o1 c1-1) (item-at o1 c1-2) (item-at o1 c1-3)
      (item-at o1 c2-1) (item-at o1 c2-2) (item-at o1 c2-3)
      (item-at o1 c3-1) (item-at o1 c3-2) (item-at o1 c3-3)))
  (:goal (disposed o1)))
