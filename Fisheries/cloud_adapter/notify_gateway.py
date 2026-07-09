import base64
import hashlib
import hmac
import json
import os
import socket
import ssl
import time
import uuid
from dataclasses import dataclass
from pathlib import Path
from typing import Any, Dict, Optional, Tuple

import paho.mqtt.client as mqtt
import requests
from dotenv import load_dotenv

from terminal_style import install_pretty_print, print_startup_banner


load_dotenv(Path(__file__).with_name(".env"), override=True)
install_pretty_print()


@dataclass
class Settings:
    mqtt_host: str = os.getenv("MQTT_HOST", "")
    mqtt_port: int = int(os.getenv("MQTT_PORT", "8883"))
    mqtt_username: str = os.getenv("MQTT_USERNAME", "")
    mqtt_password: str = os.getenv("MQTT_PASSWORD", "")
    mqtt_tls: bool = os.getenv("MQTT_TLS", "true").lower() in ("1", "true", "yes", "on")
    mqtt_prefix: str = os.getenv("MQTT_PREFIX", "fisheries/fishery-001").rstrip("/")

    feishu_webhook_url: str = os.getenv("FEISHU_WEBHOOK_URL", "")
    feishu_webhook_secret: str = os.getenv("FEISHU_WEBHOOK_SECRET", "")
    notify_cooldown_sec: float = float(os.getenv("NOTIFY_COOLDOWN_SEC", "20"))
    notify_repeat_sec: float = float(os.getenv("NOTIFY_REPEAT_SEC", "120"))

    voice_gateway_host: str = os.getenv("VOICE_GATEWAY_HOST", "0.0.0.0")
    voice_gateway_port: int = int(os.getenv("VOICE_GATEWAY_PORT", "8765"))
    call_public_base_url: str = os.getenv("CALL_PUBLIC_BASE_URL", "").rstrip("/")
    status_public_url: str = os.getenv("STATUS_PUBLIC_URL", "").rstrip("/")
    vision_preview_url: str = os.getenv("VISION_PREVIEW_URL", os.getenv("VISION_SNAPSHOT_URL", "")).rstrip("/")


SETTINGS = Settings()

TOPIC_STATE = f"{SETTINGS.mqtt_prefix}/state"
TOPIC_EVENT = f"{SETTINGS.mqtt_prefix}/event"
TOPIC_CMD_ACK = f"{SETTINGS.mqtt_prefix}/cmd_ack"
TOPIC_AGENT_HISTORY = f"{SETTINGS.mqtt_prefix}/agent/history"
TOPIC_VISION_EVENT = f"{SETTINGS.mqtt_prefix}/vision/event"
TOPIC_CALL_STATE = f"{SETTINGS.mqtt_prefix}/call/state"

LAST_SENT: Dict[str, float] = {}
LATEST_STATE: Dict[str, Any] = {}


def local_lan_ip() -> str:
    try:
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.connect(("8.8.8.8", 80))
        ip = sock.getsockname()[0]
        sock.close()
        return ip
    except Exception:
        return "127.0.0.1"


def call_url(device_id: str = "fishery-001") -> str:
    if SETTINGS.call_public_base_url:
        return f"{SETTINGS.call_public_base_url}/call/{device_id}"
    host = SETTINGS.voice_gateway_host
    if host in ("", "0.0.0.0", "::"):
        host = local_lan_ip()
    return f"http://{host}:{SETTINGS.voice_gateway_port}/call/{device_id}"


def status_url() -> str:
    if SETTINGS.status_public_url:
        return SETTINGS.status_public_url
    if SETTINGS.vision_preview_url.startswith("http"):
        return SETTINGS.vision_preview_url
    return call_url()


def feishu_sign(timestamp: str, secret: str) -> str:
    text = f"{timestamp}\n{secret}".encode("utf-8")
    digest = hmac.new(text, b"", digestmod=hashlib.sha256).digest()
    return base64.b64encode(digest).decode("utf-8")


def post_feishu_card(title: str, text: str, severity: str, device_id: str) -> None:
    if not SETTINGS.feishu_webhook_url:
        print(f"[notify:dry-run] {title}\n{text}\ncall: {call_url(device_id)}")
        return

    color = {
        "alarm": "red",
        "warning": "orange",
        "watch": "orange",
        "ok": "green",
        "info": "blue",
    }.get(severity, "blue")

    card: Dict[str, Any] = {
        "msg_type": "interactive",
        "card": {
            "config": {"wide_screen_mode": True},
            "header": {
                "template": color,
                "title": {"tag": "plain_text", "content": title},
            },
            "elements": [
                {"tag": "div", "text": {"tag": "lark_md", "content": text}},
                {
                    "tag": "action",
                    "actions": [
                        {
                            "tag": "button",
                            "text": {"tag": "plain_text", "content": "远程呼叫"},
                            "url": call_url(device_id),
                            "type": "primary",
                        },
                        {
                            "tag": "button",
                            "text": {"tag": "plain_text", "content": "查看状态"},
                            "url": status_url(),
                            "type": "default",
                        },
                    ],
                },
            ],
        },
    }
    if SETTINGS.feishu_webhook_secret:
        timestamp = str(int(time.time()))
        card["timestamp"] = timestamp
        card["sign"] = feishu_sign(timestamp, SETTINGS.feishu_webhook_secret)

    resp = requests.post(SETTINGS.feishu_webhook_url, json=card, timeout=8)
    if resp.status_code >= 300:
        raise RuntimeError(f"Feishu webhook HTTP {resp.status_code}: {resp.text[:300]}")
    print(f"[notify] sent: {title}")


def should_send(key: str, severity: str) -> bool:
    now = time.time()
    last = LAST_SENT.get(key)
    if last is None:
        LAST_SENT[key] = now
        return True
    interval = SETTINGS.notify_repeat_sec if severity in ("alarm", "warning", "watch") else SETTINGS.notify_cooldown_sec
    if now - last >= interval:
        LAST_SENT[key] = now
        return True
    return False


def fmt_value(value: Any, suffix: str = "") -> str:
    if value is None or value == "":
        return "--"
    return f"{value}{suffix}"


def state_lines() -> str:
    if not LATEST_STATE:
        return ""
    temp = fmt_value(LATEST_STATE.get("temperature_c"), " C")
    do_value = fmt_value(LATEST_STATE.get("dissolved_oxygen_mg_l"), " mg/L")
    water = fmt_value(LATEST_STATE.get("water_level"))
    air = "on" if LATEST_STATE.get("air_on") else "off"
    pump = "on" if LATEST_STATE.get("water_on") else "off"
    return f"\n温度：{temp}\n溶氧：{do_value}\n水位：{water}\n气泵/水泵：{air}/{pump}"


def build_notification(topic: str, payload: Dict[str, Any]) -> Optional[Tuple[str, str, str, str, str]]:
    device_id = str(payload.get("device_id") or "fishery-001")
    node_id = str(payload.get("node_id") or "")

    if topic == TOPIC_STATE:
        return None

    if topic == TOPIC_VISION_EVENT:
        risk = str(payload.get("risk_level") or "info")
        if risk == "normal":
            return None
        title = "智慧渔养视觉告警"
        text = (
            f"设备：{device_id}\n"
            f"来源：{node_id or '--'}\n"
            f"等级：{risk}\n"
            f"鱼数量：{fmt_value(payload.get('fish_count'))}\n"
            f"识别类别：{', '.join(payload.get('classes_seen') or []) or '--'}\n"
            f"原因：{payload.get('reason') or '--'}"
            f"{state_lines()}"
        )
        key = f"vision|{risk}|{payload.get('reason')}|{payload.get('classes_seen')}"
        return title, text, risk, device_id, key

    if topic == TOPIC_EVENT:
        severity = str(payload.get("type") or payload.get("severity") or "info")
        if severity not in ("warning", "alarm"):
            severity = "info"
        title = "智慧渔养设备告警" if severity in ("warning", "alarm") else "智慧渔养设备事件"
        message = payload.get("message") or payload.get("reason") or payload.get("event") or json.dumps(payload, ensure_ascii=False)
        text = f"设备：{device_id}\n等级：{severity}\n事件：{message}{state_lines()}"
        key = f"device|{severity}|{message}"
        return title, text, severity, device_id, key

    if topic == TOPIC_CMD_ACK:
        ok = bool(payload.get("ok"))
        if ok:
            return None
        title = "智慧渔养控制被拒绝"
        reason = payload.get("reason") or payload.get("error") or "unknown"
        text = (
            f"设备：{device_id}\n"
            f"命令：{payload.get('target') or payload.get('mode') or '--'}\n"
            f"原因：{reason}\n"
            "本地安全规则已阻止不安全操作。"
            f"{state_lines()}"
        )
        key = f"ack|{payload.get('request_id')}|{reason}"
        return title, text, "warning", device_id, key

    if topic == TOPIC_AGENT_HISTORY:
        voice_id = str(payload.get("voice_id") or "")
        summary = payload.get("summary_zh") or payload.get("summary") or ""
        if voice_id not in ("has_alarm", "vision_warn") and "告警" not in str(summary):
            return None
        title = "智慧渔养智能体诊断"
        text = f"设备：{device_id}\n诊断：{summary}{state_lines()}"
        key = f"agent|{voice_id}|{summary}"
        return title, text, "info", device_id, key

    if topic == TOPIC_CALL_STATE:
        event = str(payload.get("event") or "")
        if event not in ("phone_connected", "voice_node_connected"):
            return None
        title = "智慧渔养远程呼叫状态"
        text = f"设备：{device_id}\n事件：{event}\n手机端：{payload.get('phone_clients', 0)}\n语音节点：{payload.get('voice_node_connected')}"
        key = f"call|{event}|{payload.get('phone_clients')}"
        return title, text, "info", device_id, key

    return None


def on_connect(client: mqtt.Client, userdata: Any, flags: Any, reason_code: Any, properties: Any = None) -> None:
    print(f"[mqtt] connected: {reason_code}")
    client.subscribe([
        (TOPIC_STATE, 1),
        (TOPIC_EVENT, 1),
        (TOPIC_CMD_ACK, 1),
        (TOPIC_AGENT_HISTORY, 1),
        (TOPIC_VISION_EVENT, 1),
        (TOPIC_CALL_STATE, 1),
    ])


def on_message(client: mqtt.Client, userdata: Any, msg: mqtt.MQTTMessage) -> None:
    global LATEST_STATE
    try:
        payload = json.loads(msg.payload.decode("utf-8"))
    except Exception as exc:
        print(f"[mqtt] bad payload on {msg.topic}: {exc}")
        return

    if msg.topic == TOPIC_STATE:
        LATEST_STATE = payload
        return

    built = build_notification(msg.topic, payload)
    if built is None:
        return
    title, text, severity, device_id, key = built
    if not should_send(key, severity):
        print(f"[notify] cooldown skip: {key}")
        return
    try:
        post_feishu_card(title, text, severity, device_id)
    except Exception as exc:
        print(f"[notify] send failed: {exc}")


def create_mqtt_client() -> mqtt.Client:
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"notify-gateway-{uuid.uuid4().hex[:8]}")
    if SETTINGS.mqtt_username:
        client.username_pw_set(SETTINGS.mqtt_username, SETTINGS.mqtt_password)
    if SETTINGS.mqtt_tls:
        client.tls_set(cert_reqs=ssl.CERT_REQUIRED)
    client.on_connect = on_connect
    client.on_message = on_message
    client.connect(SETTINGS.mqtt_host, SETTINGS.mqtt_port, keepalive=60)
    return client


def main() -> None:
    print_startup_banner(
        "Fisheries Notify Gateway",
        "MQTT events -> Feishu mobile notification cards",
        [
            ("MQTT prefix", SETTINGS.mqtt_prefix),
            ("Feishu", "configured" if SETTINGS.feishu_webhook_url else "dry-run"),
            ("Call URL", call_url()),
        ],
    )
    client = create_mqtt_client()
    try:
        client.loop_forever()
    finally:
        client.disconnect()


if __name__ == "__main__":
    main()
