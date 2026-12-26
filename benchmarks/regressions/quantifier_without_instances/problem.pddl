; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem quantifier-without-instances)
  (:domain quantifier-without-instances)
  (:init (safe) (or (forall (?p - pit) (and (safe) (covered ?p)))))
  (:goal (done)))
