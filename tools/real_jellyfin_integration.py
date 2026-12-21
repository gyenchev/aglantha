#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""End-to-end integration suite against a real Jellyfin server.

Implementation lives in tools/jellyfin_integration/.  See
docs/DEVELOPMENT.md for environment variables and usage.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from jellyfin_integration.cli import main


if __name__ == "__main__":
    sys.exit(main())
