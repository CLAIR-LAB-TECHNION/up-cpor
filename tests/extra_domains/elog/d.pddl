; ELOG-style logistics with sensing: each package is in one of several cities; a truck
; must drive there, look, load, and deliver to the depot.
(define (domain elog)
  (:requirements :strips :typing :contingent)
  (:types city package)
  (:predicates (truck-at ?c - city) (pkg-at ?p - package ?c - city) (in-truck ?p - package) (road ?a ?b - city))
  (:action drive
    :parameters (?a ?b - city)
    :precondition (and (truck-at ?a) (road ?a ?b))
    :effect (and (not (truck-at ?a)) (truck-at ?b)))
  (:action look
    :parameters (?p - package ?c - city)
    :precondition (truck-at ?c)
    :observe (pkg-at ?p ?c))
  (:action load
    :parameters (?p - package ?c - city)
    :precondition (and (truck-at ?c) (pkg-at ?p ?c))
    :effect (and (in-truck ?p) (not (pkg-at ?p ?c))))
  (:action unload
    :parameters (?p - package ?c - city)
    :precondition (and (truck-at ?c) (in-truck ?p))
    :effect (and (not (in-truck ?p)) (pkg-at ?p ?c))))
