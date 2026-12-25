; Sensing action WITH an effect: scanning drains the battery.
(define (domain scan)
  (:requirements :strips :typing :negative-preconditions :contingent)
  (:types loc)
  (:constants l1 l2 l3 l4 - loc)
  (:predicates (adj ?a ?b - loc) (at ?l - loc) (gold ?l - loc) (charged) (have))
  (:action move
    :parameters (?a ?b - loc)
    :precondition (and (adj ?a ?b) (at ?a))
    :effect (and (not (at ?a)) (at ?b)))
  (:action scan
    :parameters (?l - loc)
    :precondition (and (at ?l) (charged))
    :effect (not (charged))
    :observe (gold ?l))
  (:action recharge
    :parameters ()
    :precondition (and (at l1) (not (charged)))
    :effect (charged))
  (:action grab
    :parameters (?l - loc)
    :precondition (and (at ?l) (gold ?l))
    :effect (have)))
