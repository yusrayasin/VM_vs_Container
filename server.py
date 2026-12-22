"""HTTP <-> pipe bridge. All logic lives in the C engine; this only forwards."""
import json
import subprocess
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
VM_ACTIONS = {"create", "boot", "pause", "resume", "snapshot", "destroy"}
CTR_ACTIONS = {"pull", "create", "start", "stop", "remove"}
SCENARIOS = {"cold_boot_race", "density", "isolation_probe", "lifecycle_full"}


class Engine:
    """One long-lived engine process, so simulated state persists."""

    def __init__(self, path):
        self.path = str(path)
        self.lock = threading.Lock()
        self.proc = None

    def send(self, words):
        with self.lock:  # one request/reply pair at a time on the pipe
            if self.proc is None or self.proc.poll() is not None:
                self.proc = subprocess.Popen(
                    [self.path, "--serve"], stdin=subprocess.PIPE,
                    stdout=subprocess.PIPE, text=True,
                    encoding="utf-8", errors="replace")
            self.proc.stdin.write(" ".join(words) + "\n")
            self.proc.stdin.flush()
            return self.proc.stdout.readline()

    def close(self):
        if self.proc and self.proc.poll() is None:
            self.proc.stdin.close()
            self.proc.wait(timeout=5)
            self.proc.stdout.close()


def safe(word):
    """A value must be a single token, so it cannot inject a second command."""
    word = str(word)
    if not word or len(word) > 64 or word.split() != [word] or "\0" in word:
        raise ValueError("bad argument")
    return word


def route(method, path, body):
    """Map an endpoint to one engine command, or None if there is no route."""
    p = path.split("?")[0].strip("/").split("/")
    args = [safe(a) for a in body.get("args", [])]
    if method == "GET":
        if p == ["api", "state"]:
            return ["snapshot"]
        if p == ["api", "compare"]:
            return ["compare"]
        if p == ["api", "detect"]:
            return ["detect", "capabilities"]
        if p == ["api", "inspect", "self"]:
            return ["inspect", "self"]
        if len(p) == 4 and p[:3] == ["api", "inspect", "pid"]:
            return ["inspect", "pid", safe(p[3])]
    else:
        if len(p) == 3 and p[:2] == ["api", "vm"] and p[2] in VM_ACTIONS:
            return ["vm_" + p[2]] + args
        if len(p) == 3 and p[:2] == ["api", "ctr"] and p[2] in CTR_ACTIONS:
            return ["ctr_" + p[2]] + args
        if p == ["api", "bench"]:
            return ["bench", "run", safe(body.get("reps", 20))]
        if len(p) == 3 and p[:2] == ["api", "scenario"] and p[2] in SCENARIOS:
            return ["scenario", p[2]]
        if p == ["api", "reset"]:
            return ["reset"]
    return None


def make_server(engine_path, port):
    engine = Engine(engine_path)
    page = ROOT / "web" / "index.html"

    class Handler(BaseHTTPRequestHandler):
        def reply(self, code, data, ctype="application/json"):
            self.send_response(code)
            self.send_header("Content-Type", ctype + "; charset=utf-8")
            self.send_header("Content-Length", str(len(data)))
            self.end_headers()
            self.wfile.write(data)

        def error(self, code, message):
            self.reply(code, json.dumps({"ok": False, "error": message}).encode())

        def handle_api(self, method):
            try:
                body = {}
                if method == "POST":
                    size = int(self.headers.get("Content-Length") or 0)
                    if not 0 <= size <= 4096:
                        raise ValueError("body too large")
                    body = json.loads(self.rfile.read(size) or b"{}")
                    if not isinstance(body, dict) or not isinstance(body.get("args", []), list):
                        raise ValueError("body must be a JSON object")
                words = route(method, self.path, body)
            except ValueError as exc:
                return self.error(400, str(exc))
            if words is None:
                return self.error(404, "no such endpoint")
            line = engine.send(words)
            try:
                ok = json.loads(line)["ok"]
            except (ValueError, KeyError):
                return self.error(500, "engine failed")
            self.reply(200 if ok else 400, line.encode())

        def do_GET(self):
            if self.path in ("/", "/index.html"):
                return self.reply(200, page.read_bytes(), "text/html")
            self.handle_api("GET")

        def do_POST(self):
            self.handle_api("POST")

        def log_message(self, *args):
            pass

    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)  # local only
    server.engine = engine
    return server
