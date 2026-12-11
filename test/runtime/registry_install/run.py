#!/usr/bin/env python3
"""Exercise registry library installation with a local registry and Git repo."""
import http.server
import json
import os
from pathlib import Path
import subprocess
import tempfile
import threading

compiler = Path(__file__).resolve().parents[3] / "bin/aflat"

with tempfile.TemporaryDirectory(prefix="aflat-registry-install-") as tmp:
    root = Path(tmp)
    repo = root / "library"
    (repo / "src").mkdir(parents=True)
    (repo / "src/mod.af").write_text("export fn value() -> int { return 1; };\n")
    (repo / "src/main.af").write_text("fn main() -> int { return 0; };\n")
    (repo / "aflat.cfg").write_text('[package]\nkind = "lib"\n[dependencies]\nlib = "./src/mod.af"\n')
    def git(*args):
        return subprocess.check_output(["git", "-C", str(repo), *args], text=True).strip()
    git("init", "-q")
    git("add", ".")
    git("-c", "user.name=test", "-c", "user.email=test@example.com", "commit", "-qm", "initial")
    commit = git("rev-parse", "HEAD")

    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args):
            pass

        def do_GET(self):
            if self.path.endswith("/versions"):
                body = [{"version": v, "aflatVersion": "*", "commit": commit}
                        for v in ("1.2.3", "2.0.0")]
            else:
                body = {"repositoryUrl": str(repo)}
            self.send_response(200)
            self.end_headers()
            self.wfile.write(json.dumps(body).encode())

    server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    env = dict(os.environ, AFLAT_REGISTRY_URL=f"http://127.0.0.1:{server.server_port}")
    try:
        for name, args, expected in (
            ("latest", [], '^2.0.0'),
            ("range", ['^1.0.0'], '^1.0.0'),
            ("exact", ['1.2.3'], '1.2.3'),
        ):
            project = root / name
            project.mkdir()
            (project / "aflat.cfg").write_text("[dependencies]\n")
            trace = project / "git-trace"
            env["GIT_TRACE"] = str(trace)
            subprocess.run([str(compiler), "install", "example", *args], cwd=project,
                           env=env, check=True)
            config = (project / "aflat.cfg").read_text()
            assert f'version = "{expected}"' in config, config
            assert (project / "src/example/mod.af").exists()
            assert trace.read_text().count("built-in: git clone") == 1
        print("Registry library installs retain compatible and explicit requirements")
    finally:
        server.shutdown()
        thread.join()
