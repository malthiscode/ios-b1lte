#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""docs/boot-args.md is up to date, and XnuLoader passes no b2l_* option that the kernel does not read
(tools/bootargs.py --check)."""
import pathlib, subprocess, sys
r = pathlib.Path(__file__).resolve().parents[1]
sys.exit(subprocess.run([sys.executable, str(r / 'tools/bootargs.py'), '--check']).returncode)
