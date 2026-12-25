; Independent unknown facts (no oneof), an or-constraint, and conditional effects on negated conditions.
(define (domain lights)
  (:requirements :strips :typing :negative-preconditions :conditional-effects :contingent)
  (:types light)
  (:predicates (on ?l - light))
  (:action look
    :parameters (?l - light)
    :observe (on ?l))
  (:action toggle
    :parameters (?l - light)
    :effect (and (when (on ?l) (not (on ?l))) (when (not (on ?l)) (on ?l)))))
