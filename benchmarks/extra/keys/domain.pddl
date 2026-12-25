; Two-level uncertainty: which box holds the key, then which door the key opens.
; Sensing needs a prefix (walk, then look); typed hierarchy; a disjunctive goal.
(define (domain keys)
  (:requirements :strips :typing :disjunctive-preconditions :contingent)
  (:types place - object box door - place)
  (:predicates (at ?p - place) (in ?b - box) (holding) (opens ?d - door) (open ?d - door) (link ?a ?b - place))
  (:action walk
    :parameters (?a ?b - place)
    :precondition (and (at ?a) (link ?a ?b))
    :effect (and (not (at ?a)) (at ?b)))
  (:action peek
    :parameters (?b - box)
    :precondition (at ?b)
    :observe (in ?b))
  (:action take
    :parameters (?b - box)
    :precondition (and (at ?b) (in ?b))
    :effect (and (holding) (not (in ?b))))
  (:action try-door
    :parameters (?d - door)
    :precondition (and (at ?d) (holding))
    :observe (opens ?d))
  (:action unlock
    :parameters (?d - door)
    :precondition (and (at ?d) (holding) (opens ?d))
    :effect (open ?d)))
