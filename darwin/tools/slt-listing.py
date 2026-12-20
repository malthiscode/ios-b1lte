#!/usr/bin/env python3
"""A mounted volume listed as 7z's technical listing (7z l -slt), with owners and modes, for select-system.py
and mkvarskel.py: slt-listing.py MOUNTPOINT > rootfs.slt"""
import os
import stat
import sys

root = sys.argv[1]
for top, dirs, files in os.walk(root):
    for name in dirs + files:
        p = os.path.join(top, name)
        st = os.lstat(p)
        print('Path = ' + os.path.relpath(p, root))
        print('Mode = ' + stat.filemode(st.st_mode))
        print(f'User ID = {st.st_uid}\nGroup ID = {st.st_gid}\nSize = {st.st_size}')
        if stat.S_ISLNK(st.st_mode):
            print('Symbolic Link = ' + os.readlink(p))
        print()
