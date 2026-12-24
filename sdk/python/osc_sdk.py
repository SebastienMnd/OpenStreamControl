"""OpenStream Control — Zero-dependency Python SDK (JSON-RPC 2.0 over stdio)."""
import json
import sys
import threading


class OscPlugin:
    def __init__(self):
        self.settings = {}
        self.tiles = []
        self.running = True
        self._write_lock = threading.Lock()
        self._on_init = None
        self._on_config = None
        self._on_action = None
        self._on_encoder = None

    def on_init(self, fn):
        self._on_init = fn
        return fn

    def on_config(self, fn):
        self._on_config = fn
        return fn

    def on_action(self, fn):
        self._on_action = fn
        return fn

    def on_encoder(self, fn):
        self._on_encoder = fn
        return fn

    def _send(self, method, params):
        payload = json.dumps({"jsonrpc": "2.0", "method": method, "params": params}, ensure_ascii=False)
        with self._write_lock:
            sys.stdout.write(payload + "\n")
            sys.stdout.flush()

    def update_tile(self, tile_uid, title="", value="--", subtitle="", badge="", accent="", progress=-1.0):
        self._send("osc.tile.update", {
            "tileUid": tile_uid,
            "title": title,
            "value": value,
            "subtitle": subtitle,
            "badge": badge,
            "accent": accent,
            "progress": float(progress),
        })

    def log(self, level, message):
        self._send("osc.log", {"level": level, "message": str(message)})

    def run(self):
        for raw_line in sys.stdin:
            line = raw_line.strip()
            if not line:
                continue
            try:
                msg = json.loads(line)
            except Exception:
                continue
            method = msg.get("method", "")
            params = msg.get("params") or {}

            if method == "osc.init":
                self.settings = params.get("settings") or {}
                self.tiles = params.get("tiles") or []
                if self._on_init:
                    self._on_init(self.settings, self.tiles)
            elif method == "osc.config.changed":
                self.settings = params.get("settings") or {}
                self.tiles = params.get("tiles") or []
                if self._on_config:
                    self._on_config(self.settings, self.tiles)
            elif method == "osc.action.trigger":
                if self._on_action:
                    self._on_action(
                        params.get("actionId", ""),
                        params.get("gesture", "short"),
                        params.get("params") or {},
                    )
            elif method == "osc.encoder.event":
                if self._on_encoder:
                    self._on_encoder(
                        params.get("actionId", ""),
                        int(params.get("delta", 0)),
                        bool(params.get("pressed", False)),
                        params.get("params") or {},
                    )
            elif method == "osc.shutdown":
                self.running = False
                break
