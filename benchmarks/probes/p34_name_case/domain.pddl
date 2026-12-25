; SPDX-License-Identifier: GPL-3.0-or-later
; Mixed-case / hyphen / underscore identifiers.
(define (domain Treasure-Hunt)
 (:requirements :strips :typing :contingent)
 (:types Loc)
 (:predicates (At ?l - Loc) (Adj ?a - Loc ?b - Loc) (Treasure_At ?l - Loc) (Has-Treasure))

 (:action Move-To :parameters (?a - Loc ?b - Loc)
   :precondition (and (At ?a) (Adj ?a ?b))
   :effect (and (not (At ?a)) (At ?b)))
 (:action Look_Here :parameters (?l - Loc) :precondition (At ?l) :observe (Treasure_At ?l))
 (:action Grab-It :parameters (?l - Loc) :precondition (and (At ?l) (Treasure_At ?l)) :effect (Has-Treasure))
)
