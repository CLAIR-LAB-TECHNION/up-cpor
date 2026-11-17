(define (domain rocks)
  (:requirements :strips :typing :contingent)
  (:types spot rock)
  (:predicates (at ?s - spot) (lies ?r - rock ?s - spot) (good ?r - rock) (sampled ?r - rock) (step ?a ?b - spot))
  (:action go
    :parameters (?a ?b - spot)
    :precondition (and (at ?a) (step ?a ?b))
    :effect (and (not (at ?a)) (at ?b)))
  (:action check
    :parameters (?r - rock ?s - spot)
    :precondition (and (at ?s) (lies ?r ?s))
    :observe (good ?r))
  (:action sample
    :parameters (?r - rock ?s - spot)
    :precondition (and (at ?s) (lies ?r ?s) (good ?r))
    :effect (sampled ?r)))
