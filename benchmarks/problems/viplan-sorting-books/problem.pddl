; SPDX-License-Identifier: GPL-3.0-or-later AND MIT
(define (problem sorting_books_0)
    (:domain igibson)

    (:objects
     	hardback_1 - movable
    	table_1 - object
    	shelf_1 - object
    )
    
    (:init
        (ontop hardback_1 table_1)
        (unknown (reachable hardback_1))
        (unknown (reachable shelf_1))
        (unknown (reachable table_1))
    )

    (:goal 
        (and 
            (ontop hardback_1 shelf_1)
        ) 
    )
)