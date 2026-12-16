"""Stands in for Ollama. A file called `see` says what the next photo shows.

"target" matches any quest, because the real prompt no longer says which word is wanted.
"slow" does the same after a pause. Anything else is taken as the name of the only object in the photo.
Writes the size and top left colour of the picture it was given to `got`, next to `see`.
"""
import base64
import io
import json
import sys
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

from PIL import Image

WORDS = json.loads((Path(__file__).resolve().parents[3] / "backend/app/words.json").read_text(encoding="utf-8"))
EVERYTHING = [w["id"] for w in WORDS]


class Handler(BaseHTTPRequestHandler):
    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        reply = {}
        if self.path == "/api/chat":
            see = Path(sys.argv[2]).read_text().strip()
            picture = Image.open(io.BytesIO(base64.b64decode(body["messages"][0]["images"][0]))).convert("RGB")
            corner = tuple(v > 128 for v in picture.getpixel((10, 10)))
            colour = {(1, 0, 0): "red", (0, 1, 0): "green", (0, 0, 1): "blue", (1, 1, 0): "yellow"}.get(corner, "?")
            Path(sys.argv[2]).with_name("got").write_text(f"{picture.width}x{picture.height} {colour}")
            time.sleep(2 if see == "slow" else 0.1)
            hit = see in ("target", "slow")
            answer = {"main_object": "a bit of everything" if hit else see, "objects": EVERYTHING if hit else [see]}
            reply = {"message": {"content": json.dumps(answer)}}
        data = json.dumps(reply).encode()
        self.send_response(200)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        try:
            self.wfile.write(data)
        except BrokenPipeError:
            pass

    def log_message(self, *args):
        pass


ThreadingHTTPServer(("127.0.0.1", int(sys.argv[1])), Handler).serve_forever()
