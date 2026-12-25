; MEDPKS-style: the patient has exactly one illness. Staining reveals it indirectly
; (conditional effect), inspecting observes the stain. Medicating with the wrong drug kills (dead end).
(define (domain medpks)
  (:requirements :strips :typing :negative-preconditions :conditional-effects :contingent)
  (:types illness)
  (:constants i1 i2 i3 - illness)
  (:predicates (ill ?i - illness) (stained ?i - illness) (cured) (dead))
  (:action stain
    :parameters ()
    :effect (and (when (ill i1) (stained i1)) (when (ill i2) (stained i2)) (when (ill i3) (stained i3))))
  (:action inspect
    :parameters (?i - illness)
    :observe (stained ?i))
  (:action medicate
    :parameters (?i - illness)
    :precondition (not (dead))
    :effect (and (when (ill ?i) (cured)) (when (not (ill ?i)) (dead)))))
