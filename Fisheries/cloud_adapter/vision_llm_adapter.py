import argparse
import base64
import json
import os
import ssl
import time
from dataclasses import dataclass
from typing import Any

import paho.mqtt.client as mqtt
import requests
from dotenv import load_dotenv
from openai import OpenAI

from terminal_style import install_pretty_print, print_startup_banner


load_dotenv()
install_pretty_print()


@dataclass
class Settings:
    mqtt_host: str = os.getenv("MQTT_HOST", "")
    mqtt_port: int = int(os.getenv("MQTT_PORT", "8883"))
    mqtt_username: str = os.getenv("MQTT_USERNAME", "")
    mqtt_password: str = os.getenv("MQTT_PASSWORD", "")
    mqtt_tls: bool = os.getenv("MQTT_TLS", "true").lower() in ("1", "true", "yes", "on")
    mqtt_prefix: str = os.getenv("MQTT_PREFIX", "fisheries/fishery-001").rstrip("/")
    dashscope_api_key: str = os.getenv("DASHSCOPE_API_KEY", "")
    compatible_base_url: str = os.getenv(
        "DASHSCOPE_COMPATIBLE_BASE_URL",
        "https://dashscope.aliyuncs.com/compatible-mode/v1",
    )
    vision_model: str = os.getenv("DASHSCOPE_VISION_MODEL", "qwen-vl-plus")
    snapshot_url: str = os.getenv("VISION_SNAPSHOT_URL", "http://127.0.0.1:8081/snapshot.jpg")
    interval_sec: int = int(os.getenv("VISION_LLM_INTERVAL_SEC", "8"))
    timeout_sec: int = int(os.getenv("VISION_LLM_TIMEOUT_SEC", "45"))


SETTINGS = Settings()
TOPIC_LLM_RESULT = f"{SETTINGS.mqtt_prefix}/vision/llm_result"
TOPIC_AGENT_HISTORY = f"{SETTINGS.mqtt_prefix}/agent/history"


PROMPT = """You are the visual diagnosis module for a smart recirculating aquaculture tank.
Analyze the image and return ONLY valid JSON, with no Markdown.

Required schema:
{
  "water_color": "clear/turbid/green/dark/unknown",
  "water_risk": "normal/watch/alarm",
  "floating_object": true,
  "residual_feed": "none/low/high/unknown",
  "fish_risk": "normal/watch/alarm/unknown",
  "glare": false,
  "visibility": "good/fair/poor",
  "confidence": 0,
  "summary_zh": "one short Chinese diagnosis sentence",
  "advice_zh": "one short Chinese advice sentence"
}

Rules:
- If glare, blur, occlusion, or a non-tank image is obvious, say so; do not overclaim residual feed or fish risk.
- Give diagnosis and advice only. Never output relay or pump control commands.
- If the image is not a tank or water-surface scene, set visibility to "poor" and use "unknown" for uncertain fields.
"""


def mqtt_connect() -> mqtt.Client:
    if not SETTINGS.mqtt_host:
        raise RuntimeError("MQTT_HOST is empty")

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id="fishery-vision-llm-adapter")
    if SETTINGS.mqtt_username:
        client.username_pw_set(SETTINGS.mqtt_username, SETTINGS.mqtt_password)
    if SETTINGS.mqtt_tls:
        client.tls_set(cert_reqs=ssl.CERT_REQUIRED)
    client.connect(SETTINGS.mqtt_host, SETTINGS.mqtt_port, keepalive=60)
    client.loop_start()
    return client


def fetch_snapshot() -> bytes:
    resp = requests.get(SETTINGS.snapshot_url, timeout=10)
    resp.raise_for_status()
    data = resp.content
    if not data.startswith(b"\xff\xd8"):
        raise RuntimeError(f"snapshot is not jpeg: {len(data)} bytes")
    return data


def extract_json(text: str) -> dict[str, Any]:
    text = text.strip()
    if text.startswith("```"):
        text = text.strip("`")
        text = text.removeprefix("json").strip()
    try:
        value = json.loads(text)
        return value if isinstance(value, dict) else {}
    except json.JSONDecodeError:
        start = text.find("{")
        end = text.rfind("}")
        if start >= 0 and end > start:
            value = json.loads(text[start : end + 1])
            return value if isinstance(value, dict) else {}
        raise


def call_vision_llm(image: bytes) -> dict[str, Any]:
    if not SETTINGS.dashscope_api_key:
        raise RuntimeError("DASHSCOPE_API_KEY is empty")

    client = OpenAI(api_key=SETTINGS.dashscope_api_key, base_url=SETTINGS.compatible_base_url)
    image_b64 = base64.b64encode(image).decode("ascii")
    completion = client.chat.completions.create(
        model=SETTINGS.vision_model,
        messages=[
            {
                "role": "user",
                "content": [
                    {"type": "text", "text": PROMPT},
                    {"type": "image_url", "image_url": {"url": f"data:image/jpeg;base64,{image_b64}"}},
                ],
            }
        ],
        temperature=0.1,
        timeout=SETTINGS.timeout_sec,
    )
    text = completion.choices[0].message.content or "{}"
    result = extract_json(text)
    result["model"] = SETTINGS.vision_model
    result["snapshot_bytes"] = len(image)
    result["ts_ms"] = int(time.time() * 1000)
    return result


def publish_result(client: mqtt.Client, result: dict[str, Any]) -> None:
    payload = json.dumps(result, ensure_ascii=False, separators=(",", ":"))
    client.publish(TOPIC_LLM_RESULT, payload, qos=1)

    summary = str(result.get("summary_zh") or "Vision LLM diagnosis complete")
    history = {
        "summary": summary,
        "summary_zh": summary,
        "action": "vision_llm",
        "voice_id": "ai_done",
        "ts_ms": result.get("ts_ms"),
    }
    client.publish(TOPIC_AGENT_HISTORY, json.dumps(history, ensure_ascii=False, separators=(",", ":")), qos=1)


def main() -> None:
    parser = argparse.ArgumentParser(description="High-res OV2640 snapshot to DashScope vision LLM adapter")
    parser.add_argument("--once", action="store_true", help="Run one diagnosis and exit")
    args = parser.parse_args()

    print_startup_banner(
        "Vision LLM Adapter",
        "Snapshot JPEG -> DashScope vision model -> MQTT diagnosis history",
        [
            ("Snapshot URL", SETTINGS.snapshot_url),
            ("Vision model", SETTINGS.vision_model),
            ("MQTT prefix", SETTINGS.mqtt_prefix),
            ("Interval", f"{SETTINGS.interval_sec}s"),
            ("Run mode", "once" if args.once else "loop"),
        ],
    )

    client = mqtt_connect()
    print(f"[vision-llm] snapshot={SETTINGS.snapshot_url} model={SETTINGS.vision_model}")
    while True:
        try:
            image = fetch_snapshot()
            result = call_vision_llm(image)
            publish_result(client, result)
            print(f"[vision-llm] {json.dumps(result, ensure_ascii=False)}")
        except Exception as exc:
            print(f"[vision-llm] error: {exc}")
        if args.once:
            break
        time.sleep(max(3, SETTINGS.interval_sec))

    client.loop_stop()
    client.disconnect()


if __name__ == "__main__":
    main()
