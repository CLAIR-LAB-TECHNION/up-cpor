# SPDX-License-Identifier: GPL-3.0-or-later
import sys

if sys.platform != "linux":  # the driver works nowhere else
    collect_ignore = ["test_claims.py", "test_driver.py", "test_process.py", "test_run.py"]
