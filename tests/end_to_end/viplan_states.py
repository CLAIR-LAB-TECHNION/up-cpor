# SPDX-License-Identifier: GPL-3.0-or-later
"""Possible initial states of the conformant ViPlan problems."""

from collections.abc import Mapping
from dataclasses import dataclass
from itertools import product

State = Mapping[tuple[str, ...], bool]
"""Values by the name of a fluent and of its arguments."""


@dataclass(frozen=True)
class ViPlanStates:
    """The initial states that are considered for one problem."""

    representative_states: tuple[State, ...]
    """A few plausible ones."""
    true_state: State
    base_state: State
    """What holds in all states of `uncertain_states`."""
    uncertainty_dimensions: tuple[tuple[State, ...], ...]
    """Independent choices."""

    def uncertain_states(self) -> list[State]:
        """The base state with every combination of choices."""
        states: list[State] = []
        for choices in product(*self.uncertainty_dimensions):
            state = dict(self.base_state)
            for choice in choices:
                state |= choice
            states.append(state)
        return states


_CLEANING_OUT_DRAWERS_BASE_STATE = {
    ("inside", "bowl_1", "cabinet_1"): False,
    ("ontop", "bowl_1", "sink_1"): False,
    ("reachable", "bowl_1"): False,
    ("reachable", "cabinet_1"): False,
    ("reachable", "sink_1"): True,
    ("holding", "bowl_1"): False,
    ("nextto", "bowl_1", "bowl_1"): True,
    ("nextto", "bowl_1", "sink_1"): False,
}

CLEANING_OUT_DRAWERS = ViPlanStates(
    representative_states=(
        {("inside", "bowl_1", "cabinet_1"): True},
        {
            ("reachable", "bowl_1"): True,
            ("ontop", "bowl_1", "sink_1"): True,
        },
    ),
    true_state={
        **_CLEANING_OUT_DRAWERS_BASE_STATE,
        ("inside", "bowl_1", "cabinet_1"): True,
        ("open", "cabinet_1"): False,
        ("ontop", "bowl_1", "bowl_1"): False,
        ("ontop", "bowl_1", "cabinet_1"): False,
        ("nextto", "bowl_1", "cabinet_1"): False,
    },
    base_state=_CLEANING_OUT_DRAWERS_BASE_STATE,
    uncertainty_dimensions=(
        (
            {("open", "cabinet_1"): False},
            {("open", "cabinet_1"): True},
        ),
        (
            {("ontop", "bowl_1", "bowl_1"): False},
            {("ontop", "bowl_1", "bowl_1"): True},
        ),
        (
            {("ontop", "bowl_1", "cabinet_1"): False},
            {("ontop", "bowl_1", "cabinet_1"): True},
        ),
        (
            {("nextto", "bowl_1", "cabinet_1"): False},
            {("nextto", "bowl_1", "cabinet_1"): True},
        ),
    ),
)

_SORTING_BOOKS_BASE_STATE = {
    ("holding", "hardback_1"): False,
    ("ontop", "hardback_1", "shelf_1"): False,
}

SORTING_BOOKS = ViPlanStates(
    representative_states=(
        # True initial state: only ontop(hardback_1, table_1)=True (PDDL default);
        # all relevant atoms are False.
        {},
        # Alternative: agent starts near shelf
        {("reachable", "shelf_1"): True},
    ),
    true_state={
        **_SORTING_BOOKS_BASE_STATE,
        ("reachable", "hardback_1"): False,
        ("reachable", "table_1"): False,
        ("reachable", "shelf_1"): False,
    },
    base_state=_SORTING_BOOKS_BASE_STATE,
    uncertainty_dimensions=(
        (
            {("reachable", "hardback_1"): False},
            {("reachable", "hardback_1"): True},
        ),
        (
            {("reachable", "table_1"): False},
            {("reachable", "table_1"): True},
        ),
        (
            {("reachable", "shelf_1"): False},
            {("reachable", "shelf_1"): True},
        ),
    ),
)

_PUTTING_AWAY_TOYS_BASE_STATE = {
    ("holding", "plaything_1"): False,
    ("holding", "plaything_2"): False,
    ("holding", "plaything_3"): False,
    ("holding", "plaything_4"): False,
    ("inside", "plaything_1", "carton_1"): False,
    ("inside", "plaything_2", "carton_1"): False,
    ("inside", "plaything_3", "carton_1"): False,
    ("inside", "plaything_4", "carton_1"): False,
    ("reachable", "table_1"): False,
}

PUTTING_AWAY_TOYS = ViPlanStates(
    representative_states=(
        # True initial state: open(carton_1)=True from PDDL, all other relevant atoms False.
        {},
        # Alternative: agent starts near plaything_4 (a goal object)
        {("reachable", "plaything_4"): True},
        # Alternative: agent starts near the carton
        {("reachable", "carton_1"): True},
    ),
    true_state={
        **_PUTTING_AWAY_TOYS_BASE_STATE,
        ("reachable", "plaything_1"): False,
        ("reachable", "plaything_2"): False,
        ("reachable", "plaything_3"): False,
        ("reachable", "plaything_4"): False,
        ("reachable", "carton_1"): False,
        ("open", "carton_1"): True,
    },
    base_state=_PUTTING_AWAY_TOYS_BASE_STATE,
    uncertainty_dimensions=(
        (
            {("reachable", "plaything_1"): False},
            {("reachable", "plaything_1"): True},
        ),
        (
            {("reachable", "plaything_2"): False},
            {("reachable", "plaything_2"): True},
        ),
        (
            {("reachable", "plaything_3"): False},
            {("reachable", "plaything_3"): True},
        ),
        (
            {("reachable", "plaything_4"): False},
            {("reachable", "plaything_4"): True},
        ),
        (
            {("reachable", "carton_1"): False},
            {("reachable", "carton_1"): True},
        ),
        (
            {("open", "carton_1"): False},
            {("open", "carton_1"): True},
        ),
    ),
)

_ORGANIZING_FILE_CABINET_BASE_STATE = {
    # Goal atoms: not achieved at start
    ("ontop", "marker_1", "table_1"): False,
    ("inside", "document_1", "cabinet_1"): False,
    ("inside", "document_3", "cabinet_1"): False,
    # Agent is always empty-handed
    ("holding", "marker_1"): False,
    ("holding", "document_1"): False,
    ("holding", "document_2"): False,
    ("holding", "document_3"): False,
    ("holding", "document_4"): False,
    ("holding", "folder_1"): False,
    ("holding", "folder_2"): False,
    # Other non-goal atoms: all False at start
    ("inside", "marker_1", "cabinet_1"): False,
    ("inside", "document_4", "cabinet_1"): False,
    ("reachable", "document_4"): False,
    ("reachable", "folder_1"): False,
    ("reachable", "folder_2"): False,
}

ORGANIZING_FILE_CABINET = ViPlanStates(
    representative_states=(
        # True initial state: agent not near any object (empty init)
        {},
        # Alternative: agent starts near the cabinet (must open + place docs)
        {("reachable", "cabinet_1"): True},
        # Alternative: agent starts near the marker
        {("reachable", "marker_1"): True},
    ),
    true_state={
        **_ORGANIZING_FILE_CABINET_BASE_STATE,
        ("open", "cabinet_1"): False,
        ("reachable", "marker_1"): False,
        ("reachable", "table_1"): False,
        ("reachable", "cabinet_1"): False,
        ("reachable", "document_1"): False,
        ("reachable", "document_2"): False,
        ("reachable", "document_3"): False,
        # inside uncertainty: none of these are in cabinet at true start
        ("inside", "document_2", "cabinet_1"): False,
        ("inside", "folder_1", "cabinet_1"): False,
        ("inside", "folder_2", "cabinet_1"): False,
    },
    base_state=_ORGANIZING_FILE_CABINET_BASE_STATE,
    uncertainty_dimensions=(
        ({("open", "cabinet_1"): False}, {("open", "cabinet_1"): True}),
        ({("reachable", "marker_1"): False}, {("reachable", "marker_1"): True}),
        ({("reachable", "table_1"): False}, {("reachable", "table_1"): True}),
        ({("reachable", "cabinet_1"): False}, {("reachable", "cabinet_1"): True}),
        ({("reachable", "document_1"): False}, {("reachable", "document_1"): True}),
        ({("reachable", "document_2"): False}, {("reachable", "document_2"): True}),
        ({("reachable", "document_3"): False}, {("reachable", "document_3"): True}),
        ({("inside", "document_2", "cabinet_1"): False}, {("inside", "document_2", "cabinet_1"): True}),
        ({("inside", "folder_1", "cabinet_1"): False}, {("inside", "folder_1", "cabinet_1"): True}),
        ({("inside", "folder_2", "cabinet_1"): False}, {("inside", "folder_2", "cabinet_1"): True}),
    ),
)

VIPLAN_STATES = {
    "viplan-cleaning-out-drawers-conformant": CLEANING_OUT_DRAWERS,
    "viplan-sorting-books-conformant": SORTING_BOOKS,
    "viplan-putting-away-toys-conformant": PUTTING_AWAY_TOYS,
    "viplan-organizing-file-cabinet-conformant": ORGANIZING_FILE_CABINET,
}
"""By the name of the benchmark problem."""
