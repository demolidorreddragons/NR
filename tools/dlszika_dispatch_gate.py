#!/usr/bin/env python3
"""Legacy entry point: ceded graph is optional now.

Delegates to the own-neural gate so old invocations cannot
reintroduce the ceded-semantics dependency.
"""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent))
from check_own_neural_gate import main
if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1] if len(sys.argv) > 1 else None))
