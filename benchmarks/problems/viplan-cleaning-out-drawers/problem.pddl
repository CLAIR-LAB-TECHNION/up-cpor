; SPDX-License-Identifier: GPL-3.0-or-later AND MIT
(define (problem cleaning_out_drawers_0)
    (:domain igibson)

    (:objects
     	bowl_1 - movable
    	cabinet_1 - container
    	sink_1 - object
    )
    
    (:init
        (inside bowl_1 cabinet_1)
        (nextto bowl_1 bowl_1)
        (reachable sink_1)
        (unknown (nextto bowl_1 cabinet_1))
        (unknown (ontop bowl_1 bowl_1))
        (unknown (ontop bowl_1 cabinet_1))
        (unknown (open cabinet_1))
    )

    (:goal 
        (and 
            (ontop bowl_1 sink_1) 
        )
    )
)