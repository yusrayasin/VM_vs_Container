"""End-to-end tests: HTTP -> Python bridge -> C engine."""
import json
import sys
import threading
import unittest
import urllib.error
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "visualizer"))
sys.dont_write_bytecode = True
from server import make_server  # noqa: E402


class WebApiTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.server = make_server(ROOT / "build" / "vmvc", 0)  # any free port
        cls.base = f"http://127.0.0.1:{cls.server.server_address[1]}"
        threading.Thread(target=cls.server.serve_forever, daemon=True).start()

    @classmethod
    def tearDownClass(cls):
        cls.server.shutdown()
        cls.server.server_close()
        cls.server.engine.close()

    def call(self, path, body=None):
        data = None if body is None else json.dumps(body).encode()
        try:
            with urllib.request.urlopen(self.base + path, data, timeout=60) as r:
                return r.status, json.loads(r.read())
        except urllib.error.HTTPError as e:
            with e:
                return e.code, json.loads(e.read())

    def setUp(self):
        self.call("/api/reset", {})

    def test_page_served(self):
        with urllib.request.urlopen(self.base + "/", timeout=10) as r:
            self.assertIn(b"<svg", r.read())

    def test_vm_flow_and_illegal_transition(self):
        _, made = self.call("/api/vm/create", {"args": ["web"]})
        vm = str(made["vm"]["id"])
        code, booted = self.call("/api/vm/boot", {"args": [vm]})
        self.assertEqual((code, booted["vm"]["state"]), (200, "RUNNING"))
        code, bad = self.call("/api/vm/resume", {"args": [vm]})
        self.assertEqual((code, bad["ok"]), (400, False))

    def test_container_flow_in_state(self):
        _, made = self.call("/api/ctr/pull", {"args": ["nginx"]})
        cid = [str(made["container"]["id"])]
        self.call("/api/ctr/create", {"args": cid})
        self.call("/api/ctr/start", {"args": cid})
        _, state = self.call("/api/state")
        self.assertEqual(state["containers"][0]["state"], "RUNNING")
        self.assertEqual(len(state["events"]), 4)

    def test_every_metric_has_source(self):
        _, data = self.call("/api/compare")
        for row in data["metrics"] + data["isolation"]:
            self.assertIn(row["source"], {"measured", "simulated", "capability"})

    def test_bench(self):
        code, data = self.call("/api/bench", {"reps": 3})
        self.assertEqual((code, data["baseline"]["source"]), (200, "measured"))
        self.assertEqual(self.call("/api/bench", {"reps": 0})[0], 400)

    def test_inspect(self):
        _, me = self.call("/api/inspect/self")
        self.assertGreater(me["process"]["rss_kb"], 0)
        code, data = self.call("/api/inspect/pid/99999999")
        self.assertEqual((code, data["ok"]), (400, False))

    def test_injection_rejected(self):
        code, _ = self.call("/api/ctr/pull", {"args": ["x\nreset"]})
        self.assertEqual(code, 400)

    def test_scenarios_and_detect(self):
        for name in ("cold_boot_race", "density", "isolation_probe", "lifecycle_full"):
            self.assertEqual(self.call(f"/api/scenario/{name}", {})[0], 200, name)
        self.assertEqual(self.call("/api/detect")[1]["source"], "capability")

    def test_unknown_endpoint(self):
        self.assertEqual(self.call("/api/nothing")[0], 404)


if __name__ == "__main__":
    unittest.main()
