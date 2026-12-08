"""Run a repository .bat without shell=True; log to build/<dir>/. Host-only."""
import os
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
bat, log = sys.argv[1], sys.argv[2]
os.makedirs(os.path.dirname(os.path.join(ROOT, log)), exist_ok=True)
# Git Bash's inherited PATH (quoted "(x86)" entries) breaks vcvars64.bat.
env = dict(os.environ)
sysroot = env.get("SystemRoot", r"C:\Windows")
env["PATH"] = ";".join([sysroot + r"\System32", sysroot,
                        sysroot + r"\System32\Wbem",
                        sysroot + r"\System32\WindowsPowerShell\v1.0",
                        env.get("ProgramFiles(x86)", r"C:\Program Files (x86)")
                        + r"\Microsoft Visual Studio\Installer"])
p = subprocess.run(["cmd.exe", "/d", "/c", os.path.join(ROOT, bat)],
                   cwd=ROOT, capture_output=True, text=True, env=env)
with open(os.path.join(ROOT, log), "w") as f:
    f.write(p.stdout + p.stderr + "\nEXIT=%d\n" % p.returncode)
print("EXIT", p.returncode)
sys.exit(p.returncode)
