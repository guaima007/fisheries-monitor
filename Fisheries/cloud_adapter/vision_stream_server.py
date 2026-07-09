import argparse
import asyncio
import json
import os
import ssl
import sys
import threading
import time
import uuid
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import websockets
from dotenv import load_dotenv

from terminal_style import LOGO_ASSET, install_pretty_print, print_startup_banner

try:
    import paho.mqtt.client as mqtt
except ModuleNotFoundError:
    mqtt = None


load_dotenv()
install_pretty_print()


LATEST_FRAME: Optional[bytes] = None
LATEST_PROCESSED_FRAME: Optional[bytes] = None
LATEST_TS = 0.0
FRAME_ID = 0
PROCESSED_ID = 0
RAW_FPS = 0.0
RAW_KBPS = 0.0
AVG_FRAME_BYTES = 0.0
PROCESSED_FPS = 0.0
AI_STATUS = "idle"
LOCK = threading.Lock()
SAVE_DIR: Optional[Path] = None
SAVE_EVERY = 0
SAVE_LABEL = "unlabeled"
SAVE_FLAT = False
HTTP_READY = threading.Event()
HTTP_ERROR: Optional[OSError] = None

AI_BACKEND = "rules"
AI_EVERY = 3
JPEG_QUALITY = 82
YOLO_MODEL_PATH = ""
YOLO_IMGSZ = 416
YOLO_CONF = 0.45
MQTT_PUBLISHER: Optional["MqttPublisher"] = None
CODE24_YOLOV8_DIR = Path(__file__).resolve().parents[2] / "code24_yolov8"
FISH_CLASSES = ("fish_black", "fish_red_white", "fish_yellow")
FISH_CLASS_LABELS = {
    "fish_black": "black",
    "fish_red_white": "red/white",
    "fish_yellow": "yellow",
}
FISH_CLASS_ALIASES = {
    "0": "fish_black",
    "black": "fish_black",
    "fishblack": "fish_black",
    "fish_black": "fish_black",
    "1": "fish_red_white",
    "red": "fish_red_white",
    "redwhite": "fish_red_white",
    "red_white": "fish_red_white",
    "fishredwhite": "fish_red_white",
    "fish_red_white": "fish_red_white",
    "2": "fish_yellow",
    "yellow": "fish_yellow",
    "fishyellow": "fish_yellow",
    "fish_yellow": "fish_yellow",
}
LATEST_FISH_RESULT = {
    "fish_count": 0,
    "classes_seen": [],
    "risk_level": "unknown",
    "reason": "waiting for fish detector",
}


class MqttPublisher:
    def __init__(self, prefix: str) -> None:
        if mqtt is None:
            raise RuntimeError("paho-mqtt is not installed")
        self.prefix = prefix.rstrip("/")
        self.state_topic = f"{self.prefix}/vision/state"
        self.event_topic = f"{self.prefix}/vision/event"
        self.client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"vision-gateway-{uuid.uuid4().hex[:8]}")
        self.connected = False
        self.last_event_key = ""
        self.last_event_ts = 0.0
        self.event_cooldown_sec = float(os.getenv("VISION_EVENT_COOLDOWN_SEC", "8"))

    def connect(self, host: str, port: int, username: str, password: str, use_tls: bool) -> None:
        if username:
            self.client.username_pw_set(username, password)
        if use_tls:
            self.client.tls_set(cert_reqs=ssl.CERT_REQUIRED)
        self.client.on_connect = self._on_connect
        self.client.on_disconnect = self._on_disconnect
        self.client.connect(host, port, keepalive=60)
        self.client.loop_start()

    def _on_connect(self, client, userdata, flags, reason_code, properties=None) -> None:
        self.connected = True
        print(f"[mqtt] connected reason={reason_code} state={self.state_topic} event={self.event_topic}")

    def _on_disconnect(self, client, userdata, flags, reason_code, properties=None) -> None:
        self.connected = False
        print(f"[mqtt] disconnected reason={reason_code}")

    def publish_detection(self, payload: dict) -> None:
        if not self.connected:
            return
        text = json.dumps(payload, ensure_ascii=False, separators=(",", ":"))
        self.client.publish(self.state_topic, text, qos=1)

        event_key = f"{payload.get('risk_level')}|{payload.get('reason')}|{payload.get('classes_seen')}"
        now = time.time()
        should_event = payload.get("risk_level") != "normal"
        should_event = should_event or event_key != self.last_event_key
        should_event = should_event and (event_key != self.last_event_key or now - self.last_event_ts >= self.event_cooldown_sec)
        if should_event:
            self.client.publish(self.event_topic, text, qos=1)
            self.last_event_key = event_key
            self.last_event_ts = now


INDEX_HTML = b"""<!doctype html>
<html>
<head>
  <meta charset="utf-8">
  <title>Fisheries Edge Vision</title>
  <style>
    * { box-sizing: border-box; }
    body { margin: 0; font-family: "Segoe UI", Arial, sans-serif; background: #0d1117; color: #e8eef2; }
    header { padding: 14px 20px; background: #111923; border-bottom: 1px solid #263544; display: flex; align-items: center; gap: 18px; }
    header img { width: min(420px, 48vw); height: auto; border: 0; background: transparent; }
    .title { display: flex; flex-direction: column; gap: 4px; min-width: 220px; }
    .title strong { font-size: 18px; letter-spacing: 0; }
    .title span { color: #9fb3c5; font-size: 13px; }
    main { padding: 18px; display: grid; grid-template-columns: repeat(auto-fit, minmax(320px, 1fr)); gap: 18px; }
    section { min-width: 0; }
    h2 { margin: 0 0 8px; font-size: 15px; font-weight: 600; color: #f4f8fb; }
    img { width: 100%; height: auto; background: #000; border: 1px solid #2b3a46; display: block; }
    code { color: #8fd3ff; }
    .bar { grid-column: 1 / -1; color: #b8c7d1; font-size: 13px; padding: 10px 12px; border: 1px solid #263544; background: #121a23; }
    .metrics { grid-column: 1 / -1; display: grid; grid-template-columns: repeat(auto-fit, minmax(130px, 1fr)); gap: 8px; }
    .metric { border: 1px solid #263544; background: #121a23; padding: 10px 12px; }
    .metric span { display: block; color: #9fb3c5; font-size: 12px; }
    .metric strong { display: block; color: #f4f8fb; font-size: 20px; font-weight: 650; margin-top: 2px; }
    .metric.wide { grid-column: span 2; }
    .metric.wide strong { font-size: 15px; line-height: 1.35; overflow-wrap: anywhere; }
  </style>
</head>
<body>
  <header>
    <img src="/competition_logo.png" alt="AI for Design competition logo">
    <div class="title">
      <strong>Fisheries Edge Vision Gateway</strong>
      <span>ESP32-S3 OV2640 realtime stream and PC edge AI preview</span>
    </div>
  </header>
  <main>
    <div class="bar">
      ESP32 endpoint: <code>/video</code> |
      Raw stream: <code>/stream.mjpg</code> |
      Edge processed stream: <code>/processed.mjpg</code> |
      Snapshot: <code>/snapshot.jpg</code>
    </div>
    <div class="metrics">
      <div class="metric"><span>Raw FPS</span><strong id="raw_fps">0.0</strong></div>
      <div class="metric"><span>Raw Bitrate</span><strong id="raw_kbps">0 kbps</strong></div>
      <div class="metric"><span>Avg Frame</span><strong id="avg_frame_bytes">0 KB</strong></div>
      <div class="metric"><span>Processed FPS</span><strong id="processed_fps">0.0</strong></div>
      <div class="metric"><span>Frame</span><strong id="frame_id">0</strong></div>
      <div class="metric"><span>Age</span><strong id="age_ms">--</strong></div>
      <div class="metric"><span>AI</span><strong id="ai_status">idle</strong></div>
      <div class="metric"><span>Fish</span><strong id="fish_count">0</strong></div>
      <div class="metric"><span>Vision Risk</span><strong id="fish_risk">--</strong></div>
      <div class="metric wide"><span>Vision Result</span><strong id="fish_reason">waiting</strong></div>
    </div>
    <section>
      <h2>Raw OV2640 JPEG</h2>
      <img src="/stream.mjpg" alt="raw OV2640 stream">
    </section>
    <section>
      <h2>PC Edge AI Preview</h2>
      <img src="/processed.mjpg" alt="processed edge stream">
    </section>
  </main>
  <script>
    async function refreshStats() {
      try {
        const res = await fetch('/stats.json', { cache: 'no-store' });
        const stats = await res.json();
        document.getElementById('raw_fps').textContent = Number(stats.raw_fps || 0).toFixed(1);
        document.getElementById('raw_kbps').textContent = `${Number(stats.raw_kbps || 0).toFixed(0)} kbps`;
        document.getElementById('avg_frame_bytes').textContent = `${(Number(stats.avg_frame_bytes || 0) / 1024).toFixed(1)} KB`;
        document.getElementById('processed_fps').textContent = Number(stats.processed_fps || 0).toFixed(1);
        document.getElementById('frame_id').textContent = stats.frame_id ?? 0;
        document.getElementById('age_ms').textContent = stats.age_ms == null ? '--' : `${stats.age_ms} ms`;
        document.getElementById('ai_status').textContent = stats.ai_status || stats.ai_backend || 'idle';
        document.getElementById('fish_count').textContent = stats.fish?.fish_count ?? 0;
        document.getElementById('fish_risk').textContent = stats.fish?.risk_level || '--';
        document.getElementById('fish_reason').textContent = stats.fish?.reason || 'waiting';
      } catch (err) {
        document.getElementById('ai_status').textContent = 'stats offline';
      }
    }
    refreshStats();
    setInterval(refreshStats, 500);
  </script>
</body>
</html>
"""


class VisionHttpHandler(BaseHTTPRequestHandler):
    def log_message(self, fmt: str, *args) -> None:
        return

    def do_GET(self) -> None:
        if self.path in ("/", "/index.html"):
            self._send_index()
        elif self.path == "/competition_logo.png":
            self._send_logo()
        elif self.path == "/snapshot.jpg":
            self._send_snapshot(processed=False)
        elif self.path == "/processed_snapshot.jpg":
            self._send_snapshot(processed=True)
        elif self.path == "/stats.json":
            self._send_stats()
        elif self.path == "/stream.mjpg":
            self._send_mjpeg(processed=False)
        elif self.path == "/processed.mjpg":
            self._send_mjpeg(processed=True)
        else:
            self.send_response(404)
            self.end_headers()

    def _send_index(self) -> None:
        self.send_response(200)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Content-Length", str(len(INDEX_HTML)))
        self.end_headers()
        self.wfile.write(INDEX_HTML)

    def _send_logo(self) -> None:
        if not LOGO_ASSET.exists():
            self.send_response(404)
            self.end_headers()
            return
        data = LOGO_ASSET.read_bytes()
        self.send_response(200)
        self.send_header("Content-Type", "image/png")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _send_snapshot(self, processed: bool) -> None:
        with LOCK:
            frame = LATEST_PROCESSED_FRAME if processed else LATEST_FRAME
        if frame is None:
            self.send_response(503)
            self.end_headers()
            return
        self.send_response(200)
        self.send_header("Content-Type", "image/jpeg")
        self.send_header("Content-Length", str(len(frame)))
        self.end_headers()
        self.wfile.write(frame)

    def _send_stats(self) -> None:
        with LOCK:
            payload = {
                "frame_id": FRAME_ID,
                "processed_id": PROCESSED_ID,
                "raw_fps": round(RAW_FPS, 2),
                "raw_kbps": round(RAW_KBPS, 2),
                "avg_frame_bytes": round(AVG_FRAME_BYTES, 1),
                "processed_fps": round(PROCESSED_FPS, 2),
                "age_ms": int((time.time() - LATEST_TS) * 1000) if LATEST_TS > 0 else None,
                "ai_backend": AI_BACKEND,
                "ai_status": AI_STATUS,
                "fish": LATEST_FISH_RESULT,
            }
        data = json.dumps(payload, separators=(",", ":")).encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def _send_mjpeg(self, processed: bool) -> None:
        self.send_response(200)
        self.send_header("Age", "0")
        self.send_header("Cache-Control", "no-cache, private")
        self.send_header("Pragma", "no-cache")
        self.send_header("Content-Type", "multipart/x-mixed-replace; boundary=frame")
        self.end_headers()

        last_sent = 0
        while True:
            with LOCK:
                frame = LATEST_PROCESSED_FRAME if processed else LATEST_FRAME
                frame_id = PROCESSED_ID if processed else FRAME_ID
            if frame is not None and frame_id != last_sent:
                try:
                    self.wfile.write(b"--frame\r\n")
                    self.wfile.write(b"Content-Type: image/jpeg\r\n")
                    self.wfile.write(f"Content-Length: {len(frame)}\r\n\r\n".encode("ascii"))
                    self.wfile.write(frame)
                    self.wfile.write(b"\r\n")
                    self.wfile.flush()
                    last_sent = frame_id
                except (BrokenPipeError, ConnectionResetError):
                    return
            time.sleep(0.02)


def put_overlay_rules(frame, cv2):
    h, w = frame.shape[:2]
    roi_y0 = int(h * 0.18)
    roi_y1 = int(h * 0.92)
    roi = frame[roi_y0:roi_y1, :]
    hsv = cv2.cvtColor(roi, cv2.COLOR_BGR2HSV)
    gray = cv2.cvtColor(roi, cv2.COLOR_BGR2GRAY)

    brightness = int(gray.mean())
    saturation = int(hsv[:, :, 1].mean())
    glare_pct = float((gray > 235).mean() * 100.0)
    dark_pct = float((gray < 35).mean() * 100.0)
    edges = cv2.Canny(gray, 60, 140)
    object_pct = float((edges > 0).mean() * 100.0)

    risk = "normal"
    if glare_pct > 10.0:
        risk = "glare"
    elif brightness < 45 or dark_pct > 20.0:
        risk = "dark"
    elif saturation < 28 and object_pct > 8.0:
        risk = "watch"

    color = (40, 210, 90) if risk == "normal" else (30, 180, 255)
    cv2.rectangle(frame, (0, roi_y0), (w - 1, roi_y1), color, 2)
    lines = [
        f"edge-ai: rules  risk={risk}",
        f"brightness={brightness} sat={saturation} glare={glare_pct:.1f}% obj={object_pct:.1f}%",
        f"raw_fps={RAW_FPS:.1f} processed_fps={PROCESSED_FPS:.1f}",
    ]
    for i, text in enumerate(lines):
        y = 24 + i * 24
        cv2.putText(frame, text, (12, y), cv2.FONT_HERSHEY_SIMPLEX, 0.62, (0, 0, 0), 4, cv2.LINE_AA)
        cv2.putText(frame, text, (12, y), cv2.FONT_HERSHEY_SIMPLEX, 0.62, color, 2, cv2.LINE_AA)
    return frame


def load_yolo_model():
    global AI_STATUS
    if AI_BACKEND != "yolo":
        return None
    if CODE24_YOLOV8_DIR.exists():
        code24_path = str(CODE24_YOLOV8_DIR)
        if code24_path not in sys.path:
            sys.path.insert(0, code24_path)
    try:
        from ultralytics import YOLO
    except Exception as exc:
        AI_STATUS = f"ultralytics unavailable: {exc}"
        print(f"[edge-ai] {AI_STATUS}; fallback to rules")
        return None
    if not YOLO_MODEL_PATH:
        AI_STATUS = "missing --yolo-model; fallback to rules"
        print(f"[edge-ai] {AI_STATUS}")
        return None
    try:
        model = YOLO(YOLO_MODEL_PATH)
        AI_STATUS = f"yolo loaded: {YOLO_MODEL_PATH}"
        print(f"[edge-ai] {AI_STATUS}")
        return model
    except Exception as exc:
        AI_STATUS = f"yolo load failed: {exc}"
        print(f"[edge-ai] {AI_STATUS}; fallback to rules")
        return None


def normalize_fish_class(raw_name: object, class_id: int) -> Optional[str]:
    raw = str(raw_name if raw_name is not None else class_id).strip().lower()
    key = "".join(ch for ch in raw if ch.isalnum() or ch == "_")
    mapped = FISH_CLASS_ALIASES.get(key) or FISH_CLASS_ALIASES.get(str(class_id))
    return mapped if mapped in FISH_CLASSES else None


def make_fish_payload(frame_id: int, detections: List[Dict]) -> dict:
    classes_seen = sorted({item["class_name"] for item in detections if item["class_name"] in FISH_CLASSES})
    missing = [name for name in FISH_CLASSES if name not in classes_seen]

    risk_level = "normal"
    if len(missing) == len(FISH_CLASSES):
        risk_level = "alarm"
        reason = "no fish detected"
    elif missing:
        risk_level = "watch"
        reason = "missing " + ",".join(missing)
    else:
        reason = f"{len(detections)} fish detected"

    return {
        "type": "fish_detection",
        "node_id": "vision-node-custom-pcb",
        "frame_id": frame_id,
        "ts_ms": int(time.time() * 1000),
        "fish_count": len(detections),
        "classes_seen": classes_seen,
        "detections": detections,
        "risk_level": risk_level,
        "reason": reason,
    }


def put_overlay_fish(frame, cv2, detections: List[Dict], payload: dict):
    colors = {
        "fish_black": (80, 220, 255),
        "fish_red_white": (80, 80, 255),
        "fish_yellow": (0, 220, 255),
    }
    for item in detections:
        x, y, w, h = item["bbox"]
        cls = item["class_name"]
        conf = item["confidence"]
        color = colors.get(cls, (60, 220, 90))
        cv2.rectangle(frame, (x, y), (x + w, y + h), color, 2)
        label = f"{FISH_CLASS_LABELS.get(cls, cls)} {conf:.2f}"
        cv2.putText(frame, label, (x, max(18, y - 8)), cv2.FONT_HERSHEY_SIMPLEX, 0.56, (0, 0, 0), 4, cv2.LINE_AA)
        cv2.putText(frame, label, (x, max(18, y - 8)), cv2.FONT_HERSHEY_SIMPLEX, 0.56, color, 2, cv2.LINE_AA)

    risk = payload["risk_level"]
    color = (40, 210, 90) if risk == "normal" else (30, 180, 255)
    lines = [
        f"edge-ai: fish3-yolo  risk={risk}",
        f"fish={payload['fish_count']} seen={','.join(payload['classes_seen']) or 'none'}",
        payload["reason"],
    ]
    for i, text in enumerate(lines):
        y = 24 + i * 24
        cv2.putText(frame, text, (12, y), cv2.FONT_HERSHEY_SIMPLEX, 0.62, (0, 0, 0), 4, cv2.LINE_AA)
        cv2.putText(frame, text, (12, y), cv2.FONT_HERSHEY_SIMPLEX, 0.62, color, 2, cv2.LINE_AA)
    return frame


def run_fish_yolo(model, frame, frame_id: int, cv2) -> Tuple[object, dict]:
    result = model.predict(frame, imgsz=YOLO_IMGSZ, conf=YOLO_CONF, verbose=False)[0]
    names = getattr(result, "names", {}) or getattr(model, "names", {}) or {}
    detections: List[Dict] = []

    boxes = getattr(result, "boxes", None)
    if boxes is not None:
        for box in boxes:
            class_id = int(box.cls[0].item()) if getattr(box, "cls", None) is not None else -1
            raw_name = names.get(class_id, class_id) if isinstance(names, dict) else class_id
            class_name = normalize_fish_class(raw_name, class_id)
            if class_name is None:
                continue
            confidence = float(box.conf[0].item()) if getattr(box, "conf", None) is not None else 0.0
            if confidence < YOLO_CONF:
                continue
            x1, y1, x2, y2 = [int(round(v)) for v in box.xyxy[0].tolist()]
            detections.append({
                "class_name": class_name,
                "confidence": round(confidence, 3),
                "bbox": [max(0, x1), max(0, y1), max(0, x2 - x1), max(0, y2 - y1)],
            })

    payload = make_fish_payload(frame_id, detections)
    frame = put_overlay_fish(frame, cv2, detections, payload)
    return frame, payload


def processing_worker() -> None:
    global LATEST_PROCESSED_FRAME, PROCESSED_ID, PROCESSED_FPS, AI_STATUS, LATEST_FISH_RESULT
    try:
        import cv2
        import numpy as np
    except Exception as exc:
        AI_STATUS = f"opencv unavailable: {exc}"
        print(f"[edge-ai] {AI_STATUS}; processed stream mirrors raw stream")
        while True:
            with LOCK:
                frame = LATEST_FRAME
                frame_id = FRAME_ID
                LATEST_PROCESSED_FRAME = frame
                PROCESSED_ID = frame_id
            time.sleep(0.1)

    model = load_yolo_model()
    last_seen = 0
    last_t = time.time()
    processed_counter = 0

    while True:
        with LOCK:
            raw = LATEST_FRAME
            frame_id = FRAME_ID
        if raw is None or frame_id == last_seen:
            time.sleep(0.01)
            continue
        last_seen = frame_id

        if AI_EVERY > 1 and frame_id % AI_EVERY != 0:
            continue

        arr = np.frombuffer(raw, dtype=np.uint8)
        frame = cv2.imdecode(arr, cv2.IMREAD_COLOR)
        if frame is None:
            continue

        if model is not None:
            try:
                frame, fish_payload = run_fish_yolo(model, frame, frame_id, cv2)
                AI_STATUS = "yolo running"
                if MQTT_PUBLISHER is not None:
                    MQTT_PUBLISHER.publish_detection(fish_payload)
                with LOCK:
                    LATEST_FISH_RESULT = {
                        "fish_count": fish_payload["fish_count"],
                        "classes_seen": fish_payload["classes_seen"],
                        "risk_level": fish_payload["risk_level"],
                        "reason": fish_payload["reason"],
                    }
            except Exception as exc:
                AI_STATUS = f"yolo inference failed: {exc}"
                frame = put_overlay_rules(frame, cv2)
        else:
            AI_STATUS = "rules running"
            frame = put_overlay_rules(frame, cv2)

        ok, encoded = cv2.imencode(".jpg", frame, [int(cv2.IMWRITE_JPEG_QUALITY), JPEG_QUALITY])
        if not ok:
            continue

        now = time.time()
        processed_counter += 1
        dt = now - last_t
        if dt >= 2.0:
            PROCESSED_FPS = processed_counter / dt
            processed_counter = 0
            last_t = now

        with LOCK:
            LATEST_PROCESSED_FRAME = encoded.tobytes()
            PROCESSED_ID = frame_id


async def handle_video(websocket, path: Optional[str] = None) -> None:
    global LATEST_FRAME, LATEST_TS, FRAME_ID, RAW_FPS, RAW_KBPS, AVG_FRAME_BYTES
    peer = getattr(websocket, "remote_address", None)
    print(f"[video] ESP32 connected: {peer}")
    fps_t = time.time()
    fps_count = 0
    byte_count = 0
    try:
        async for message in websocket:
            if isinstance(message, str):
                print(f"[video] text: {message}")
                continue
            if not message.startswith(b"\xff\xd8"):
                print(f"[video] ignored non-jpeg frame len={len(message)}")
                continue
            with LOCK:
                LATEST_FRAME = bytes(message)
                LATEST_TS = time.time()
                FRAME_ID += 1
                frame_id = FRAME_ID
            fps_count += 1
            byte_count += len(message)
            now = time.time()
            if now - fps_t >= 2.0:
                dt = now - fps_t
                RAW_FPS = fps_count / dt
                RAW_KBPS = (byte_count * 8.0 / 1000.0) / dt
                AVG_FRAME_BYTES = byte_count / fps_count if fps_count else 0.0
                fps_count = 0
                byte_count = 0
                fps_t = now
            if SAVE_DIR and SAVE_EVERY > 0 and frame_id % SAVE_EVERY == 0:
                label_dir = SAVE_DIR if SAVE_FLAT else SAVE_DIR / SAVE_LABEL
                label_dir.mkdir(parents=True, exist_ok=True)
                path = label_dir / f"tank_{SAVE_LABEL}_{time.strftime('%Y%m%d_%H%M%S')}_{frame_id:06d}.jpg"
                path.write_bytes(message)
            if frame_id % 25 == 0:
                print(f"[video] frame={frame_id} bytes={len(message)} raw_fps={RAW_FPS:.1f} ai={AI_STATUS}")
    finally:
        print(f"[video] ESP32 disconnected: {peer}")


def format_bind_error(kind: str, host: str, port: int, err: OSError) -> str:
    return (
        f"[{kind}] cannot bind {host}:{port}: {err}\n"
        "      Try another port, for example:\n"
        "      python .\\vision_stream_server.py --ws-port 9001 --http-port 8082 "
        "--save-dir E:\\software_prj\\esp_prj\\dataset\\tank --label normal --save-every 10\n"
        "      If the WebSocket port changes, update ESP32 VIDEO_STREAM_URI to "
        "ws://<PC_IP>:<ws-port>/video."
    )


def start_http(host: str, port: int) -> None:
    global HTTP_ERROR
    try:
        server = ThreadingHTTPServer((host, port), VisionHttpHandler)
    except OSError as err:
        HTTP_ERROR = err
        HTTP_READY.set()
        print(format_bind_error("http", host, port, err), file=sys.stderr)
        return
    HTTP_READY.set()
    print(f"[http] open http://127.0.0.1:{port}/")
    server.serve_forever()


def maybe_start_mqtt(disabled: bool) -> Optional[MqttPublisher]:
    if disabled:
        print("[mqtt] disabled by --mqtt-disable")
        return None

    host = os.getenv("MQTT_HOST", "").strip()
    if not host or host.startswith("your-"):
        print("[mqtt] MQTT_HOST is empty; vision MQTT publishing disabled")
        return None
    if mqtt is None:
        print("[mqtt] paho-mqtt is not installed; vision MQTT publishing disabled")
        print("[mqtt] install with: python -m pip install paho-mqtt")
        return None

    port = int(os.getenv("MQTT_PORT", "8883"))
    username = os.getenv("MQTT_USERNAME", "")
    password = os.getenv("MQTT_PASSWORD", "")
    use_tls = os.getenv("MQTT_TLS", "true").lower() in ("1", "true", "yes", "on")
    prefix = os.getenv("MQTT_PREFIX", "fisheries/fishery-001")

    publisher = MqttPublisher(prefix)
    publisher.connect(host, port, username, password, use_tls)
    print(f"[mqtt] connecting {host}:{port} prefix={prefix}")
    return publisher


async def main() -> None:
    global SAVE_DIR, SAVE_EVERY, SAVE_LABEL, SAVE_FLAT, AI_BACKEND, AI_EVERY, JPEG_QUALITY, YOLO_MODEL_PATH, YOLO_IMGSZ, YOLO_CONF, MQTT_PUBLISHER
    parser = argparse.ArgumentParser(description="ESP32 OV2640 WebSocket to browser MJPEG edge vision bridge")
    parser.add_argument("--ws-host", default="0.0.0.0")
    parser.add_argument("--ws-port", type=int, default=8766)
    parser.add_argument("--http-host", default="0.0.0.0")
    parser.add_argument("--http-port", type=int, default=8888)
    parser.add_argument("--save-dir", default="")
    parser.add_argument("--save-every", type=int, default=0, help="Save every Nth raw frame as JPEG, 0 disables saving")
    parser.add_argument("--save-flat", action="store_true",
                        help="Save images directly into --save-dir instead of --save-dir/<label>")
    parser.add_argument("--label", default="unlabeled",
                        choices=("normal", "turbid", "residual_feed", "floating_fish", "glare", "fish3",
                                 "fish_black", "fish_red_white", "fish_yellow", "unlabeled"),
                        help="Dataset label subdirectory used with --save-dir")
    parser.add_argument("--ai-backend", default="rules", choices=("off", "rules", "yolo"),
                        help="PC edge preview backend. Use yolo with --yolo-model when available.")
    parser.add_argument("--ai-every", type=int, default=3, help="Process every Nth raw frame for the processed stream")
    parser.add_argument("--jpeg-quality", type=int, default=82, help="Processed MJPEG JPEG quality")
    parser.add_argument("--yolo-model", default=str(Path("models") / "fish3_best.pt"),
                        help="Ultralytics YOLO model path, for example models/fish3_best.pt")
    parser.add_argument("--yolo-imgsz", type=int, default=416)
    parser.add_argument("--yolo-conf", type=float, default=0.45)
    parser.add_argument("--mqtt-disable", action="store_true",
                        help="Disable MQTT publishing even when MQTT_HOST is set in .env")
    args = parser.parse_args()

    SAVE_DIR = Path(args.save_dir) if args.save_dir else None
    SAVE_EVERY = max(0, args.save_every)
    SAVE_LABEL = args.label
    SAVE_FLAT = args.save_flat
    AI_BACKEND = args.ai_backend
    AI_EVERY = max(1, args.ai_every)
    JPEG_QUALITY = min(95, max(35, args.jpeg_quality))
    YOLO_MODEL_PATH = args.yolo_model
    YOLO_IMGSZ = max(96, args.yolo_imgsz)
    YOLO_CONF = min(0.95, max(0.05, args.yolo_conf))
    MQTT_PUBLISHER = maybe_start_mqtt(args.mqtt_disable)

    print_startup_banner(
        "Edge Vision Stream Gateway",
        "ESP32-S3 camera WebSocket -> browser MJPEG -> PC edge preview",
        [
            ("WebSocket", f"ws://{args.ws_host}:{args.ws_port}/video"),
            ("HTTP page", f"http://127.0.0.1:{args.http_port}/"),
            ("AI backend", AI_BACKEND),
            ("AI interval", f"every {AI_EVERY} frame(s)"),
            ("JPEG quality", JPEG_QUALITY),
            ("YOLO model", YOLO_MODEL_PATH if AI_BACKEND == "yolo" else "-"),
            ("YOLO conf", f"{YOLO_CONF:.2f}" if AI_BACKEND == "yolo" else "-"),
            ("MQTT", "enabled" if MQTT_PUBLISHER is not None else "disabled"),
        ],
    )

    if SAVE_DIR:
        actual_save_dir = SAVE_DIR if SAVE_FLAT else SAVE_DIR / SAVE_LABEL
        print(f"[dataset] save_dir={actual_save_dir} save_every={SAVE_EVERY}")
    print(f"[edge-ai] backend={AI_BACKEND} ai_every={AI_EVERY} processed_quality={JPEG_QUALITY}")

    if AI_BACKEND != "off":
        threading.Thread(target=processing_worker, daemon=True).start()

    threading.Thread(target=start_http, args=(args.http_host, args.http_port), daemon=True).start()
    HTTP_READY.wait(timeout=2.0)
    if HTTP_ERROR is not None:
        raise SystemExit(2)

    try:
        async with websockets.serve(handle_video, args.ws_host, args.ws_port, max_size=1024 * 1024):
            print(f"[ws] listening ws://{args.ws_host}:{args.ws_port}/video")
            await asyncio.Future()
    except OSError as err:
        print(format_bind_error("ws", args.ws_host, args.ws_port, err), file=sys.stderr)
        raise SystemExit(2) from err


if __name__ == "__main__":
    asyncio.run(main())
