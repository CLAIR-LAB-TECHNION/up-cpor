; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem several-observed-fluents)
  (:domain several-observed-fluents)
  (:init (oneof (p) (q)))
  (:goal (done)))
