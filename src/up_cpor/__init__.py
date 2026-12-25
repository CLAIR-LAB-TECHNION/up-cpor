# SPDX-License-Identifier: GPL-3.0-or-later
"""The contingent and conformant planners CPOR and SDR for unified-planning."""

import logging

from unified_planning.engines import Credits

logging.getLogger(__name__).addHandler(logging.NullHandler())

CREDITS = Credits(
    name="up-cpor",
    author="Ronen I. Brafman, Guy Shani, Shlomi Maliah and Radimir Komarnitski (algorithms); "
    "Guy Shani, Hila and Andrea Micheli (original up-cpor); "
    "Hallel Horen, Maya Socher, Daria Bebin, Shaked Adi and Guy Azran (native implementation)",
    contact="https://github.com/CLAIR-LAB-TECHNION/up-cpor/issues",
    website="https://github.com/CLAIR-LAB-TECHNION/up-cpor",
    license="GPL-3.0-or-later",
    short_description="The contingent and conformant planners CPOR (offline) and SDR (online).",
    long_description="Planning for an agent that does not know its initial state but can observe facts.\n"
    "CPOR computes a complete contingent plan. SDR gives one action at a time and learns from what is observed.\n"
    "Both solve sampled classical problems with FF by Joerg Hoffmann.\n"
    "Maliah, Komarnitski, Shani: Computing Contingent Plan Graphs using Online Planning. TAAS, 2022.\n"
    "Brafman, Shani: Replanning in Domains with Partial Information and Sensing Actions. JAIR, 2012.",
)
"""Who made the planners."""
