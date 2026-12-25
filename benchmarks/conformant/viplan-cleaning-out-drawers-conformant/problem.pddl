; SPDX-License-Identifier: GPL-3.0-or-later AND MIT
(define (problem cleaning_out_drawers_0)
    (:domain igibson)

    (:objects
        bowl_1 - movable
        cabinet_1 - container
        sink_1 - object
    )

    (:init
        (reachable sink_1)
        (nextto bowl_1 bowl_1)
        (unknown (open cabinet_1))
        (unknown (inside bowl_1 cabinet_1))
        (unknown (ontop bowl_1 bowl_1))
        (unknown (ontop bowl_1 cabinet_1))
        (unknown (nextto bowl_1 cabinet_1))
        ;; If the bowl is inside the cabinet, the cabinet is closed and the bowl is not on or next to anything else
        (or (not (inside bowl_1 cabinet_1)) (not (open cabinet_1)))
        (or (not (inside bowl_1 cabinet_1)) (not (ontop bowl_1 bowl_1)))
        (or (not (inside bowl_1 cabinet_1)) (not (ontop bowl_1 cabinet_1)))
        (or (not (inside bowl_1 cabinet_1)) (not (nextto bowl_1 cabinet_1)))
    )

    (:goal
        (ontop bowl_1 sink_1)
    )
)
