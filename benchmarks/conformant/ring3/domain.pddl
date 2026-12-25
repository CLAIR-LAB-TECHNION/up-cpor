; SPDX-License-Identifier: GPL-3.0-or-later
; Rooms in a ring, each with a window. The agent, who does not know which room it is in, must close
; and lock every window.
(define (domain ring)
  (:requirements :strips :typing :conditional-effects :contingent)
  (:types room)
  (:predicates (next ?a ?b - room) (at ?r - room) (closed ?r - room) (locked ?r - room))

  (:action forward
    :parameters ()
    :effect (forall (?a ?b - room)
      (when (and (at ?a) (next ?a ?b)) (and (not (at ?a)) (at ?b)))))

  (:action backward
    :parameters ()
    :effect (forall (?a ?b - room)
      (when (and (at ?b) (next ?a ?b)) (and (not (at ?b)) (at ?a)))))

  (:action close
    :parameters ()
    :effect (forall (?r - room) (when (at ?r) (closed ?r))))

  (:action lock
    :parameters ()
    :effect (forall (?r - room) (when (and (at ?r) (closed ?r)) (locked ?r)))))
