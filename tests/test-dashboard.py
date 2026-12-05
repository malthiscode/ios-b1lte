#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""tools/dashboard.py --once draws its three sections without touching the phone."""
import pathlib, subprocess, sys
R = pathlib.Path(__file__).resolve().parents[1]
out = subprocess.run([sys.executable, str(R / 'tools/dashboard.py'), '--once'], capture_output=True, text=True,
                     timeout=30).stdout
for heading in ('Téléphone :', 'Builds :', 'Écritures sur le téléphone :'):
    assert heading in out, heading
sys.path.insert(0, str(R / 'tools'))
import dashboard
assert dashboard.bar(5, 10, 10) == '[#####.....]  50 %' and dashboard.bar(0, 0, 4) == '[....]'
print('dashboard OK')
