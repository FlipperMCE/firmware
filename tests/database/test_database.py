"""Check the database fallback without downloading anything."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

db = Path(__file__).resolve().parents[2] / "database"
with TemporaryDirectory() as tmp:
    # Simulate a failed refresh after a partial write.
    script = Path(tmp) / "failed.py"
    script.write_text("open('gamedbgc.dat', 'wb').write(b'partial')\nraise SystemExit(1)\n")
    subprocess.run([
        "cmake", f"-DOUTPUT_DIR={tmp}", f"-DPYTHON_SCRIPT={script}", "-DSYSTEM=gc",
        "-DCMAKE_OBJCOPY=arm-none-eabi-objcopy", "-P", db / "db_obj_builder.cmake",
    ], check=True, capture_output=True, env=dict(os.environ, PIP_NO_INDEX="1", PIP_DISABLE_PIP_VERSION_CHECK="1"))
    assert (Path(tmp) / "gamedbgc.dat").read_bytes() == (db / "gamedbgc.dat").read_bytes()
    assert (Path(tmp) / "gamedbgc.o").stat().st_size > 0
