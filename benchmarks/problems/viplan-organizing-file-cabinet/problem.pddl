; SPDX-License-Identifier: GPL-3.0-or-later AND MIT
(define (problem organizing_file_cabinet_0)
    (:domain igibson)

    (:objects
        marker_1 - movable
        table_1 - object
        cabinet_1 - container
        document_1 document_2 document_3 document_4 - movable
        folder_1 folder_2 - movable
    )

    (:init
        (unknown (inside document_2 cabinet_1))
        (unknown (inside folder_1 cabinet_1))
        (unknown (inside folder_2 cabinet_1))
        (unknown (open cabinet_1))
        (unknown (reachable cabinet_1))
        (unknown (reachable document_1))
        (unknown (reachable document_2))
        (unknown (reachable document_3))
        (unknown (reachable marker_1))
        (unknown (reachable table_1))
    )

    (:goal
        (and
            (ontop marker_1 table_1)
            (inside document_1 cabinet_1)
            (inside document_3 cabinet_1)
        )
    )
)
