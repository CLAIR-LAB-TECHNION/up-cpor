; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem bomb-in-toilet-32)
  (:domain bomb-in-toilet)
  (:objects
    p1 p2 p3 p4 p5 p6 p7 p8 p9 p10 p11 p12 p13 p14 p15 p16
    p17 p18 p19 p20 p21 p22 p23 p24 p25 p26 p27 p28 p29 p30 p31 p32 - package)
  (:init
    (oneof
      (bomb-in p1) (bomb-in p2) (bomb-in p3) (bomb-in p4)
      (bomb-in p5) (bomb-in p6) (bomb-in p7) (bomb-in p8)
      (bomb-in p9) (bomb-in p10) (bomb-in p11) (bomb-in p12)
      (bomb-in p13) (bomb-in p14) (bomb-in p15) (bomb-in p16)
      (bomb-in p17) (bomb-in p18) (bomb-in p19) (bomb-in p20)
      (bomb-in p21) (bomb-in p22) (bomb-in p23) (bomb-in p24)
      (bomb-in p25) (bomb-in p26) (bomb-in p27) (bomb-in p28)
      (bomb-in p29) (bomb-in p30) (bomb-in p31) (bomb-in p32)))
  (:goal (defused)))
