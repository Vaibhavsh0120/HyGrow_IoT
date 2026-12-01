"""Embed the matching Web Doctor during every PlatformIO firmware build."""

from pathlib import Path
import subprocess
import sys

Import("env")

tool = Path(env.subst("$PROJECT_DIR")) / "tools/build-web-assets.py"
generated = Path(env.subst("$BUILD_DIR")) / "web-doctor"
subprocess.run([sys.executable, str(tool), "--embed", str(generated / "web_doctor_assets.generated.h")], check=True)
env.Append(CPPPATH=[str(generated)])
