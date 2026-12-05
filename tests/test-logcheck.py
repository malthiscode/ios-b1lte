#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""tools/logcheck.py --self-test: part states, panic, program lines kept apart, --against."""
import pathlib, subprocess, sys
r = pathlib.Path(__file__).resolve().parents[1]
sys.exit(subprocess.run([sys.executable, str(r / 'tools/logcheck.py'), '--self-test']).returncode)
