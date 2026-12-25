"""Measures the whole application: start-up, memory, idle CPU, and whether opening and closing pages leaks.

Usage (needs a display, e.g. Xvfb; Linux only):  python3 tests/perf/app.py build/release/aura [--data-dir DIR]
"""

import http.server
import os
import re
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

events: dict[str, float] = {}
ROUNDS = 60


class Site(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        events.setdefault(self.path, time.perf_counter())
        number = int(re.sub(r"\D", "", self.path) or 0)
        if self.path.startswith("/churn") and number < ROUNDS:
            after = f"setTimeout(()=>location='/churn{number + 1}',30)"
        else:
            after = f"fetch('/loaded{self.path}')"
        body = "<title>Page</title><main><h1>Page</h1>" + "<p>Some text about memory management.</p>" * 200
        body += f"</main><script>onload=()=>{{{after}}}</script>"
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body.encode())

    def log_message(self, *args):
        pass


def family(pid: int) -> list[int]:
    found, todo = [], [pid]
    while todo:
        current = todo.pop()
        found.append(current)
        try:
            children = Path(f"/proc/{current}/task/{current}/children").read_text()
        except OSError:
            continue
        todo += map(int, children.split())
    return found


def memory(pid: int) -> tuple[float, dict[str, float]]:
    """Proportional set size in MB: shared libraries are counted once over all processes."""
    parts: dict[str, float] = {}
    for p in family(pid):
        try:
            size = int(re.search(r"^Pss:\s+(\d+)", Path(f"/proc/{p}/smaps_rollup").read_text(), re.M).group(1)) / 1024
            command = Path(f"/proc/{p}/cmdline").read_text()
        except (OSError, AttributeError):
            continue
        name = "backend" if "--parent-pipe" in command else "browser" if p == pid else "web engine"
        parts[name] = parts.get(name, 0) + size
    return sum(parts.values()), parts


def cpu_seconds(pid: int) -> float:
    ticks = 0
    for p in family(pid):
        try:
            fields = Path(f"/proc/{p}/stat").read_text().rsplit(")", 1)[1].split()
        except OSError:
            continue
        ticks += int(fields[11]) + int(fields[12])
    return ticks / os.sysconf("SC_CLK_TCK")


def wait_for(path: str, seconds: float) -> float:
    end = time.perf_counter() + seconds
    while time.perf_counter() < end:
        if path in events:
            return events[path]
        time.sleep(0.005)
    raise SystemExit(f"{path} was never requested")


def show(label: str, pid: int) -> float:
    total, parts = memory(pid)
    print(f"{label:<44} {total:6.0f} MB   " + ", ".join(f"{k} {v:.0f}" for k, v in sorted(parts.items())))
    return total


def main() -> None:
    binary = sys.argv[1]
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Site)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    base = f"http://127.0.0.1:{server.server_port}"
    with tempfile.TemporaryDirectory() as data:
        for run in ("first start, new profile", "second start", "third start"):
            events.clear()
            started = time.perf_counter()
            process = subprocess.Popen([binary, "--data-dir", data, f"{base}/start"], stderr=subprocess.PIPE, text=True)  # noqa: S603
            ready: list[float] = []

            def watch(stream=process.stderr, ready=ready):
                for line in stream:
                    if "ready on port" in line:
                        ready.append(time.perf_counter())

            threading.Thread(target=watch, daemon=True).start()
            page = wait_for("/loaded/start", 30) - started
            while not ready and time.perf_counter() < started + 30:
                time.sleep(0.01)
            backend = f"{(ready[0] - started) * 1000:.0f} ms" if ready else "not started"
            print(f"{run:<44} page loaded {page * 1000:.0f} ms, backend ready {backend}")
            if run != "third start":
                process.terminate()
                process.wait(10)
        time.sleep(4)
        show("Memory, one page open", process.pid)
        before = cpu_seconds(process.pid)
        time.sleep(8)
        print(f"{'CPU while idle':<44} {(cpu_seconds(process.pid) - before) / 8 * 100:6.1f} % of one core")
        process.terminate()
        process.wait(10)

        process = subprocess.Popen([binary, "--data-dir", data, f"{base}/churn0"], stderr=subprocess.DEVNULL)  # noqa: S603
        wait_for("/churn20", 40)
        early = show("Memory after 20 page loads", process.pid)
        wait_for(f"/loaded/churn{ROUNDS}", 60)
        late = show(f"Memory after {ROUNDS} page loads", process.pid)
        print(f"{'Growth per page load':<44} {(late - early) / (ROUNDS - 20):6.2f} MB")
        process.terminate()
        print(f"{'Exit code after SIGTERM':<44} {process.wait(10):6d}")


if __name__ == "__main__":
    main()
