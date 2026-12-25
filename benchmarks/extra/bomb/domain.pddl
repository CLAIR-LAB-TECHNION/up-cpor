; Bomb in the toilet with sensing: conditional effects, negative preconditions and negative goals.
(define (domain bomb)
  (:requirements :strips :typing :negative-preconditions :conditional-effects :contingent)
  (:types package toilet)
  (:predicates (armed ?p - package) (clogged ?t - toilet))
  (:action sense
    :parameters (?p - package)
    :observe (armed ?p))
  (:action dunk
    :parameters (?p - package ?t - toilet)
    :precondition (not (clogged ?t))
    :effect (and (clogged ?t) (when (armed ?p) (not (armed ?p)))))
  (:action flush
    :parameters (?t - toilet)
    :effect (not (clogged ?t))))
