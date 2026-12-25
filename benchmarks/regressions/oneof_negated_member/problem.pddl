; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem oneof-negated-member)
  (:domain oneof-negated-member)
  (:init (oneof (not (p)) (q)))
  (:goal (done)))
