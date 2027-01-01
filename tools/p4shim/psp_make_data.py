"""P3 stand-in for persona4-psp tools/psp_make_data.py: only K and START (tools/layout.py)."""
import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parent.parent))
from layout import K, START
PSP_IMAGE = START + K
