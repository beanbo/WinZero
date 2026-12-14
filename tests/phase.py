import sys
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "bench"))
from bench import run_once

app = Path(sys.argv[1])
for delay in ("", "--delay-service"):
    data = run_once(app, delay, phase=True)
    latency = (data["ready_qpc"]-data["present_qpc"])*1000/data["frequency"]
    print(delay, data["t_content_ms"], latency, data["action"])
    if delay and latency < 490:
        raise SystemExit("phase marker preceded worker completion")
