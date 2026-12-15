"""Loopback-only HTTP API and static UI for the offline trading laboratory."""

import argparse
import base64
import binascii
from contextlib import contextmanager
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
import math
import mimetypes
import os
from pathlib import Path
import re
import socket
import statistics
import subprocess
import threading
from urllib.parse import unquote, urlsplit
import uuid

try:
    from .analytics import run_analytics, validate_config as validate_analytics
    from .run_risk import analyze_run, validate_costs
except ImportError:
    from analytics import run_analytics, validate_config as validate_analytics
    from run_risk import analyze_run, validate_costs


VERSION = "1.0.0"
MANAGED_BY = "quant-lob-local-api-v1"
PROJECT_ROOT = Path(__file__).resolve().parents[1]
MAX_JSON_BYTES = 64 * 1024
MAX_UPLOAD_BYTES = 4 * 1024 * 1024
MAX_UPLOAD_JSON_BYTES = 6 * 1024 * 1024
MAX_RESULT_BYTES = 32 * 1024 * 1024
MAX_RUN_BYTES = 256 * 1024 * 1024
ENGINE_TIMEOUT_SECONDS = 120
REQUEST_TIMEOUT_SECONDS = 10
SIMULATION_DEFAULTS = {
    "seed": 42,
    "rounds": 24,
    "order_latency_ns": 500,
    "feed_latency_ns": 800,
    "report_latency_ns": 700,
    "fault": "all",
    "max_position": 20,
    "quote_quantity": 5,
    "strategy": "inventory_skew",
    "half_spread_ticks": 3,
    "drawdown_limit_ticks": 0,
}
EXPERIMENT_DEFAULTS = {"events": 20_000, "seed": 42, "repetitions": 5}
RESULT_FILES = {
    "simulation": "run.json",
    "protocol": "protocol.json",
    "protocol-demo": "protocol.json",
    "experiment": "experiments.json",
    "analytics": "analytics.json",
    "study": "study.json",
}


class APIError(Exception):
    def __init__(self, status, code, message):
        super().__init__(message)
        self.status, self.code = status, code


def _integer(config, key, low, high):
    if type(config[key]) is not int or not low <= config[key] <= high:
        raise ValueError(f"{key} must be an integer in [{low}, {high}]")


def _config(value, defaults):
    if not isinstance(value, dict):
        raise ValueError("request must be a JSON object")
    if set(value) - defaults.keys():
        raise ValueError("unknown config field")
    return defaults | value


def validate_simulation(value):
    config = _config(value, SIMULATION_DEFAULTS)
    _integer(config, "seed", 0, 2**32 - 1)
    _integer(config, "rounds", 2, 100)
    for key in ("order_latency_ns", "feed_latency_ns", "report_latency_ns"):
        _integer(config, key, 0, 1_000_000)
    _integer(config, "max_position", 1, 1000)
    _integer(config, "quote_quantity", 1, 100)
    _integer(config, "half_spread_ticks", 1, 10)
    _integer(config, "drawdown_limit_ticks", 0, 1_000_000)
    if type(config['strategy']) is not str or config['strategy'] not in ('inventory_skew', 'midpoint', 'microprice'):
        raise ValueError('strategy must be inventory_skew, midpoint, or microprice')
    if config["quote_quantity"] > config["max_position"]:
        raise ValueError("quote_quantity must not exceed max_position")
    if type(config["fault"]) is not str or config["fault"] not in (
        "none", "gap", "disconnect", "duplicate", "all"
    ):
        raise ValueError("fault must be none, gap, disconnect, duplicate, or all")
    return config


def validate_experiment(value):
    config = _config(value, EXPERIMENT_DEFAULTS)
    _integer(config, "events", 1, 2_000_000)
    _integer(config, "seed", 0, 2**32 - 1)
    _integer(config, "repetitions", 5, 20)
    if config["events"] * config["repetitions"] > 10_000_000:
        raise ValueError("events * repetitions must not exceed 10000000")
    return config


def _no_constant(value):
    raise ValueError("JSON numbers must be finite")


def _finite_float(value):
    result = float(value)
    if not math.isfinite(result):
        raise ValueError("JSON numbers must be finite")
    return result


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError("duplicate JSON field")
        result[key] = value
    return result


def parse_json(raw):
    return json.loads(
        raw.decode("utf-8"), parse_constant=_no_constant, parse_float=_finite_float,
        object_pairs_hook=_unique_object,
    )


def _inside(path, root):
    resolved = path.resolve()
    if not resolved.is_relative_to(root.resolve()):
        raise APIError(403, "unsafe_path", "path is outside its allowed directory")
    return resolved


def _write_json(path, value):
    temporary = path.with_name(f".{path.name}.{uuid.uuid4()}.tmp")
    try:
        with temporary.open("x", encoding="utf-8", newline="\n") as output:
            json.dump(value, output, allow_nan=False, separators=(",", ":"))
            output.write("\n")
        os.replace(temporary, path)
    finally:
        temporary.unlink(missing_ok=True)


def _read_json(path, limit=MAX_RESULT_BYTES):
    with path.open("rb") as source:
        raw = source.read(limit + 1)
    if len(raw) > limit:
        raise ValueError("engine result exceeds the size limit")
    value = parse_json(raw)
    if not isinstance(value, dict):
        raise ValueError("engine result must be a JSON object")
    return value


def _valid_id(value):
    try:
        parsed = uuid.UUID(value)
        return parsed.version == 4 and str(parsed) == value
    except (ValueError, AttributeError):
        return False


class LabState:
    def __init__(self, root=PROJECT_ROOT, runner=None):
        self.root = Path(root).resolve()
        self.dist = self.root / "ui" / "dist"
        self.runs = _inside(self.root / "reports" / "runs", self.root)
        self.runs.mkdir(parents=True, exist_ok=True)
        self.binary = self.root / "build" / "release" / ("trading_lab.exe" if os.name == "nt" else "trading_lab")
        self.runner = runner or subprocess.run
        self.job_lock = threading.Lock()

    def ready(self):
        try:
            return _inside(self.binary, self.root).is_file()
        except APIError:
            return False

    @contextmanager
    def job(self):
        if not self.job_lock.acquire(blocking=False):
            raise APIError(429, "busy", "another local job is running; retry after it completes")
        try:
            yield
        finally:
            self.job_lock.release()

    def catalog(self):
        rows = []
        for directory in self.runs.iterdir():
            if not _valid_id(directory.name) or not directory.is_dir() or directory.is_symlink():
                continue
            try:
                row = _read_json(_inside(directory / "metadata.json", self.runs), MAX_JSON_BYTES)
                if (row.get("managed_by") != MANAGED_BY or row.get("id") != directory.name
                        or row.get("mode") not in RESULT_FILES
                        or not isinstance(row.get("created_at"), str)):
                    continue
                rows.append(row)
            except (OSError, ValueError, APIError, RecursionError):
                continue
        return sorted(rows, key=lambda row: row["created_at"], reverse=True)

    def public_catalog(self):
        fields = ("id", "created_at", "mode", "seed", "event_count", "status", "summary")
        return [{key: row.get(key) for key in fields} for row in self.catalog()]

    def run_directory(self, run_id):
        if not _valid_id(run_id):
            raise APIError(404, "not_found", "run not found")
        for row in self.catalog():
            if row["id"] == run_id and row["mode"] == "simulation" and row["status"] == "completed":
                return _inside(self.runs / run_id, self.runs)
        raise APIError(404, "not_found", "completed simulation run not found")

    def result(self, directory, filename):
        try:
            limit = MAX_RUN_BYTES if filename == "run.json" else MAX_RESULT_BYTES
            return _read_json(_inside(directory / filename, directory), limit)
        except (OSError, ValueError, RecursionError) as error:
            raise APIError(502, "invalid_engine_output", f"missing or invalid {filename}") from error

    def cached(self, modes):
        for row in self.catalog():
            if row["mode"] in modes and row["status"] == "completed":
                return self.result(self.runs / row["id"], RESULT_FILES[row["mode"]])
        return None

    def engine(self, arguments, directory):
        binary = _inside(self.binary, self.root)
        if not binary.is_file():
            raise APIError(503, "engine_unavailable", "build the release trading_lab binary first")
        try:
            # The fixed trusted binary receives an argument list, never shell text.
            with (directory / "engine.stdout.log").open("ab") as stdout, (directory / "engine.stderr.log").open("ab") as stderr:
                result = self.runner(
                    [str(binary), *map(str, arguments)], cwd=str(self.root),
                    stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                    timeout=ENGINE_TIMEOUT_SECONDS, shell=False,
                    creationflags=subprocess.CREATE_NO_WINDOW if os.name == "nt" else 0,
                )
        except subprocess.TimeoutExpired as error:
            raise APIError(504, "engine_timeout", "engine exceeded the 120 second limit") from error
        except OSError as error:
            raise APIError(503, "engine_unavailable", "release trading_lab binary could not be started") from error
        if result.returncode:
            raise APIError(502, "engine_failed", "engine rejected the job; inspect its local stderr log")

    def perform(self, mode, config, action):
        run_id = str(uuid.uuid4())
        directory = _inside(self.runs / run_id, self.runs)
        directory.mkdir(exist_ok=False)
        row = {
            "managed_by": MANAGED_BY, "id": run_id,
            "created_at": datetime.now(timezone.utc).isoformat(), "mode": mode,
            "seed": config.get("seed", 0), "event_count": config.get("events", config.get("paths", 0)),
            "status": "running", "summary": {},
        }
        _write_json(directory / "config.json", config)
        _write_json(directory / "metadata.json", row)
        try:
            result = action(directory, run_id)
            _write_json(_inside(directory / RESULT_FILES[mode], directory), result)
            row["status"] = "completed"
            row["summary"] = result.get("summary", {})
            if type(result.get("event_count")) is int:
                row["event_count"] = result["event_count"]
            elif isinstance(result.get("events"), list):
                row["event_count"] = len(result["events"])
            return result
        except Exception as error:
            row["status"] = "failed"
            row["summary"] = {"error": error.code if isinstance(error, APIError) else "job_failed"}
            raise
        finally:
            _write_json(directory / "metadata.json", row)

    def simulate(self, value):
        config = validate_simulation(value)
        with self.job():
            return self._simulate(config)

    def _simulate(self, config):
        def action(directory, run_id):
            self.engine(["simulate", "--config", directory / "config.json", "--out", directory], directory)
            result = self.result(directory, "run.json")
            result["run_id"] = run_id
            return result

        return self.perform("simulation", config, action)

    def run_risk(self, run_id, value):
        costs = validate_costs(value)
        with self.job():
            return analyze_run(self.result(self.run_directory(run_id), 'run.json'), costs)

    def study(self, value):
        if not isinstance(value, dict) or set(value) - {'config', 'sweep', 'seed_count'}:
            raise ValueError('study accepts config, sweep and seed_count')
        config = validate_simulation(value.get('config', {}))
        if config['rounds'] > 24:
            raise ValueError('studies are limited to 24 rounds per run')
        sweep = value.get('sweep', 'strategy')
        if type(sweep) is not str or sweep not in ('strategy', 'latency', 'fault'):
            raise ValueError('sweep must be strategy, latency or fault')
        count = value.get('seed_count', 3)
        if type(count) is not int or not 1 <= count <= 3:
            raise ValueError('seed_count must be an integer in [1, 3]')
        variants = [(name, {'strategy': name}) for name in ('inventory_skew', 'midpoint', 'microprice')]
        if sweep == 'latency':
            variants = [('baseline', {}), ('feed_delay', {'feed_latency_ns': min(1_000_000, max(1, config['feed_latency_ns']) * 100)}),
                        ('report_delay', {'report_latency_ns': min(1_000_000, max(1, config['report_latency_ns']) * 100)})]
        elif sweep == 'fault':
            variants = [('fault_none', {'fault': 'none'}), ('fault_gap', {'fault': 'gap'}),
                        ('fault_disconnect', {'fault': 'disconnect'}), ('fault_duplicate', {'fault': 'duplicate'})]
        with self.job():
            def action(directory, study_id):
                rows = []
                for offset in range(count):
                    seed = (config['seed'] + offset) % (2**32)
                    baseline = None
                    for name, changes in variants:
                        run = self._simulate(config | changes | {'seed': seed})
                        risk = analyze_run(run)['summary']
                        if not risk['trace_verified'] or not risk['recovery_verified'] or risk['exposure_violations']:
                            raise APIError(502, 'study_validation_failed', 'scenario did not pass correctness gates')
                        if baseline is None:
                            baseline = risk['net_pnl_ticks']
                        rows.append({'variant': name, 'seed': seed, 'run_id': run['run_id'],
                                     'config': run['config'], **risk,
                                     'paired_pnl_delta_ticks': None if baseline is None or risk['net_pnl_ticks'] is None else risk['net_pnl_ticks'] - baseline})
                aggregates = []
                for name, _ in variants:
                    group = [row for row in rows if row['variant'] == name]
                    pnl = [row['net_pnl_ticks'] for row in group if row['net_pnl_ticks'] is not None]
                    aggregates.append({'variant': name, 'runs': len(group),
                        'median_pnl_ticks': statistics.median(pnl) if pnl else None,
                        'min_pnl_ticks': min(pnl) if pnl else None, 'max_pnl_ticks': max(pnl) if pnl else None,
                        'median_drawdown_ticks': statistics.median(row['max_drawdown_ticks'] for row in group),
                        'max_exposure': max(row['max_worst_case_exposure'] for row in group)})
                return {'schema_version': 1, 'mode': 'scenario_study', 'study_id': study_id,
                        'config': {'base': config, 'sweep': sweep, 'seed_count': count},
                        'rows': rows, 'aggregates': aggregates,
                        'summary': {'runs': len(rows), 'all_verified': True},
                        'notes': ['Paired seeds share the same preplanned external order sequence; strategy, delivery, or fault outcomes can change.',
                                  'Latency scenarios can also stretch the simulator round duration. This is a scenario stress test, not an isolated latency experiment.',
                                  'Fault scenarios compare clean delivery, a sequence gap, a disconnect, and duplicate delivery; replay and recovery checks gate each child run.',
                                  'Small synthetic samples, zero fees and open inventory do not validate alpha or profitability. Every child run remains available for replay.']}
            return self.perform('study', {'seed': config['seed'], 'config': config, 'sweep': sweep, 'seed_count': count}, action)

    def replay(self, run_id):
        with self.job():
            directory = self.run_directory(run_id)
            self.engine(["recover", "--input", directory], directory)
            result = self.result(directory, "recovery.json")
            if (type(result.get("verified")) is not bool
                    or type(result.get("events")) is not int or result["events"] < 0
                    or type(result.get("snapshot_event")) is not int or result["snapshot_event"] < 0
                    or not isinstance(result.get("detail"), str)):
                raise APIError(502, "invalid_engine_output", "invalid recovery.json schema")
            return result

    def protocol_demo(self):
        cached = self.cached({"protocol", "protocol-demo"})
        if cached is not None:
            return cached
        with self.job():
            cached = self.cached({"protocol", "protocol-demo"})
            if cached is not None:
                return cached

            def action(directory, run_id):
                self.engine(["protocol-demo", "--out", directory], directory)
                return self.result(directory, "protocol.json")

            return self.perform("protocol-demo", {}, action)

    def protocol_upload(self, value):
        if not isinstance(value, dict) or set(value) != {"filename", "base64"}:
            raise ValueError("upload requires exactly filename and base64")
        filename, encoded = value["filename"], value["base64"]
        if not isinstance(filename, str) or not 1 <= len(filename) <= 255 or any(ord(c) < 32 for c in filename):
            raise ValueError("filename must contain 1 to 255 printable characters")
        if not isinstance(encoded, str) or not 0 < len(encoded) <= 4 * ((MAX_UPLOAD_BYTES + 2) // 3):
            raise APIError(413, "upload_too_large", "ITCH upload must contain 1 to 4194304 decoded bytes")
        try:
            payload = base64.b64decode(encoded, validate=True)
        except (binascii.Error, ValueError) as error:
            raise ValueError("base64 must use strict standard base64 encoding") from error
        if not 0 < len(payload) <= MAX_UPLOAD_BYTES:
            raise APIError(413, "upload_too_large", "ITCH upload must contain 1 to 4194304 decoded bytes")
        with self.job():
            def action(directory, run_id):
                upload = directory / f"upload-{uuid.uuid4()}.itch"
                upload.write_bytes(payload)
                self.engine(["protocol", "--input", upload, "--out", directory], directory)
                return self.result(directory, "protocol.json")

            # The supplied filename is a label only and is never a filesystem path.
            return self.perform("protocol", {"filename": filename, "bytes": len(payload)}, action)

    def experiment(self, value):
        config = validate_experiment(value)
        with self.job():
            def action(directory, run_id):
                self.engine([
                    "experiment", "--events", config["events"], "--seed", config["seed"],
                    "--repetitions", config["repetitions"], "--out", directory,
                ], directory)
                return self.result(directory, "experiments.json")

            return self.perform("experiment", config, action)

    def analytics(self, value):
        config = validate_analytics(value)
        with self.job():
            return self.perform("analytics", config, lambda directory, run_id: run_analytics(config))


class LabHTTPServer(ThreadingHTTPServer):
    daemon_threads = True
    allow_reuse_address = False
    request_queue_size = 16

    def __init__(self, address, state):
        if address[0] != "127.0.0.1":
            raise ValueError("the API must bind to 127.0.0.1")
        self.state = state
        self.slots = threading.BoundedSemaphore(16)
        super().__init__(address, LabHandler)

    def process_request(self, request, client_address):
        if not self.slots.acquire(blocking=False):
            self.shutdown_request(request)
            return
        try:
            super().process_request(request, client_address)
        except Exception:
            self.slots.release()
            raise

    def process_request_thread(self, request, client_address):
        try:
            super().process_request_thread(request, client_address)
        finally:
            self.slots.release()


class LabHandler(BaseHTTPRequestHandler):
    server_version = "QuantLab/" + VERSION
    sys_version = ""
    protocol_version = "HTTP/1.0"

    def setup(self):
        super().setup()
        self.connection.settimeout(REQUEST_TIMEOUT_SECONDS)
        self.body_consumed = False

    def _headers(self, status, content_type, length):
        self.send_response(status)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(length))
        self.send_header("Connection", "close")
        self.send_header("Cache-Control", "no-store")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("X-Frame-Options", "DENY")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")
        self.send_header("Content-Security-Policy", "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; connect-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'self'")
        if status == 429:
            self.send_header("Retry-After", "1")
        self.end_headers()
        self.close_connection = True

    def _json(self, status, value):
        body = json.dumps(value, allow_nan=False, separators=(",", ":")).encode("utf-8")
        self._headers(status, "application/json; charset=utf-8", len(body))
        if self.command != "HEAD":
            self.wfile.write(body)
        if status >= 400:
            self._finish_rejection()

    def _finish_rejection(self):
        # A close with unread POST bytes can reset the response on Windows.
        # Send the response's FIN first, then briefly drain only a small body.
        try:
            self.wfile.flush()
            self.connection.shutdown(socket.SHUT_WR)
            length = getattr(self, "headers", {}).get("Content-Length", "0")
            if not self.body_consumed and re.fullmatch(r"[0-9]{1,10}", length):
                length = int(length)
                if 0 < length <= MAX_JSON_BYTES:
                    self.connection.settimeout(0.1)
                    self.rfile.read(length)
        except OSError:
            pass

    def send_error(self, code, message=None, explain=None):
        self._json(code, {"error": "HTTP request rejected", "code": "http_error"})

    def _security(self):
        hosts = self.headers.get_all("Host", [])
        port = self.server.server_port
        if len(hosts) != 1 or hosts[0] not in {f"127.0.0.1:{port}", f"localhost:{port}"}:
            raise APIError(403, "invalid_host", "Host must identify this loopback server and port")
        origins = self.headers.get_all("Origin", [])
        if origins and (len(origins) != 1 or origins[0] != f"http://{hosts[0]}"):
            raise APIError(403, "invalid_origin", "Origin must match this server exactly")
        fetch_sites = self.headers.get_all("Sec-Fetch-Site", [])
        if fetch_sites and (len(fetch_sites) != 1 or fetch_sites[0] not in {"same-origin", "none"}):
            raise APIError(403, "cross_site_request", "cross-site requests are not accepted")
        if self.headers.get_all("Transfer-Encoding"):
            raise APIError(400, "invalid_framing", "Transfer-Encoding is not supported")
        lengths = self.headers.get_all("Content-Length", [])
        if len(lengths) > 1 or (lengths and re.fullmatch(r"[0-9]{1,10}", lengths[0]) is None):
            raise APIError(400, "invalid_framing", "invalid Content-Length")
        if self.command in ("GET", "HEAD") and lengths and int(lengths[0]) != 0:
            raise APIError(400, "invalid_framing", "GET and HEAD must not contain a body")
        if self.headers.get_all("Content-Encoding") or self.headers.get_all("Expect"):
            raise APIError(400, "invalid_framing", "encoded or expect-continue requests are not supported")

    def _path(self):
        if not self.path.startswith("/") or self.path.startswith("//") or "#" in self.path:
            raise APIError(400, "invalid_path", "invalid request path")
        try:
            path = unquote(urlsplit(self.path).path, errors="strict")
        except (ValueError, UnicodeError) as error:
            raise APIError(400, "invalid_path", "invalid request path") from error
        if path.startswith("//") or any(c in path for c in '\\:\x00<>"|?*') or any(ord(c) < 32 for c in path):
            raise APIError(403, "unsafe_path", "path is not allowed")
        for part in path.split("/"):
            if part in (".", "..") or (part and part[-1] in " .") or re.fullmatch(r"(?i)(con|prn|aux|nul|com[1-9]|lpt[1-9])(\..*)?", part):
                raise APIError(403, "unsafe_path", "path is not allowed")
        return path

    def _body(self, path):
        content_types = self.headers.get_all("Content-Type", [])
        if len(content_types) != 1 or content_types[0].split(";", 1)[0].strip().lower() != "application/json":
            raise APIError(415, "unsupported_media_type", "Content-Type must be application/json")
        lengths = self.headers.get_all("Content-Length", [])
        if not lengths:
            raise APIError(411, "length_required", "Content-Length is required")
        length = int(lengths[0])
        limit = MAX_UPLOAD_JSON_BYTES if path == "/api/protocol" else MAX_JSON_BYTES
        if length > limit:
            raise APIError(413, "request_too_large", "request exceeds the body size limit")
        if length == 0:
            raise ValueError("request body must be a JSON object")
        raw = self.rfile.read(length)
        self.body_consumed = True
        if len(raw) != length:
            raise ValueError("request body is incomplete")
        value = parse_json(raw)
        if not isinstance(value, dict):
            raise ValueError("request body must be a JSON object")
        return value

    def _static(self, path):
        dist = _inside(self.server.state.dist, self.server.state.root)
        target = _inside(dist / path.lstrip("/"), dist)
        if not target.is_file():
            if Path(path).suffix:
                raise APIError(404, "not_found", "asset not found")
            target = _inside(dist / "index.html", dist)
        if not target.is_file():
            raise APIError(503, "ui_unavailable", "build ui/dist to serve the local interface")
        with target.open("rb") as source:
            self._headers(200, mimetypes.guess_type(target.name)[0] or "application/octet-stream", os.fstat(source.fileno()).st_size)
            if self.command != "HEAD":
                while chunk := source.read(64 * 1024):
                    self.wfile.write(chunk)

    def _dispatch(self):
        self._security()
        path = self._path()
        state = self.server.state
        if self.command in ("GET", "HEAD") and not (path == "/api" or path.startswith("/api/")):
            self._static(path)
            return
        if self.command == "GET":
            if path == "/api/health":
                result = {"ready": state.ready(), "version": VERSION}
            elif path == "/api/runs":
                result = {"runs": state.public_catalog()}
            elif match := re.fullmatch(r"/api/runs/([^/]+)", path):
                result = state.result(state.run_directory(match[1]), "run.json")
            elif path == "/api/protocol":
                result = state.protocol_demo()
            elif path in ("/api/experiments", "/api/analytics", "/api/studies"):
                cached = state.cached({{'/api/experiments': 'experiment', '/api/analytics': 'analytics', '/api/studies': 'study'}[path]})
                result = {"available": False} if cached is None else {**cached, "available": True}
            else:
                raise APIError(404, "not_found", "API route not found")
        elif self.command == "POST":
            value = self._body(path)
            if path == "/api/runs":
                result = state.simulate(value)
            elif match := re.fullmatch(r"/api/runs/([^/]+)/risk", path):
                result = state.run_risk(match[1], value)
            elif path == '/api/studies':
                result = state.study(value)
            elif match := re.fullmatch(r"/api/runs/([^/]+)/replay", path):
                if value:
                    raise ValueError("replay accepts an empty JSON object")
                result = state.replay(match[1])
            elif path == "/api/protocol":
                result = state.protocol_upload(value)
            elif path == "/api/experiments":
                result = state.experiment(value)
            elif path == "/api/analytics":
                result = state.analytics(value)
            else:
                raise APIError(404, "not_found", "API route not found")
        else:
            raise APIError(405, "method_not_allowed", "method is not supported")
        self._json(200, result)

    def _handle(self):
        try:
            self._dispatch()
        except APIError as error:
            self._json(error.status, {"error": str(error), "code": error.code})
        except (ValueError, UnicodeError, RecursionError) as error:
            self._json(400, {"error": "invalid JSON or configuration" if isinstance(error, (UnicodeError, RecursionError)) else str(error), "code": "invalid_request"})
        except (TimeoutError, socket.timeout):
            self._json(408, {"error": "request body timed out", "code": "request_timeout"})
        except (BrokenPipeError, ConnectionResetError, ConnectionAbortedError):
            pass
        except Exception:
            self.log_error("internal error while handling local request")
            self._json(500, {"error": "local server could not complete the request", "code": "internal_error"})

    do_GET = _handle
    do_HEAD = _handle
    do_POST = _handle
    do_OPTIONS = _handle
    do_PUT = _handle
    do_DELETE = _handle
    do_PATCH = _handle


def main():
    parser = argparse.ArgumentParser(description="Serve the offline laboratory on 127.0.0.1 only")
    parser.add_argument("--port", type=int, default=8765)
    args = parser.parse_args()
    if not 1024 <= args.port <= 65535:
        parser.error("--port must be between 1024 and 65535")
    state = LabState()
    try:
        server = LabHTTPServer(("127.0.0.1", args.port), state)
    except OSError:
        parser.exit(1, "Loopback port is unavailable; choose another --port.\n")
    print(f"Offline laboratory: http://127.0.0.1:{args.port}", flush=True)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
