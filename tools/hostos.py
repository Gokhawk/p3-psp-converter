"""hostos.py: what differs between Linux and Windows for the tools here. Importing it changes nothing on Linux."""
import os, shutil, sys
from pathlib import Path

WINDOWS = os.name == 'nt'
EXE = '.exe' if WINDOWS else ''
PYTHON = [sys.executable, '-I', '-X', 'utf8']  # -I drops PYTHONUTF8 from the environment, so it is said here
if WINDOWS:  # text files with \n on every system: some are read by the game, others are compared
    _write_text = Path.write_text

    def _plain(self, data, encoding=None, errors=None, newline=None):
        return _write_text(self, data, encoding or 'utf-8', errors, '\n' if newline is None else newline)
    Path.write_text = _plain


def slashes(x):
    """an argument for GCC: / in paths on every system (a \\ is an escape in its @files, and profiles are found by path)"""
    return x.as_posix() if isinstance(x, Path) else str(x)


def link_folder(to, src):
    """to -> src; a copy on Windows, where links need extra rights"""
    if to.is_symlink():
        to.unlink()
    elif to.exists():
        shutil.rmtree(to)
    if WINDOWS:
        shutil.copytree(src, to)
    else:
        to.symlink_to(src)
