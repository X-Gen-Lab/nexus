#!/usr/bin/env python3
"""Keep the documented repository command for reviewed vendor imports."""
from pathlib import Path
import sys

if __name__ == "__main__":
    sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from tools.nexus_tooling.vendor_source import VendorSourceError, main, verify


if __name__ == "__main__":
    raise SystemExit(main())
