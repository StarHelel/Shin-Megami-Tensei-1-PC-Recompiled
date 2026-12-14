import http.server, os, re, sys, urllib.parse
OUT = sys.argv[1]
class H(http.server.BaseHTTPRequestHandler):
    def _cors(self):
        self.send_header("Access-Control-Allow-Origin", "https://megatenwiki.com")
        self.send_header("Access-Control-Allow-Methods", "POST, OPTIONS")
        self.send_header("Access-Control-Allow-Headers", "*")
        self.send_header("Access-Control-Allow-Private-Network", "true")
    def do_OPTIONS(self):
        self.send_response(204); self._cors(); self.end_headers()
    def do_POST(self):
        q = urllib.parse.parse_qs(urllib.parse.urlparse(self.path).query)
        name = re.sub(r"[^A-Za-z0-9_.()'+-]", "_", q.get("name", ["x"])[0])[:150]
        sub = re.sub(r"[^a-z]", "", q.get("dir", ["misc"])[0])[:20]
        n = int(self.headers.get("Content-Length", 0))
        if n > 40_000_000 or not name.lower().endswith((".png", ".gif", ".jpg", ".jpeg", ".webp")):
            self.send_response(400); self._cors(); self.end_headers(); return
        data = self.rfile.read(n)
        os.makedirs(os.path.join(OUT, sub), exist_ok=True)
        with open(os.path.join(OUT, sub, name), "wb") as f: f.write(data)
        self.send_response(200); self._cors(); self.end_headers()
    def log_message(self, *a): pass
http.server.ThreadingHTTPServer(("127.0.0.1", 8766), H).serve_forever()
