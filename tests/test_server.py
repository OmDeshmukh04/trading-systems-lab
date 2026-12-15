import base64
from contextlib import contextmanager
import http.client
import json
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import threading
import unittest
from unittest import mock
import uuid

from scripts import server


class FakeEngine:
    def __init__(self):
        self.calls = []
        self.failure = None
        self.omit_result = False

    def __call__(self, args, **kwargs):
        self.calls.append((args, kwargs))
        if self.failure is not None:
            raise self.failure
        command = args[1]
        directory = Path(args[args.index("--input") + 1] if command == "recover" else args[args.index("--out") + 1])
        if command == "simulate":
            config = json.loads(Path(args[args.index("--config") + 1]).read_text())
            filename, value = "run.json", {"run_id": "cpp-id", "config": config,
                "summary": {"event_count": 3}, "events": [{}, {}, {}]}
            for artifact in ("journal.jsonl", "checkpoint.json", "initial.json", "verification.json"):
                (directory / artifact).write_text("{}\n")
        elif command == "recover":
            filename, value = "recovery.json", {"verified": True, "events": 3, "snapshot_event": 1, "detail": "state agrees"}
        elif command in ("protocol", "protocol-demo"):
            filename, value = "protocol.json", {"schema_version": 1, "events": [], "summary": {"messages": 0}}
            if command == "protocol-demo":
                (directory / "fixture.itch").write_bytes(b"\x00\x01S")
        else:
            filename, value = "experiments.json", {"schema_version": 1, "comparisons": []}
        if not self.omit_result:
            (directory / filename).write_text(json.dumps(value))
        return subprocess.CompletedProcess(args, 0)


@contextmanager
def running_server(state):
    httpd = server.LabHTTPServer(("127.0.0.1", 0), state)
    thread = threading.Thread(target=httpd.serve_forever, kwargs={"poll_interval": 0.02}, daemon=True)
    thread.start()
    try:
        yield httpd
    finally:
        httpd.shutdown()
        httpd.server_close()
        thread.join(timeout=5)


class ServerTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.logs = mock.patch.object(server.LabHandler, "log_message")
        cls.logs.start()

    @classmethod
    def tearDownClass(cls):
        cls.logs.stop()

    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory(prefix="quant-lab-test-")
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.fake = FakeEngine()
        self.state = server.LabState(self.root, self.fake)
        self.state.binary.parent.mkdir(parents=True)
        self.state.binary.touch()
        self.state.dist.mkdir(parents=True)
        (self.state.dist / "index.html").write_text("<!doctype html><title>Test</title>")
        (self.state.dist / "app.js").write_text("window.test = true;")
        (self.root / "secret.txt").write_text("private")
        self.context = running_server(self.state)
        self.httpd = self.context.__enter__()
        self.addCleanup(self.context.__exit__, None, None, None)

    def request(self, method, path, body=None, headers=None, raw=False):
        connection = http.client.HTTPConnection("127.0.0.1", self.httpd.server_port, timeout=5)
        extra = {} if headers is None else dict(headers)
        if body is not None and not raw:
            body = json.dumps(body)
            extra.setdefault("Content-Type", "application/json")
        try:
            connection.request(method, path, body, extra)
            response = connection.getresponse()
            content = response.read()
            value = json.loads(content) if content and response.getheader("Content-Type", "").startswith("application/json") else content
            return response.status, value, dict(response.getheaders())
        finally:
            connection.close()

    def wire_request(self, lines):
        with socket.create_connection(("127.0.0.1", self.httpd.server_port), timeout=3) as connection:
            connection.sendall(("\r\n".join(lines) + "\r\n\r\n").encode("ascii"))
            response = http.client.HTTPResponse(connection)
            response.begin()
            return response.status, response.read()

    def test_health_binding_static_spa_and_security_headers(self):
        status, value, headers = self.request("GET", "/api/health")
        self.assertEqual((status, value), (200, {"ready": True, "version": server.VERSION}))
        self.assertNotIn("Access-Control-Allow-Origin", headers)
        self.assertEqual(headers["X-Content-Type-Options"], "nosniff")
        self.assertIn("frame-ancestors 'none'", headers["Content-Security-Policy"])
        for path in ("/", "/runs/example", "/analytics"):
            self.assertIn(b"<title>Test</title>", self.request("GET", path)[1])
        self.assertEqual(self.request("GET", "/app.js")[0], 200)
        self.assertEqual(self.request("HEAD", "/")[1], b"")
        self.assertEqual(self.request("GET", "/missing.js")[0], 404)
        self.assertEqual(self.request("GET", "/api/missing")[0], 404)
        self.state.binary.unlink()
        self.assertFalse(self.request("GET", "/api/health")[1]["ready"])
        with self.assertRaises(ValueError):
            server.LabHTTPServer(("0.0.0.0", 0), self.state)

    def test_origin_host_and_fetch_metadata(self):
        port = self.httpd.server_port
        for headers in ({"Host": f"evil.example:{port}"}, {"Host": "127.0.0.1"},
                        {"Host": "127.0.0.1:1"}, {"Origin": "null"},
                        {"Origin": "https://evil.example"}, {"Origin": f"http://localhost:{port}"},
                        {"Sec-Fetch-Site": "cross-site"}, {"Sec-Fetch-Site": "same-site"}):
            with self.subTest(headers=headers):
                self.assertEqual(self.request("POST", "/api/runs", {}, headers)[0], 403)
                self.assertEqual(self.request("GET", "/api/protocol", headers=headers)[0], 403)
        self.assertEqual(self.fake.calls, [])
        for host in (f"127.0.0.1:{port}", f"localhost:{port}"):
            self.assertEqual(self.request("GET", "/api/health", headers={"Host": host, "Origin": f"http://{host}", "Sec-Fetch-Site": "same-origin"})[0], 200)
        self.assertEqual(self.request("OPTIONS", "/api/runs")[0], 405)

    def test_traversal_windows_paths_and_static_symlink(self):
        for path in ("/../secret.txt", "/%2e%2e/secret.txt", "/..%5csecret.txt",
                     "/C:/secret.txt", "/index.html::$DATA", "/%00", "/CON", "/aux.txt",
                     "/%2f%2fevil/a", "/a/..%20/secret.txt"):
            with self.subTest(path=path):
                self.assertEqual(self.request("GET", path)[0], 403)
        self.assertEqual(self.request("GET", "/%252e%252e/secret.txt")[0], 404)
        self.assertEqual(self.request("GET", "/api/runs/not-a-uuid")[0], 404)
        self.assertEqual(self.request("GET", "/api/runs/" + str(uuid.uuid4()))[0], 404)
        try:
            (self.state.dist / "linked.txt").symlink_to(self.root / "secret.txt")
        except OSError:
            # Windows may not grant symlink creation privileges.
            with self.assertRaises(server.APIError):
                server._inside(self.root / "secret.txt", self.state.dist)
        else:
            self.assertEqual(self.request("GET", "/linked.txt")[0], 403)

    def test_bad_json_types_unknown_fields_and_ranges(self):
        for raw in (b"", b"[1]", b"null", b"{", b'{"seed":NaN}', b'{"rounds":1e999}',
                    b'{"seed":1,"seed":2}', b'{"seed":\xff}', b"{" * 1100):
            with self.subTest(raw=raw[:30]):
                self.assertEqual(self.request("POST", "/api/runs", raw, {"Content-Type": "application/json"}, raw=True)[0], 400)
        for config in ({"seed": True}, {"seed": -1}, {"seed": 2**32}, {"seed": "42"},
                       {"rounds": 1}, {"rounds": 101}, {"rounds": 2.0}, {"fault": []},
                       {"fault": "other"}, {"order_latency_ns": -1}, {"feed_latency_ns": 1000001},
                       {"report_latency_ns": None}, {"quote_quantity": 21}, {"max_position": 0},
                       {"command": "calc.exe"}, {"out": "C:/elsewhere"}):
            with self.subTest(config=config):
                self.assertEqual(self.request("POST", "/api/runs", config)[0], 400)
        self.assertEqual(self.fake.calls, [])
        self.assertEqual(list(self.state.runs.iterdir()), [])

    def test_request_framing_and_size_limits(self):
        port = self.httpd.server_port
        prefix = ["POST /api/runs HTTP/1.1", f"Host: 127.0.0.1:{port}", "Content-Type: application/json"]
        for extra, status in ((["Content-Length: 65537"], 413), (["Content-Length: -1"], 400),
                              (["Content-Length: 2", "Content-Length: 2"], 400),
                              (["Transfer-Encoding: chunked"], 400), ([], 411),
                              (["Content-Encoding: gzip", "Content-Length: 2"], 400)):
            with self.subTest(extra=extra):
                self.assertEqual(self.wire_request(prefix + extra)[0], status)
        self.assertEqual(self.wire_request(["GET /api/health HTTP/1.1"])[0], 403)
        self.assertEqual(self.wire_request(prefix + [f"Host: localhost:{port}"])[0], 403)
        self.assertEqual(self.wire_request(prefix + [f"Origin: http://127.0.0.1:{port}", f"Origin: http://127.0.0.1:{port}"])[0], 403)
        self.assertEqual(self.request("POST", "/api/runs", "{}", {"Content-Type": "text/plain"}, raw=True)[0], 415)

    def test_run_round_trip_recovery_and_catalog_restart(self):
        status, run, _ = self.request("POST", "/api/runs", {"rounds": 2})
        self.assertEqual(status, 200)
        run_id = run["run_id"]
        self.assertTrue(server._valid_id(run_id))
        self.assertEqual(run["config"]["seed"], 42)
        self.assertEqual(self.request("GET", f"/api/runs/{run_id}")[1], run)
        self.assertEqual(json.loads((self.state.runs / run_id / "run.json").read_text()), run)
        status, recovery, _ = self.request("POST", f"/api/runs/{run_id}/replay", {})
        self.assertEqual(status, 200)
        self.assertTrue(recovery["verified"])
        self.assertEqual(self.request("POST", f"/api/runs/{run_id}/replay", {"path": "evil"})[0], 400)
        rows = self.request("GET", "/api/runs")[1]["runs"]
        self.assertEqual(rows[0]["event_count"], 3)
        self.assertEqual(rows[0]["status"], "completed")
        self.assertEqual(set(rows[0]), {"id", "created_at", "mode", "seed", "event_count", "status", "summary"})
        self.assertEqual(server.LabState(self.root, self.fake).public_catalog(), rows)
        for args, kwargs in self.fake.calls:
            self.assertEqual(args[0], str(self.state.binary.resolve()))
            self.assertIsInstance(args, list)
            self.assertIs(kwargs["shell"], False)
            self.assertEqual(kwargs["timeout"], 120)
            self.assertEqual(kwargs["stdin"], subprocess.DEVNULL)
            if os.name == "nt":
                self.assertEqual(kwargs["creationflags"], subprocess.CREATE_NO_WINDOW)

    def test_unmanaged_reports_are_preserved_and_not_exposed(self):
        old = self.state.runs / str(uuid.uuid4())
        old.mkdir()
        (old / "run.json").write_text('{"old": true}')
        (old / "metadata.json").write_text('{"status":"completed"}')
        before = (old / "run.json").read_bytes()
        self.assertEqual(self.request("GET", "/api/runs")[1], {"runs": []})
        self.assertEqual(self.request("POST", f"/api/runs/{old.name}/replay", {})[0], 404)
        self.request("POST", "/api/runs", {})
        self.assertEqual((old / "run.json").read_bytes(), before)

    def test_protocol_cache_upload_content_and_filename_is_ignored(self):
        self.assertEqual(self.request("GET", "/api/protocol")[0], 200)
        self.assertEqual(self.request("GET", "/api/protocol")[0], 200)
        self.assertEqual(len(self.fake.calls), 1)
        payload = b"\x00\x02Sx\xffmalformed-but-bounded"
        status, result, _ = self.request("POST", "/api/protocol", {
            "filename": "../../secret.txt", "base64": base64.b64encode(payload).decode("ascii")})
        self.assertEqual(status, 200)
        args = self.fake.calls[-1][0]
        uploaded = Path(args[args.index("--input") + 1])
        self.assertTrue(uploaded.is_relative_to(self.state.runs))
        self.assertTrue(uploaded.name.startswith("upload-"))
        self.assertEqual(uploaded.read_bytes(), payload)
        self.assertEqual((self.root / "secret.txt").read_text(), "private")
        self.assertEqual(self.request("GET", "/api/protocol")[1], result)
        self.assertEqual(len(self.fake.calls), 2)
        self.assertTrue(all(type(row["seed"]) is int for row in self.state.public_catalog()))

    def test_upload_validation_and_decoded_limit(self):
        for value in ({}, {"filename": "x", "base64": "%%%"}, {"filename": "x", "base64": "AA==\n"},
                      {"filename": "\x00", "base64": "AA=="}, {"filename": "x", "base64": "AA==", "path": "evil"}):
            self.assertEqual(self.request("POST", "/api/protocol", value)[0], 400)
        with mock.patch.object(server, "MAX_UPLOAD_BYTES", 4):
            self.assertEqual(self.request("POST", "/api/protocol", {"filename": "x", "base64": "YWJjZGU="})[0], 413)
        self.assertEqual(self.fake.calls, [])

    def test_experiments_analytics_and_persistent_cache(self):
        for endpoint in ("experiments", "analytics"):
            self.assertEqual(self.request("GET", "/api/" + endpoint)[1], {"available": False})
        for config in ({"events": 0}, {"events": True}, {"repetitions": 4}, {"repetitions": 21},
                       {"events": 2_000_000, "repetitions": 6}):
            self.assertEqual(self.request("POST", "/api/experiments", config)[0], 400)
        self.assertEqual(self.request("POST", "/api/experiments", {})[0], 200)
        args = self.fake.calls[-1][0]
        self.assertEqual(args[1:8], ["experiment", "--events", "20000", "--seed", "42", "--repetitions", "5"])
        self.assertTrue(self.request("GET", "/api/experiments")[1]["available"])
        status, analytics, _ = self.request("POST", "/api/analytics", {"paths": 1000, "position": -10})
        self.assertEqual(status, 200)
        self.assertEqual(analytics["summary"]["paths"], 1000)
        self.assertEqual(len(self.fake.calls), 1)
        self.assertEqual(server.LabState(self.root).cached({"analytics"}), analytics)
        self.assertEqual(self.request("GET", "/api/analytics")[1], {**analytics, "available": True})
        self.assertEqual(self.request("POST", "/api/analytics", {"years": -1})[0], 400)

    def test_busy_timeout_missing_binary_and_bad_outputs(self):
        with self.state.job():
            status, result, headers = self.request("POST", "/api/runs", {})
            self.assertEqual((status, result["code"]), (429, "busy"))
            self.assertEqual(headers["Retry-After"], "1")
            self.assertEqual(self.request("GET", "/api/health")[0], 200)
        self.fake.failure = subprocess.TimeoutExpired("trading_lab", 120)
        self.assertEqual(self.request("POST", "/api/runs", {})[0], 504)
        self.fake.failure = None
        self.fake.omit_result = True
        self.assertEqual(self.request("POST", "/api/runs", {})[0], 502)
        self.state.binary.unlink()
        self.assertEqual(self.request("POST", "/api/runs", {})[0], 503)
        self.assertTrue(all(row["status"] == "failed" for row in self.state.public_catalog()))
        self.assertEqual(self.request("POST", "/api/analytics", {"paths": 1000})[0], 200)

    def test_run_result_has_separate_bounded_size_limit(self):
        with mock.patch.object(server, "MAX_RESULT_BYTES", 10), mock.patch.object(server, "MAX_RUN_BYTES", 1024):
            self.assertEqual(self.request("POST", "/api/runs", {})[0], 200)
            self.assertEqual(self.request("GET", "/api/protocol")[0], 502)
        with mock.patch.object(server, "MAX_RUN_BYTES", 10):
            self.assertEqual(self.request("POST", "/api/runs", {})[0], 502)

    def test_nonzero_engine_exit_and_recovery_schema(self):
        self.state.runner = mock.Mock(return_value=subprocess.CompletedProcess([], 1))
        self.assertEqual(self.request("POST", "/api/runs", {})[1]["code"], "engine_failed")
        self.state.runner = self.fake
        run = self.request("POST", "/api/runs", {})[1]
        directory = self.state.runs / run["run_id"]
        (directory / "recovery.json").write_text('{"verified":"yes"}')
        self.fake.omit_result = True
        self.assertEqual(self.request("POST", f"/api/runs/{run['run_id']}/replay", {})[0], 502)

    def test_valid_simulation_boundaries(self):
        self.assertEqual(server.validate_simulation({"seed": 2**32 - 1, "rounds": 100,
            "order_latency_ns": 0, "feed_latency_ns": 1_000_000, "report_latency_ns": 1_000_000,
            "max_position": 1000, "quote_quantity": 100})["rounds"], 100)


@unittest.skipUnless(os.environ.get("QUANT_LAB_INTEGRATION") == "1", "set QUANT_LAB_INTEGRATION=1 after building release")
class ReleaseIntegrationTests(unittest.TestCase):
    def test_release_cli_all_routes_and_maximum_rounds(self):
        state = server.LabState()
        self.assertTrue(state.ready(), "build/release/trading_lab is required")
        with mock.patch.object(server.LabHandler, "log_message"), running_server(state) as httpd:
            def request(method, path, config=None):
                connection = http.client.HTTPConnection("127.0.0.1", httpd.server_port, timeout=150)
                try:
                    connection.request(method, path, None if config is None else json.dumps(config),
                                       {} if config is None else {"Content-Type": "application/json"})
                    response = connection.getresponse()
                    value = json.loads(response.read())
                    self.assertEqual(response.status, 200, value)
                    return value
                finally:
                    connection.close()

            for config in ({}, {"rounds": 100}):
                run = request("POST", "/api/runs", config)
                self.assertTrue(run["summary"]["trace_verified"])
                self.assertTrue(run["summary"]["recovery_verified"])
                self.assertEqual(run["summary"]["event_count"], len(run["events"]))
                recovered = request("POST", f"/api/runs/{run['run_id']}/replay", {})
                self.assertTrue(recovered["verified"])
                self.assertEqual(request("GET", f"/api/runs/{run['run_id']}")["run_id"], run["run_id"])
                self.assertLess((state.runs / run["run_id"] / "run.json").stat().st_size, server.MAX_RUN_BYTES)
            protocol = request("GET", "/api/protocol")
            self.assertEqual(protocol["schema_version"], 1)
            fixtures = list(state.runs.glob("*/fixture.itch"))
            self.assertTrue(fixtures)
            uploaded = request("POST", "/api/protocol", {"filename": "fixture.itch",
                "base64": base64.b64encode(fixtures[-1].read_bytes()).decode("ascii")})
            self.assertEqual(uploaded["summary"], protocol["summary"])
            experiment = request("POST", "/api/experiments", {"events": 1000, "seed": 42, "repetitions": 5})
            self.assertTrue(experiment["comparisons"])
            self.assertTrue(request("GET", "/api/experiments")["available"])
            analytics = request("POST", "/api/analytics", {"paths": 1000})
            self.assertEqual(analytics["summary"]["paths"], 1000)
            risk = request('POST', f"/api/runs/{run['run_id']}/risk", {'fee_ticks': 0.5})
            self.assertEqual(risk['summary']['cost_ticks'], risk['summary']['filled_quantity'] * 0.5)
            self.assertEqual(risk['summary']['exposure_violations'], 0)
            for sweep in ('strategy', 'latency'):
                study = request('POST', '/api/studies', {'config': {'rounds': 3, 'drawdown_limit_ticks': 10}, 'seed_count': 1, 'sweep': sweep})
                self.assertEqual(study['summary']['runs'], 3)
                self.assertTrue(study['summary']['all_verified'])
                self.assertTrue(request('GET', '/api/studies')['available'])
                self.assertEqual(request('GET', f"/api/runs/{study['rows'][0]['run_id']}")['run_id'], study['rows'][0]['run_id'])


if __name__ == "__main__":
    unittest.main()
