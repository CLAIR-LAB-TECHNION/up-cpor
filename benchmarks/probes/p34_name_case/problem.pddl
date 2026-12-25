; SPDX-License-Identifier: GPL-3.0-or-later
(define (problem p)
 (:domain Treasure-Hunt)
 (:objects Room-1 Room_2 room-3 - Loc)
 (:init (At Room-1) (Adj Room-1 Room_2) (Adj Room_2 Room-1) (Adj Room-1 room-3) (Adj room-3 Room-1) (oneof (Treasure_At Room_2) (Treasure_At room-3)))
 (:goal (Has-Treasure))
)
