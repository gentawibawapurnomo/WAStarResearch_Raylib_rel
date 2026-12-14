"""Collect measurements without binaries, cached game maps or local logs."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
from datetime import datetime
import subprocess
import sys

base = Path(__file__).resolve().parents[1]
runs = [Path(arg).resolve() for arg in sys.argv[1:]]
if not runs:
    runs = [base/"results"/name for name in ("full_default", "review_default")
            if (base/"results"/name/"plan.csv").exists()]
if not runs:
    raise SystemExit("No default research run found. Use Start.bat option 2, 3 or 7 first.")
for run in runs:
    subprocess.run([sys.executable, str(base/"tools/analyze.py"), str(run)], check=True)
    if not (run/"analysis/CHECK_RESULTS.txt").read_text().startswith("PASS / "):
        raise SystemExit(f"Run is incomplete or a smoke test: {run.name}")
    if not all((run/file).exists() for file in ("raw_batches.csv", "raw_requests.csv", "environment.txt")):
        raise SystemExit("Resume once to rebuild the merged logs.")
archive = base / datetime.now().strftime("WAStar_results_%Y%m%d_%H%M%S.zip")
with ZipFile(archive, "x", compression=ZIP_DEFLATED, compresslevel=4) as out:
    for run in runs:
        for p in sorted(run.rglob("*")):
            if p.is_file() and p.suffix in (".csv",".txt",".html") and p.name!="STOP_REQUESTED":
                out.write(p,run.name+"/"+p.relative_to(run).as_posix())
    for f in ("config/expected_work.csv","config/proposal.ini","src/plan.hpp","README.md"):
        out.write(base/f,"protocol/"+f)
print("Saved",archive)
