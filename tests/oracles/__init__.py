# SPDX-License-Identifier: GPL-3.0-or-later
"""Exact and slow counterparts of the core's components, to test against. `testing` holds those written in C++.

A test module that imports this package is skipped if the core was built without them, as it is in a wheel.
"""

import pytest

from up_cpor import _core

if not hasattr(_core, "testing"):
    pytest.skip("the core was built without the test components", allow_module_level=True)
testing = _core.testing
