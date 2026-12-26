"""Zero-dependency local HTTP + Server-Sent Events (SSE) server for live test reports."""

import os
import json
import queue
import threading
import http.server
import urllib.parse

class SSEBroadcaster:
    """Manages active SSE connections and replays prior events to late-joining clients."""

    def __init__(self):
        self._lock = threading.Lock()
        self._clients = set()
        self._history = []
        self._closed = False

    def add_client(self):
        q = queue.Queue(maxsize=2000)
        with self._lock:
            for item in self._history:
                try:
                    q.put_nowait(item)
                except queue.Full:
                    break
            if self._closed:
                try:
                    q.put_nowait(None)
                except queue.Full:
                    pass
            else:
                self._clients.add(q)
        return q

    def remove_client(self, q):
        with self._lock:
            self._clients.discard(q)

    def broadcast(self, data):
        with self._lock:
            self._history.append(data)
            for q in list(self._clients):
                try:
                    q.put_nowait(data)
                except queue.Full:
                    pass

    def close_all(self):
        with self._lock:
            self._closed = True
            for q in list(self._clients):
                try:
                    q.put_nowait(None)
                except queue.Full:
                    pass
            self._clients.clear()

class LiveTestRequestHandler(http.server.BaseHTTPRequestHandler):
    """HTTP request handler for the live test report, SSE stream, and test images."""

    def log_message(self, format, *args):
        # Silence access logs to keep terminal output clean
        pass

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        path = parsed.path

        if path in ("/", "/index.html", "/report.html"):
            html_str = self.server.html_provider()
            encoded = html_str.encode("utf-8")
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Content-Length", str(len(encoded)))
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.write(encoded)
            return

        if path == "/events":
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-cache")
            self.send_header("Connection", "keep-alive")
            self.send_header("Access-Control-Allow-Origin", "*")
            self.end_headers()

            q = self.server.broadcaster.add_client()
            try:
                self.wfile.write(b": connected\n\n")
                self.wfile.flush()
                while True:
                    try:
                        msg = q.get(timeout=1.0)
                        if msg is None:
                            break
                        payload = f"data: {json.dumps(msg)}\n\n".encode("utf-8")
                        self.wfile.write(payload)
                        self.wfile.flush()
                        if isinstance(msg, dict) and msg.get("type") == "finished":
                            break
                    except queue.Empty:
                        self.wfile.write(b": ping\n\n")
                        self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError, OSError):
                pass
            finally:
                self.server.broadcaster.remove_client(q)
                self.close_connection = True
            return

        if path == "/results.json":
            full_path = os.path.abspath(os.path.join(self.server.runs_dir, "results.json"))
            if os.path.isfile(full_path):
                self._serve_file(full_path)
                return

        if path.startswith("/runs/"):
            rel_path = urllib.parse.unquote(path[len("/runs/"):])
            runs_root = os.path.abspath(self.server.runs_dir)
            full_path = os.path.abspath(os.path.join(runs_root, rel_path))
            if os.path.commonpath([full_path, runs_root]) == runs_root and os.path.isfile(full_path):
                self._serve_file(full_path)
                return

        if path.startswith("/Tests/"):
            rel_path = urllib.parse.unquote(path[len("/Tests/"):])
            tests_root = os.path.abspath(os.path.join(self.server.git_root, "Tests"))
            full_path = os.path.abspath(os.path.join(tests_root, rel_path))
            if os.path.commonpath([full_path, tests_root]) == tests_root and os.path.isfile(full_path):
                self._serve_file(full_path)
                return

        self.send_error(404, "Not Found")

    def _serve_file(self, full_path):
        content_type = "application/octet-stream"
        if full_path.endswith(".png"):
            content_type = "image/png"
        elif full_path.endswith(".html"):
            content_type = "text/html; charset=utf-8"
        elif full_path.endswith(".json"):
            content_type = "application/json"
        elif full_path.endswith(".md") or full_path.endswith(".txt"):
            content_type = "text/plain; charset=utf-8"

        try:
            with open(full_path, "rb") as f:
                data = f.read()
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", "no-cache")
            self.end_headers()
            self.wfile.write(data)
        except Exception:
            self.send_error(500, "Error reading file")

class _LiveHTTPServer(http.server.ThreadingHTTPServer):
    request_queue_size = 128
    daemon_threads = True
    allow_reuse_address = True


def start_live_server(runs_dir, git_root, html_provider):
    """Start an ephemeral local HTTP server on an unoccupied port."""
    broadcaster = SSEBroadcaster()
    server = _LiveHTTPServer(("127.0.0.1", 0), LiveTestRequestHandler)
    server.broadcaster = broadcaster
    server.runs_dir = runs_dir
    server.git_root = git_root
    server.html_provider = html_provider

    port = server.server_address[1]
    server_thread = threading.Thread(target=server.serve_forever, daemon=True)
    server_thread.start()
    return server, port, broadcaster
