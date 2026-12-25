; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem oneof-member-with-value)
  (:domain oneof-member-with-value)
  (:init (left) (oneof (left) (right)))
  (:goal (done)))
