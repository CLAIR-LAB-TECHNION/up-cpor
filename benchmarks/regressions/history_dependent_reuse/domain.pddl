; SPDX-License-Identifier: GPL-3.0-or-later
(define (domain hz)
 (:requirements :strips :conditional-effects :negative-preconditions :disjunctive-preconditions :contingent)
 (:predicates (z) (x) (y) (p) (q) (g))
 (:action sense-z :parameters () :precondition (and) :observe (z))
 ; z false: A makes p true in EVERY world (two complementary conditional effects)
 (:action A :parameters () :precondition (not z)
   :effect (and (when (or x y) (p)) (when (and (not x) (not y)) (p))))
 ; z true: B makes p true only if x or y; it also resets z, so the flat belief equals A's
 (:action B :parameters () :precondition (z)
   :effect (and (not (z)) (when (or x y) (p))))
 (:action F :parameters () :precondition (p) :effect (g))
 ; a safe but longer way to p, usable only after B
 (:action P1 :parameters () :precondition (not z) :effect (q))
 (:action P2 :parameters () :precondition (q) :effect (p))
)
