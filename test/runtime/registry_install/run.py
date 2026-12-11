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
            if self.path in ("/api/packages/missing", "/api/packages/missing/versions"):
                self.send_response(404)
                self.end_headers()
                self.wfile.write(b'{"error":"package not found"}')
                return
            if self.path == "/api/packages/empty/versions":
                body = []
            elif self.path.endswith("/versions"):
                body = [{"version": v, "aflatVersion": "*", "commit": commit}
                        for v in ("1.2.3", "2.0.0")]
                body += [{"version": "10.0.0", "aflatVersion": "9999.0.0", "commit": commit}]
            else:
                body = {"id": "package-id", "name": "example",
                        "repositoryUrl": str(repo), "description": "Example library",
                        "ownerUserId": "library-owner"}
            self.send_response(200)
            self.end_headers()
            self.wfile.write(json.dumps(body).encode())

    server = http.server.HTTPServer(("127.0.0.1", 0), Handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    env = dict(os.environ, AFLAT_REGISTRY_URL=f"http://127.0.0.1:{server.server_port}")
    try:
        listing = subprocess.run([str(compiler), "versions", "example"], cwd=root,
                                 env=env, text=True, capture_output=True, check=True).stdout
        assert "Package: example" in listing
        assert "Description: Example library" in listing
        assert f"Repository: {repo}" in listing
        assert "Owner: library-owner" in listing and "Package ID: package-id" in listing
        assert listing.count(f"Commit: {commit}") == 3
        assert listing.index("10.0.0  incompatible") < listing.index("2.0.0  compatible")
        assert listing.index("2.0.0  compatible") < listing.index("1.2.3  compatible")
        empty = subprocess.run([str(compiler), "versions", "empty"], cwd=root,
                               env=env, text=True, capture_output=True, check=True)
        assert "No published versions" in empty.stdout
        assert "Description: Example library" in empty.stdout
        missing = subprocess.run([str(compiler), "versions", "missing"], cwd=root,
                                 env=env, text=True, capture_output=True)
        assert missing.returncode != 0 and "404" in missing.stderr
        usage = subprocess.run([str(compiler), "versions"], cwd=root,
                               env=env, text=True, capture_output=True)
        assert usage.returncode != 0 and "Usage:" in usage.stderr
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
