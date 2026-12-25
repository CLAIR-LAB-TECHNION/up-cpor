(define (domain medpks)
  (:requirements :strips :typing :negative-preconditions :conditional-effects :contingent)
  (:types illness)
  (:predicates (ill ?i - illness) (stained ?i - illness) (cured) (dead))
  (:action stain
    :parameters ()
    :effect (forall (?i - illness) (when (ill ?i) (stained ?i))))
  (:action inspect
    :parameters (?i - illness)
    :observe (stained ?i))
  (:action medicate
    :parameters (?i - illness)
    :precondition (not (dead))
    :effect (and (when (ill ?i) (cured)) (when (not (ill ?i)) (dead)))))
