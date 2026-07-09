import asyncio
import base64
import inspect
import json
import os
import queue
import requests
import ssl
import threading
import time
import uuid
import wave
from dataclasses import dataclass
from pathlib import Path
from typing import Any, AsyncGenerator, Dict, List, Optional, Set, Tuple
from urllib.parse import parse_qs, urlparse

import paho.mqtt.client as mqtt
import websockets
from dotenv import load_dotenv

from terminal_style import install_pretty_print, print_startup_banner


load_dotenv(Path(__file__).with_name(".env"), override=True)
install_pretty_print()


def normalize_query_mode(mode: str) -> str:
    normalized = (mode or "local").strip().lower().replace("_", "-")
    if normalized in ("omni", "qwen-omni", "qwen-omni-turbo", "tts"):
        return "qwen-omni"
    if normalized in ("qwen-text", "qwen", "llm", "text"):
        return "qwen-text"
    if normalized in ("local", "template", "state"):
        return "local"
    return normalized


@dataclass
class Settings:
    mqtt_host: str = os.getenv("MQTT_HOST", "")
    mqtt_port: int = int(os.getenv("MQTT_PORT", "8883"))
    mqtt_username: str = os.getenv("MQTT_USERNAME", "")
    mqtt_password: str = os.getenv("MQTT_PASSWORD", "")
    mqtt_tls: bool = os.getenv("MQTT_TLS", "true").lower() in ("1", "true", "yes", "on")
    mqtt_prefix: str = os.getenv("MQTT_PREFIX", "fisheries/fishery-001").rstrip("/")
    gateway_host: str = os.getenv("VOICE_GATEWAY_HOST", "192.168.10.101")
    gateway_port: int = int(os.getenv("VOICE_GATEWAY_PORT", "8765"))
    gateway_path: str = os.getenv("VOICE_GATEWAY_WS_PATH", "/audio")
    phone_ws_path: str = os.getenv("VOICE_GATEWAY_PHONE_WS_PATH", "/phone")
    call_page_path: str = os.getenv("VOICE_GATEWAY_CALL_PAGE_PATH", "/call")
    asr_mode: str = os.getenv("VOICE_GATEWAY_ASR_MODE", "console").lower()
    dashscope_api_key: str = os.getenv("DASHSCOPE_API_KEY", "")
    dashscope_asr_model: str = os.getenv("DASHSCOPE_ASR_MODEL", "paraformer-realtime-v2")
    dashscope_qwen_model: str = os.getenv("DASHSCOPE_QWEN_MODEL", "qwen-flash")
    dashscope_timeout_sec: int = int(os.getenv("DASHSCOPE_TIMEOUT_SEC", "30"))
    # 查询/对话路径：local=state_text() 模板拼接（无 LLM），
    # qwen-omni=DashScope Qwen-Omni-Turbo 流式 TTS（文字+音频）
    query_mode: str = normalize_query_mode(os.getenv("VOICE_GATEWAY_QUERY_MODE", "local"))
    qwen_omni_model: str = os.getenv("DASHSCOPE_QWEN_OMNI_MODEL", "qwen3.5-omni-flash")
    qwen_omni_voice: str = os.getenv("DASHSCOPE_QWEN_VOICE", "Tina")
    omni_enable_search: bool = os.getenv("VOICE_OMNI_ENABLE_SEARCH", "false").lower() in ("1", "true", "yes", "on")
    # 下行 PCM 块大小（字节）。24kHz/16bit/mono 20ms = 960B
    omni_audio_chunk_bytes: int = int(os.getenv("VOICE_OMNI_AUDIO_CHUNK_BYTES", "960"))
    require_hello: bool = os.getenv("VOICE_GATEWAY_REQUIRE_HELLO", "true").lower() in ("1", "true", "yes", "on")
    playback_tail_ms: int = int(os.getenv("VOICE_GATEWAY_PLAYBACK_TAIL_MS", "300"))
    phone_call_echo_tail_ms: int = int(os.getenv("VOICE_GATEWAY_PHONE_ECHO_TAIL_MS", "40"))
    max_pcm_frame_bytes: int = int(os.getenv("VOICE_GATEWAY_MAX_PCM_FRAME_BYTES", "8192"))
    voice_low_avg_abs: int = int(os.getenv("VOICE_GATEWAY_LOW_AVG_ABS", "600"))
    voice_ok_avg_abs: int = int(os.getenv("VOICE_GATEWAY_OK_AVG_ABS", "1200"))
    voice_clip_peak_abs: int = int(os.getenv("VOICE_GATEWAY_CLIP_PEAK_ABS", "30000"))
    wake_word_enabled: bool = os.getenv("VOICE_WAKE_WORD_ENABLED", "true").lower() in ("1", "true", "yes", "on")
    wake_words_raw: str = os.getenv("VOICE_WAKE_WORDS", "你好小智")
    wake_session_sec: float = float(os.getenv("VOICE_WAKE_SESSION_SEC", "12"))
    debug_wav_sec: int = int(os.getenv("VOICE_GATEWAY_DEBUG_WAV_SEC", "0"))
    debug_wav_dir: str = os.getenv("VOICE_GATEWAY_DEBUG_WAV_DIR", "voice_debug")
    # OpenAI 兼容 API base URL。默认公共端点；填专属网关域名走专属带宽。
    # 例：https://ws-xxxx.cn-beijing.maas.aliyuncs.com/compatible-mode/v1
    compatible_base_url: str = os.getenv(
        "DASHSCOPE_COMPATIBLE_BASE_URL",
        "https://dashscope.aliyuncs.com/compatible-mode/v1",
    )


SETTINGS = Settings()
_OMNI_STREAM_END = object()

TOPIC_STATE = f"{SETTINGS.mqtt_prefix}/state"
TOPIC_EVENT = f"{SETTINGS.mqtt_prefix}/event"
TOPIC_CMD = f"{SETTINGS.mqtt_prefix}/cmd"
TOPIC_CMD_ACK = f"{SETTINGS.mqtt_prefix}/cmd_ack"
TOPIC_AGENT_HISTORY = f"{SETTINGS.mqtt_prefix}/agent/history"
TOPIC_VISION_STATE = f"{SETTINGS.mqtt_prefix}/vision/state"
TOPIC_VISION_EVENT = f"{SETTINGS.mqtt_prefix}/vision/event"
TOPIC_CALL_STATE = f"{SETTINGS.mqtt_prefix}/call/state"

latest_state: Dict[str, Any] = {}
latest_ack: Dict[str, Any] = {}
latest_event: Dict[str, Any] = {}
latest_vision_state: Dict[str, Any] = {}
latest_vision_event: Dict[str, Any] = {}
latest_vision_nonzero: Dict[str, Any] = {}
recognized_text_queue: queue.Queue = queue.Queue()
pending_voice_commands: Dict[str, Tuple[str, bool]] = {}
wake_active_until: float = 0.0
last_wake_ack_ts: float = 0.0


def push_oled_status(phase: str) -> None:
    """Send a compact display state to the voice node OLED over the existing WebSocket."""
    loop = main_loop
    if loop is None or not loop.is_running():
        return
    with ws_lock:
        ws_conn = current_voice_node_ws
    if not ws_is_open(ws_conn):
        clear_voice_ws_if_matches(ws_conn)
        return
    payload = {
        "type": "oled_status",
        "phase": phase,
        "ts": time.time(),
    }
    asyncio.run_coroutine_threadsafe(send_control_if_open(ws_conn, payload), loop)


def push_voice_node_beep(kind: str = "ack") -> None:
    loop = main_loop
    if loop is None or not loop.is_running():
        return
    with ws_lock:
        ws_conn = current_voice_node_ws
    if not ws_is_open(ws_conn):
        clear_voice_ws_if_matches(ws_conn)
        return
    payload = {
        "type": "beep",
        "kind": kind,
        "ts": time.time(),
    }
    asyncio.run_coroutine_threadsafe(send_control_if_open(ws_conn, payload), loop)


def schedule_oled_ready(delay_sec: float = 2.0) -> None:
    timer = threading.Timer(delay_sec, lambda: push_oled_status("ready"))
    timer.daemon = True
    timer.start()


def command_result_phase(target: str, on: bool, ack: Dict[str, Any]) -> str:
    if not ack.get("ok"):
        reason = str(ack.get("reason") or "")
        error = str(ack.get("error") or "")
        if "low water" in reason or "protection" in reason:
            return "protected"
        if "ESP_ERR_INVALID_STATE" in error:
            return "protected"
        return "failed"
    if target == "water":
        return "water_on_ok" if on else "water_off_ok"
    if target == "air":
        return "air_on_ok" if on else "air_off_ok"
    return "ready"


def command_ack_text(target: str, on: bool, ack: Dict[str, Any]) -> Tuple[str, str, Optional[str]]:
    labels = {
        "air": "\u6c14\u6cf5",
        "water": "\u6c34\u6cf5",
    }
    label = labels.get(target, target)
    action = "\u5f00\u542f" if on else "\u5173\u95ed"
    voice_id = f"{target}_{'on' if on else 'off'}"
    if ack.get("ok"):
        zh = f"\u5df2{action}{label}\u3002"
        return zh, f"{label} {action} ok.", voice_id
    reason = str(ack.get("reason") or ack.get("error") or "\u672a\u77e5\u539f\u56e0")
    zh = f"\u4e3b\u63a7\u677f\u5df2\u62d2\u7edd{action}{label}\uff0c\u539f\u56e0\uff1a{reason}\u3002"
    return zh, f"{label} {action} rejected: {reason}", "command_rejected"


def ascii_summary(text: str) -> str:
    cleaned = text.encode("ascii", errors="ignore").decode("ascii").strip()
    return cleaned or "Voice command handled."


def configured_wake_words() -> List[str]:
    words = [item.strip() for item in SETTINGS.wake_words_raw.split(",") if item.strip()]
    return words or ["你好小智"]


def normalize_voice_text(text: str) -> str:
    return (
        text.strip()
        .replace(" ", "")
        .replace("，", "")
        .replace(",", "")
        .replace("。", "")
        .replace(".", "")
        .replace("！", "")
        .replace("!", "")
        .replace("？", "")
        .replace("?", "")
    )


def apply_wake_word_gate(command: str) -> Tuple[bool, str, bool]:
    """Return (allowed, stripped_command, wake_only)."""
    global wake_active_until
    if not SETTINGS.wake_word_enabled:
        return True, command, False

    now = time.time()
    compact = normalize_voice_text(command)
    for word in configured_wake_words():
        compact_word = normalize_voice_text(word)
        if compact_word and compact_word in compact:
            wake_active_until = now + SETTINGS.wake_session_sec
            stripped = command
            for candidate in configured_wake_words():
                stripped = stripped.replace(candidate, "")
            stripped = stripped.strip(" ，,。.!！?？")
            return True, stripped, normalize_voice_text(stripped) == ""

    if now < wake_active_until:
        return True, command, False

    return False, command, False


def mark_external_wake(source: str = "voice_node", word: Optional[str] = None) -> None:
    """Open the PC-side wake session after the ESP32 local WakeNet fires."""
    global wake_active_until
    if not SETTINGS.wake_word_enabled:
        return
    wake_active_until = time.time() + SETTINGS.wake_session_sec
    word_part = f" word={word}" if word else ""
    print(f"[wake] external wake accepted source={source}{word_part} active_sec={SETTINGS.wake_session_sec:g}")


def handle_voice_node_text_frame(message: str) -> None:
    try:
        payload = json.loads(message)
    except Exception:
        return
    if not isinstance(payload, dict):
        return
    if payload.get("type") == "wake" and payload.get("state") == "detected":
        mark_external_wake("esp32_wakenet", str(payload.get("word") or ""))
        client = globals().get("MQTT_CLIENT")
        if client is not None:
            _dispatch_wake_ack(client)


def publish_json(client: mqtt.Client, topic: str, payload: Dict[str, Any]) -> None:
    client.publish(topic, json.dumps(payload, ensure_ascii=False), qos=1)


def publish_history(client: mqtt.Client, summary_zh: str, summary_ui: str, voice_id: Optional[str] = None) -> None:
    payload: Dict[str, Any] = {
        "summary": ascii_summary(summary_ui),
        "summary_zh": summary_zh,
        "action": "voice",
    }
    if voice_id:
        payload["voice_id"] = voice_id
    publish_json(client, TOPIC_AGENT_HISTORY, payload)


def publish_cmd(client: mqtt.Client, target: str, on: bool, reason: str) -> None:
    request_id = f"voice-{uuid.uuid4().hex[:10]}"
    payload = {
        "request_id": request_id,
        "target": target,
        "on": on,
        "source": "voice_gateway",
        "reason": reason,
    }
    pending_voice_commands[request_id] = (target, on)
    publish_json(client, TOPIC_CMD, payload)
    push_oled_status("command_sent")
    print(f"[LATENCY] mqtt_pub target={target} on={on} t_mqtt_pub={time.time():.3f} request_id={payload['request_id']}")
    print(f"[voice] 已下发控制命令: {payload}")


def publish_mode_cmd(client: mqtt.Client, mode: str) -> None:
    payload = {
        "request_id": f"voice-{uuid.uuid4().hex[:10]}",
        "mode": mode,
        "source": "voice_gateway",
        "reason": "voice command",
    }
    publish_json(client, TOPIC_CMD, payload)
    print(f"[voice] 已下发模式命令: {payload}")


def is_monitor_start_command(command: str) -> bool:
    phrases = (
        "\u6253\u5f00\u76d1\u63a7",
        "\u5f00\u542f\u76d1\u63a7",
        "\u542f\u52a8\u76d1\u63a7",
        "\u6253\u5f00\u6444\u50cf\u5934",
        "\u5f00\u542f\u6444\u50cf\u5934",
        "\u542f\u52a8\u6444\u50cf\u5934",
    )
    return any(phrase in command for phrase in phrases)


def is_monitor_stop_command(command: str) -> bool:
    phrases = (
        "\u5173\u95ed\u76d1\u63a7",
        "\u5173\u6389\u76d1\u63a7",
        "\u505c\u6b62\u76d1\u63a7",
        "\u5173\u76d1\u63a7",
        "\u5173\u95ed\u6444\u50cf\u5934",
        "\u5173\u6389\u6444\u50cf\u5934",
        "\u505c\u6b62\u6444\u50cf\u5934",
        "\u5173\u6444\u50cf\u5934",
    )
    return any(phrase in command for phrase in phrases)


def _schedule_monitor_control(client: mqtt.Client, action: str, enabled: bool) -> None:
    global main_loop
    with ws_lock:
        ws_conn = current_voice_node_ws
    if main_loop is None or not main_loop.is_running():
        summary = "\u8bed\u97f3\u7f51\u5173\u4e3b\u5faa\u73af\u672a\u8fd0\u884c\uff0c\u6682\u65f6\u65e0\u6cd5\u5207\u6362\u76d1\u63a7\u3002"
        _dispatch_local_query(client, (summary, "Voice gateway loop is not running.", "ai_done"))
        print(f"[monitor] {summary}")
        return
    if not ws_is_open(ws_conn):
        clear_voice_ws_if_matches(ws_conn)
        summary = "\u526f\u677f\u8bed\u97f3\u8282\u70b9\u672a\u8fde\u63a5\uff0c\u6682\u65f6\u65e0\u6cd5\u5207\u6362\u76d1\u63a7\u3002"
        _dispatch_local_query(client, (summary, "Voice node is not connected.", "ai_done"))
        print(f"[monitor] {summary}")
        return

    payload = {
        "type": "monitor_control",
        "action": action,
        "source": "voice_gateway",
        "request_id": f"monitor-{uuid.uuid4().hex[:8]}",
    }
    asyncio.run_coroutine_threadsafe(send_control_if_open(ws_conn, payload), main_loop)
    if enabled:
        push_oled_status("monitor_on")
        push_voice_node_beep("monitor_on")
        summary = "\u5df2\u6536\u5230\u6307\u4ee4\uff0c\u6b63\u5728\u6253\u5f00\u6444\u50cf\u5934\u76d1\u63a7\u3002"
        ui = "Opening camera monitor."
    else:
        push_oled_status("monitor_off")
        push_voice_node_beep("monitor_off")
        summary = "\u5df2\u6536\u5230\u6307\u4ee4\uff0c\u6b63\u5728\u5173\u95ed\u6444\u50cf\u5934\u76d1\u63a7\u3002"
        ui = "Closing camera monitor."
    schedule_oled_ready(2.0)
    publish_history(client, summary, ui, "ai_done")
    print(f"[monitor] sent {payload}")


def _schedule_monitor_start(client: mqtt.Client) -> None:
    _schedule_monitor_control(client, "vision_start", True)


def _schedule_monitor_stop(client: mqtt.Client) -> None:
    _schedule_monitor_control(client, "vision_stop", False)


def state_text() -> Tuple[str, str, Optional[str]]:
    if not latest_state:
        return "还没有收到主控板状态。", "No ESP32 state received yet.", None

    temp = latest_state.get("temperature_c", "--")
    do = latest_state.get("dissolved_oxygen_mg_l", "--")
    water = latest_state.get("water_level", "unknown")
    air = "开启" if latest_state.get("air_on") else "关闭"
    pump = "开启" if latest_state.get("water_on") else "关闭"

    alarms = []
    if latest_state.get("low_oxygen_alarm"):
        alarms.append("低溶氧")
    if water == "low":
        alarms.append("低水位")
    if latest_state.get("temp_low_alarm") or latest_state.get("temp_high_alarm"):
        alarms.append("水温异常")
    if not latest_state.get("ads_ok", True) or not latest_state.get("temperature_valid", True):
        alarms.append("传感器异常")

    alarm_text = "、".join(alarms) if alarms else "无告警"
    zh = f"当前水温 {temp} 摄氏度，溶氧 {do} 毫克每升，水位 {water}，气泵{air}，水泵{pump}，告警状态：{alarm_text}。"
    ui = f"Status: temp {temp} C, DO {do} mg/L, water {water}, air {latest_state.get('air_on')}, pump {latest_state.get('water_on')}, alarms {alarm_text}."
    voice_id = "has_alarm" if alarms else "no_alarm"
    return zh, ui, voice_id


FISH_COLOR_ZH = {
    "fish_black": "\u9ed1\u8272",
    "fish_red_white": "\u7ea2\u767d\u8272",
    "fish_yellow": "\u9ec4\u8272",
}


def vision_payload_ts(payload: Dict[str, Any]) -> float:
    try:
        ts_ms = float(payload.get("ts_ms") or 0)
    except Exception:
        ts_ms = 0.0
    if ts_ms > 0:
        return ts_ms / 1000.0
    try:
        return float(payload.get("_received_ts") or 0)
    except Exception:
        return 0.0


def remember_vision_payload(payload: Dict[str, Any]) -> Dict[str, Any]:
    global latest_vision_nonzero
    copied = dict(payload)
    copied["_received_ts"] = time.time()
    try:
        fish_count = int(copied.get("fish_count") or 0)
    except Exception:
        fish_count = 0
    if fish_count > 0:
        latest_vision_nonzero = copied
    return copied


def latest_vision_for_voice() -> Dict[str, Any]:
    candidates = [p for p in (latest_vision_state, latest_vision_event) if p]
    newest = max(candidates, key=vision_payload_ts, default={})
    if latest_vision_nonzero:
        age = time.time() - vision_payload_ts(latest_vision_nonzero)
        try:
            newest_count = int(newest.get("fish_count") or 0) if newest else 0
        except Exception:
            newest_count = 0
        if age <= 15.0 and newest_count <= 0:
            return latest_vision_nonzero
    return newest


def temperature_text() -> Tuple[str, str, Optional[str]]:
    if not latest_state:
        return "\u8fd8\u6ca1\u6709\u6536\u5230\u4e3b\u63a7\u677f\u6e29\u5ea6\u6570\u636e\u3002", "No temperature data yet.", None
    if latest_state.get("temperature_valid") is False:
        return "\u6e29\u5ea6\u4f20\u611f\u5668\u6570\u636e\u65e0\u6548\u3002", "Temperature sensor data is invalid.", "sensor_invalid"
    temp = latest_state.get("temperature_c", "--")
    return f"\u5f53\u524d\u6c34\u6e29\u662f {temp} \u6444\u6c0f\u5ea6\u3002", f"Temperature: {temp} C.", None


def oxygen_text() -> Tuple[str, str, Optional[str]]:
    if not latest_state:
        return "\u8fd8\u6ca1\u6709\u6536\u5230\u4e3b\u63a7\u677f\u6eb6\u89e3\u6c27\u6570\u636e\u3002", "No dissolved oxygen data yet.", None
    if latest_state.get("ads_ok") is False:
        return "\u6eb6\u89e3\u6c27\u91c7\u96c6\u6570\u636e\u65e0\u6548\u3002", "Dissolved oxygen data is invalid.", "sensor_invalid"
    value = latest_state.get("dissolved_oxygen_mg_l", "--")
    return f"\u5f53\u524d\u6eb6\u89e3\u6c27\u662f {value} \u6beb\u514b\u6bcf\u5347\u3002", f"Dissolved oxygen: {value} mg/L.", None


def water_level_text() -> Tuple[str, str, Optional[str]]:
    if not latest_state:
        return "\u8fd8\u6ca1\u6709\u6536\u5230\u4e3b\u63a7\u677f\u6c34\u4f4d\u6570\u636e\u3002", "No water level data yet.", None
    water = str(latest_state.get("water_level", "unknown"))
    if water == "low":
        return "\u5f53\u524d\u6c34\u4f4d\u504f\u4f4e\uff0c\u4e3b\u63a7\u677f\u4f1a\u7981\u6b62\u5f00\u542f\u6c34\u6cf5\u3002", "Water level is low. Water pump is protected.", "water_low_reject"
    return f"\u5f53\u524d\u6c34\u4f4d\u662f {water}\u3002", f"Water level: {water}.", None


def vision_text() -> Tuple[str, str, Optional[str]]:
    payload = latest_vision_for_voice()
    if not payload:
        return "\u8fd8\u6ca1\u6709\u6536\u5230\u6444\u50cf\u5934\u8bc6\u522b\u7ed3\u679c\u3002", "No vision result yet.", None

    fish_count = int(payload.get("fish_count") or 0)
    classes_seen = payload.get("classes_seen") or []
    colors = [FISH_COLOR_ZH.get(str(name), str(name)) for name in classes_seen]
    reason = str(payload.get("reason") or "")
    risk = str(payload.get("risk_level") or "unknown")

    if fish_count <= 0:
        zh = "\u5f53\u524d\u753b\u9762\u91cc\u6ca1\u6709\u8bc6\u522b\u5230\u9c7c\u3002"
    elif colors:
        zh = f"\u5f53\u524d\u753b\u9762\u91cc\u8bc6\u522b\u5230 {fish_count} \u6761\u9c7c\uff0c\u989c\u8272\u662f{'、'.join(colors)}\u3002"
    else:
        zh = f"\u5f53\u524d\u753b\u9762\u91cc\u8bc6\u522b\u5230 {fish_count} \u6761\u9c7c\u3002"
    if risk != "normal" and reason:
        zh += f"\u63d0\u793a\uff1a{reason}\u3002"
    ui = f"Vision: fish={fish_count}, colors={','.join(colors) or 'none'}, risk={risk}, reason={reason}"
    return zh, ui, "vision_ok" if risk == "normal" else "vision_warn"


def water_pump_reason_text() -> Tuple[str, str, Optional[str]]:
    if latest_state.get("water_level") == "low":
        return "水位过低，主控板会拒绝启动水泵。", "Water pump blocked by low water protection.", "water_low_reject"
    if not latest_state:
        return "还没有收到主控板状态，暂时不能判断水泵原因。", "No ESP32 state received yet.", None
    return "当前没有低水位保护，水泵是否能启动以主控板回执为准。", "Water pump availability depends on ESP32 command ACK.", None


def handle_recognized_text(client: mqtt.Client, text: str) -> None:
    command = text.strip()
    if not command:
        return
    if len(command) < 2:
        return  # 短文本丢弃（"嗯"/"啊"等噪声）

    t_dispatch = time.time()
    print(f"[voice] 识别文本: {command} (t_dispatch={t_dispatch:.3f})")
    allowed, command, wake_only = apply_wake_word_gate(command)
    if not allowed:
        print(f"[wake] ignored without wake word: {text}")
        return
    push_oled_status("recognized")
    if wake_only:
        _dispatch_wake_ack(client)
        return
    if command != text.strip():
        print(f"[wake] accepted command after wake word: {command}")

    if is_monitor_start_command(command):
        _schedule_monitor_start(client)
        return
    if is_monitor_stop_command(command):
        _schedule_monitor_stop(client)
        return

    if any(w in command for w in ("\u6444\u50cf\u5934", "\u753b\u9762", "\u89c6\u89c9", "\u9c7c", "\u989c\u8272", "\u51e0\u6761\u9c7c")):
        if SETTINGS.query_mode == "qwen-omni" and SETTINGS.dashscope_api_key:
            _schedule_omni_query(client, command)
        else:
            _dispatch_local_query(client, vision_text())
        return
    if any(w in command for w in ("\u6e29\u5ea6", "\u6c34\u6e29", "\u591a\u5c11\u5ea6", "\u51e0\u5ea6")):
        _dispatch_query(client, command, temperature_text())
        return
    if any(w in command for w in ("\u6eb6\u89e3\u6c27", "\u6eb6\u6c27", "\u6c27\u6c14", "\u542b\u6c27")):
        _dispatch_query(client, command, oxygen_text())
        return
    if any(w in command for w in ("\u6c34\u4f4d", "\u6c34\u591f\u4e0d\u591f", "\u7f3a\u6c34")):
        _dispatch_query(client, command, water_level_text())
        return

    # Query patterns must be matched BEFORE control commands, otherwise
    # "为什么不能开水泵" would hit the "开水泵" water-on rule below.
    if "水泵不能启动" in command or "水泵为什么不能" in command \
            or ("为什么" in command and ("水泵" in command or "开水泵" in command)):
        _dispatch_query(client, command, water_pump_reason_text())
        return

    if any(w in command for w in ("打开气泵", "开启气泵", "启动气泵", "开气泵")):
        publish_cmd(client, "air", True, "voice command: air on")
        return
    if any(w in command for w in ("关闭气泵", "停止气泵", "关气泵")):
        publish_cmd(client, "air", False, "voice command: air off")
        return
    if any(w in command for w in ("打开水泵", "开启水泵", "启动水泵", "开水泵")):
        publish_cmd(client, "water", True, "voice command: water on")
        return
    if any(w in command for w in ("关闭水泵", "停止水泵", "关水泵")):
        publish_cmd(client, "water", False, "voice command: water off")
        return
    if "自动模式" in command:
        publish_mode_cmd(client, "auto")
        ack = "\u5df2\u53d1\u9001\u5207\u6362\u81ea\u52a8\u6a21\u5f0f\u6307\u4ee4\u3002"
        _dispatch_query(client, ack, (ack, "Auto mode command sent.", "mode_auto"))
        return
    if "手动模式" in command:
        publish_mode_cmd(client, "manual")
        ack = "\u5df2\u53d1\u9001\u5207\u6362\u624b\u52a8\u6a21\u5f0f\u6307\u4ee4\u3002"
        _dispatch_query(client, ack, (ack, "Manual mode command sent.", "mode_manual"))
        return
    if any(w in command for w in ("水质", "水怎么样", "水体", "当前状态", "现在状态", "整体情况", "系统状态")):
        _dispatch_query(client, command, state_text())
        return
    if "有没有告警" in command or "当前告警" in command or "有告警吗" in command:
        _dispatch_query(client, command, state_text())
        return

    # default: 一般对话。mode=qwen-omni 送 Qwen-Omni 自由回答；mode=local 兜底提示。
    if SETTINGS.query_mode == "qwen-omni" and SETTINGS.dashscope_api_key:
        _schedule_omni_query(client, command)
        return
    if SETTINGS.query_mode == "qwen-text" and SETTINGS.dashscope_api_key:
        handle_query_with_qwen_text(client, command)
        return

    publish_history(client, f"收到语音命令，但第一版未匹配规则：{command}",
                    "Voice command did not match a local rule.", "ai_done")


def _dispatch_query(client: mqtt.Client, command: str, local_result: Tuple[str, str, Optional[str]]) -> None:
    """查询分发：mode=qwen-omni 走流式 TTS；mode=local 走本地模板拼接。"""
    if SETTINGS.query_mode == "qwen-omni" and SETTINGS.dashscope_api_key:
        _schedule_omni_query(client, command)
        return
    if SETTINGS.query_mode == "qwen-text" and SETTINGS.dashscope_api_key:
        handle_query_with_qwen_text(client, command)
        return
    zh, ui, voice_id = local_result
    publish_history(client, zh, ui, voice_id)
    print(f"[voice] {zh}")


def _dispatch_local_query(client: mqtt.Client, local_result: Tuple[str, str, Optional[str]]) -> None:
    zh, ui, voice_id = local_result
    publish_history(client, zh, ui, voice_id)
    push_oled_status("ai_done")
    schedule_oled_ready(1.5)
    print(f"[voice] {zh}")


def _dispatch_wake_ack(client: mqtt.Client) -> None:
    global last_wake_ack_ts
    now = time.time()
    if now - last_wake_ack_ts < 2.5:
        return
    last_wake_ack_ts = now
    publish_history(client, "\u6211\u5728\uff0c\u8bf7\u8bf4\u6307\u4ee4\u3002", "Wake word accepted.", "ai_done")
    push_oled_status("ready")


def build_voice_assistant_prompt(command: str) -> str:
    state_ctx = json.dumps(latest_state, ensure_ascii=False) if latest_state else "No main-board state has been received."
    vision_payload = latest_vision_for_voice()
    vision_ctx = json.dumps(vision_payload, ensure_ascii=False) if vision_payload else "No vision state has been received."
    now_text = time.strftime("%Y-%m-%d %H:%M:%S %Z", time.localtime())
    return (
        "You are the voice assistant for an ESP32 smart recirculating aquaculture system.\n"
        "Answer in concise spoken Chinese, normally within 80 Chinese characters.\n"
        "Only answer what the user asked. Do not list all sensor values unless the user asks for overall status.\n"
        "If the user asks for date or time, use the current local time below.\n"
        "If the user asks about device status, use the latest ESP32 state below.\n"
        "If the user asks about the camera image, fish count, or fish colors, use the latest vision state below.\n"
        "Do not claim you directly switched relays; relay commands are handled by local MQTT rules before this LLM path.\n\n"
        f"Current local time: {now_text}\n"
        f"Latest ESP32 state JSON: {state_ctx}\n"
        f"Latest vision state JSON: {vision_ctx}\n"
        f"User voice text: {command}\n"
    )


def call_qwen_text(prompt: str) -> str:
    if not SETTINGS.dashscope_api_key:
        raise RuntimeError("DASHSCOPE_API_KEY is not configured")
    response = requests.post(
        f"{SETTINGS.compatible_base_url}/chat/completions",
        json={
            "model": SETTINGS.dashscope_qwen_model,
            "messages": [{"role": "user", "content": prompt}],
            "max_tokens": 300,
            "temperature": 0.2,
        },
        headers={
            "Authorization": f"Bearer {SETTINGS.dashscope_api_key}",
            "Content-Type": "application/json",
        },
        timeout=SETTINGS.dashscope_timeout_sec,
    )
    response.raise_for_status()
    data = response.json()
    choices = data.get("choices") or []
    if not choices:
        return ""
    message = choices[0].get("message") or {}
    return str(message.get("content") or "").strip()


def handle_query_with_qwen_text(client: mqtt.Client, command: str) -> None:
    print(f"[qwen-text] query: {command}", flush=True)
    try:
        answer = call_qwen_text(build_voice_assistant_prompt(command))
    except Exception as exc:
        answer = f"AI处理失败：{exc}"
        print(f"[qwen-text] error: {exc}", flush=True)
    if not answer:
        answer = "我没有生成有效回答，请再说一遍。"
    publish_history(client, answer, ascii_summary(answer), "ai_done")
    print(f"[qwen-text] answer: {answer}", flush=True)


def on_mqtt_connect(client: mqtt.Client, userdata: Any, flags: Any, reason_code: Any, properties: Any = None) -> None:
    print(f"[mqtt] connected: {reason_code}")
    client.subscribe([
        (TOPIC_STATE, 1),
        (TOPIC_EVENT, 1),
        (TOPIC_CMD_ACK, 1),
        (TOPIC_VISION_STATE, 1),
        (TOPIC_VISION_EVENT, 1),
    ])


def on_mqtt_message(client: mqtt.Client, userdata: Any, msg: mqtt.MQTTMessage) -> None:
    global latest_state, latest_ack, latest_event, latest_vision_state, latest_vision_event
    try:
        payload = json.loads(msg.payload.decode("utf-8"))
    except Exception as exc:
        print(f"[mqtt] bad payload on {msg.topic}: {exc}")
        return

    if msg.topic == TOPIC_STATE:
        latest_state = payload
    elif msg.topic == TOPIC_CMD_ACK:
        latest_ack = payload
        request_id = str(payload.get("request_id") or "")
        pending = pending_voice_commands.pop(request_id, None)
        if pending is not None:
            target, on = pending
            push_oled_status(command_result_phase(target, on, payload))
            schedule_oled_ready(2.0)
            _dispatch_local_query(client, command_ack_text(target, on, payload))
        print(f"[mqtt] 控制回执: {payload}")
    elif msg.topic == TOPIC_EVENT:
        latest_event = payload
        print(f"[mqtt] 设备事件: {payload}")
    elif msg.topic == TOPIC_VISION_STATE:
        latest_vision_state = remember_vision_payload(payload)
        print(
            f"[mqtt] vision state fish={latest_vision_state.get('fish_count')} "
            f"backend={latest_vision_state.get('model_backend') or latest_vision_state.get('algo_version') or 'pc-yolo'} "
            f"reason={latest_vision_state.get('reason')}"
        )
    elif msg.topic == TOPIC_VISION_EVENT:
        latest_vision_event = remember_vision_payload(payload)
        print(
            f"[mqtt] vision event fish={latest_vision_event.get('fish_count')} "
            f"backend={latest_vision_event.get('model_backend') or latest_vision_event.get('algo_version') or 'pc-yolo'} "
            f"reason={latest_vision_event.get('reason')}"
        )


def create_mqtt_client() -> mqtt.Client:
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"voice-gateway-{uuid.uuid4().hex[:8]}")
    if SETTINGS.mqtt_username:
        client.username_pw_set(SETTINGS.mqtt_username, SETTINGS.mqtt_password)
    if SETTINGS.mqtt_tls:
        client.tls_set(cert_reqs=ssl.CERT_REQUIRED)
    client.on_connect = on_mqtt_connect
    client.on_message = on_mqtt_message
    client.connect(SETTINGS.mqtt_host, SETTINGS.mqtt_port, keepalive=60)
    client.loop_start()
    return client


def pcm16_stats(data: bytes) -> Tuple[int, int, int]:
    if len(data) < 2:
        return 0, 0, 0
    count = len(data) // 2
    total = 0
    peak = 0
    for i in range(0, count * 2, 2):
        sample = int.from_bytes(data[i:i + 2], byteorder="little", signed=True)
        abs_sample = abs(sample)
        total += abs_sample
        if abs_sample > peak:
            peak = abs_sample
    return count, total, peak


def avg_abs_pcm16(data: bytes) -> int:
    count, total, _peak = pcm16_stats(data)
    return total // count if count else 0


def audio_level_label(avg_abs: int, peak_abs: int) -> str:
    if peak_abs >= SETTINGS.voice_clip_peak_abs:
        return "clipping"
    if avg_abs < SETTINGS.voice_low_avg_abs:
        return "too_low"
    if avg_abs >= SETTINGS.voice_ok_avg_abs:
        return "ok"
    return "weak"


class DebugWavWriter:
    def __init__(self, node_id: str, sample_rate: int):
        self.remaining_bytes = max(0, SETTINGS.debug_wav_sec) * sample_rate * 2
        self.path: Optional[Path] = None
        self.file: Optional[wave.Wave_write] = None
        if self.remaining_bytes <= 0:
            return
        debug_dir = Path(SETTINGS.debug_wav_dir)
        debug_dir.mkdir(parents=True, exist_ok=True)
        safe_node = "".join(ch if ch.isalnum() or ch in ("-", "_") else "_" for ch in node_id)
        self.path = debug_dir / f"{time.strftime('%Y%m%d_%H%M%S')}_{safe_node}.wav"
        self.file = wave.open(str(self.path), "wb")
        self.file.setnchannels(1)
        self.file.setsampwidth(2)
        self.file.setframerate(sample_rate)
        print(f"[ws] debug wav recording: {self.path} ({SETTINGS.debug_wav_sec}s)")

    def write(self, data: bytes) -> None:
        if self.file is None or self.remaining_bytes <= 0:
            return
        chunk = data[:self.remaining_bytes]
        if len(chunk) % 2:
            chunk = chunk[:-1]
        if not chunk:
            return
        self.file.writeframes(chunk)
        self.remaining_bytes -= len(chunk)
        if self.remaining_bytes <= 0:
            print(f"[ws] debug wav saved: {self.path}")
            self.close()

    def close(self) -> None:
        if self.file is not None:
            self.file.close()
            self.file = None


class DashScopeAsrSession:
    def __init__(self, client: mqtt.Client):
        self.client = client
        self.started = False
        self.recognition = None
        self.last_partial = ""   # partial 文本仅 UI/调试展示，不入队列
        self.last_final = ""     # 仅 final 句子送命令分发

    def start(self) -> bool:
        if self.started and self.recognition is not None:
            return True
        if not SETTINGS.dashscope_api_key:
            print("[asr] DASHSCOPE_API_KEY 未配置，DashScope ASR 不启动")
            return
        try:
            import dashscope
            from dashscope.audio.asr import Recognition, RecognitionCallback
        except Exception as exc:
            print(f"[asr] dashscope SDK 不可用: {exc}")
            return

        dashscope.api_key = SETTINGS.dashscope_api_key
        outer = self
        self.last_partial = ""
        self.last_final = ""

        class Callback(RecognitionCallback):
            def on_open(self) -> None:
                print("[asr] DashScope ASR connected")
                push_oled_status("ready")

            def on_event(self, result: Any) -> None:
                try:
                    sentence = result.get_sentence()
                except Exception:
                    return
                if not isinstance(sentence, dict):
                    return
                text = str(sentence.get("text") or "").strip()
                if not text:
                    return

                # partial 仅 print 调试，不触发命令分发
                if text != outer.last_partial:
                    outer.last_partial = text
                    push_oled_status("listening")
                    print(f"[asr partial] {text}", flush=True)

                # 仅 sentence_end=True 的 final 句子送队列（参考 asr_core.py）
                if result.is_sentence_end(sentence):
                    if text != outer.last_final:
                        outer.last_final = text
                        push_oled_status("recognized")
                        recognized_text_queue.put(text)
                        print(f"[LATENCY] asr_final t={time.time():.3f} text={text}", flush=True)
                        print(f"[asr final]  {text}", flush=True)

            def on_complete(self) -> None:
                print("[asr] DashScope ASR complete")
                outer.started = False

            def on_error(self, result: Any) -> None:
                print(f"[asr] DashScope ASR error: {result}")
                outer.started = False

        self.recognition = Recognition(
            model=SETTINGS.dashscope_asr_model,
            format="pcm",
            sample_rate=16000,
            language_hints=["zh", "en"],
            callback=Callback(),
        )
        self.recognition.start()
        self.started = True
        return True

    def send(self, data: bytes) -> None:
        if not self.started or self.recognition is None:
            print("[asr] starting on first pcm")
            if not self.start():
                return
        try:
            self.recognition.send_audio_frame(data)
        except Exception as exc:
            print(f"[asr] send_audio_frame failed: {exc}; restarting once")
            self.started = False
            self.recognition = None
            if not self.start():
                return
            try:
                self.recognition.send_audio_frame(data)
            except Exception as retry_exc:
                print(f"[asr] retry send_audio_frame failed: {retry_exc}")
                self.started = False
                self.recognition = None

    def stop(self) -> None:
        if self.started and self.recognition is not None:
            try:
                self.recognition.stop()
            except Exception as exc:
                print(f"[asr] stop failed: {exc}")
        self.started = False


# ====== 当前 voice_node WebSocket 连接 + 主事件循环句柄 ======
# 用于在 sync 上下文（recognized_worker 线程）里把 omni 异步任务调度到
# 主事件循环，并拿到 ws 连接推下行 PCM。
current_voice_node_ws: Optional[Any] = None
ws_lock = threading.Lock()
main_loop: Optional[asyncio.AbstractEventLoop] = None
voice_node_send_lock: Optional[asyncio.Lock] = None
phone_clients: Set[Any] = set()


@dataclass
class VoiceNodeSession:
    websocket: Any
    node_id: str = "legacy"
    protocol_version: int = 0
    upstream_sample_rate: int = 16000
    downstream_sample_rate: int = 24000
    ready: bool = False
    downlink_active: bool = False
    playback_tail_until: float = 0.0
    connected_at: float = 0.0


current_voice_session: Optional[VoiceNodeSession] = None


def ws_is_open(ws_conn: Any) -> bool:
    if ws_conn is None:
        return False
    closed = getattr(ws_conn, "closed", None)
    if closed is not None:
        return not bool(closed)
    close_code = getattr(ws_conn, "close_code", None)
    if close_code is not None:
        return False
    return True


def clear_voice_ws_if_matches(ws_conn: Any) -> None:
    global current_voice_node_ws, current_voice_session
    with ws_lock:
        if current_voice_node_ws is ws_conn:
            current_voice_node_ws = None
        if current_voice_session and current_voice_session.websocket is ws_conn:
            current_voice_session = None


def _schedule_omni_query(client: mqtt.Client, text: str) -> None:
    """从 sync 线程把 Qwen-Omni 查询调度到主事件循环。"""
    global main_loop
    with ws_lock:
        ws_conn = current_voice_node_ws
    if main_loop is None or not main_loop.is_running():
        print("[omni] main loop not running, cannot schedule")
        return
    if not ws_is_open(ws_conn):
        clear_voice_ws_if_matches(ws_conn)
        # 没有 voice_node 连接，降级到 local 模板
        zh, ui, voice_id = state_text()
        publish_history(client, zh, ui, voice_id)
        print(f"[voice] (no ws, fallback local) {zh}")
        return
    asyncio.run_coroutine_threadsafe(
        send_control_if_open(ws_conn, {"type": "query_start"}),
        main_loop,
    )
    push_oled_status("ai_reply")
    asyncio.run_coroutine_threadsafe(
        handle_query_with_omni(client, text, ws_conn), main_loop
    )


def qwen_omni_stream_sync(
    content: Any,
    voice: str = "Cherry",
    audio_format: str = "wav",
):
    """同步生成器：调 DashScope OpenAI 兼容 API 的 Qwen-Omni-Turbo 流式。
    yield (text_delta, audio_b64) 元组，二者可能同时有也可能只有一个。
    抄自参考项目 omni_client.stream_chat。"""
    if not SETTINGS.dashscope_api_key:
        return
    try:
        from openai import OpenAI
    except Exception as exc:
        print(f"[omni] openai SDK 不可用: {exc}")
        return

    client = OpenAI(
        api_key=SETTINGS.dashscope_api_key,
        base_url=SETTINGS.compatible_base_url,
    )
    request_kwargs: Dict[str, Any] = {
        "model": SETTINGS.qwen_omni_model,
        "messages": [{"role": "user", "content": content}],
        "modalities": ["text", "audio"],
        "audio": {"voice": voice, "format": audio_format},
        "stream": True,
        "stream_options": {"include_usage": True},
    }
    extra_body: Dict[str, Any] = {}
    if SETTINGS.qwen_omni_model.startswith(("qwen3-omni", "qwen3.5-omni")):
        # Qwen3-Omni thinking mode does not emit audio; keep voice output enabled.
        extra_body["enable_thinking"] = False
    if SETTINGS.omni_enable_search:
        extra_body.update({
            "enable_search": True,
            "search_options": {
                "search_strategy": "agent",
            },
        })
    if extra_body:
        request_kwargs["extra_body"] = extra_body
    completion = client.chat.completions.create(**request_kwargs)
    for chunk in completion:
        if not getattr(chunk, "choices", None):
            continue
        c0 = chunk.choices[0]
        delta = getattr(c0, "delta", None)
        text_delta: Optional[str] = None
        audio_b64: Optional[str] = None
        if delta:
            if getattr(delta, "content", None):
                text_delta = delta.content
            if getattr(delta, "audio", None):
                aud = delta.audio
                audio_b64 = aud.get("data") if isinstance(aud, dict) else getattr(aud, "data", None)
        if audio_b64 is None:
            msg = getattr(c0, "message", None)
            if msg and getattr(msg, "audio", None):
                ma = msg.audio
                audio_b64 = ma.get("data") if isinstance(ma, dict) else getattr(ma, "data", None)
        if text_delta or audio_b64:
            yield text_delta, audio_b64


async def qwen_omni_stream_async(
    content: Any,
    voice: str = "Cherry",
    audio_format: str = "wav",
) -> AsyncGenerator[Tuple[Optional[str], Optional[str]], None]:
    """async 包装：用 run_in_executor 调 sync 生成器，不阻塞事件循环。"""
    sync_gen = qwen_omni_stream_sync(content, voice, audio_format)
    if sync_gen is None:
        return
    loop = asyncio.get_running_loop()
    while True:
        item = await loop.run_in_executor(None, next, sync_gen, _OMNI_STREAM_END)
        if item is _OMNI_STREAM_END:
            break
        yield item



async def send_control(ws_conn: Any, payload: Dict[str, Any]) -> None:
    await ws_conn.send(json.dumps(payload, ensure_ascii=False))


async def send_voice_node_binary(ws_conn: Any, data: bytes) -> None:
    lock = voice_node_send_lock
    if lock is None:
        await ws_conn.send(data)
        return
    async with lock:
        await ws_conn.send(data)


async def send_control_if_open(ws_conn: Any, payload: Dict[str, Any]) -> bool:
    if not ws_is_open(ws_conn):
        clear_voice_ws_if_matches(ws_conn)
        return False
    try:
        await send_control(ws_conn, payload)
        return True
    except Exception as exc:
        clear_voice_ws_if_matches(ws_conn)
        print(f"[omni] control send failed: {exc}")
        return False


def publish_call_state(event: str, extra: Optional[Dict[str, Any]] = None) -> None:
    payload: Dict[str, Any] = {
        "type": "remote_call",
        "event": event,
        "source": "voice_gateway",
        "phone_clients": len(phone_clients),
        "voice_node_connected": ws_is_open(current_voice_node_ws),
        "ts_ms": int(time.time() * 1000),
    }
    if extra:
        payload.update(extra)
    try:
        publish_json(MQTT_CLIENT, TOPIC_CALL_STATE, payload)
    except Exception as exc:
        print(f"[call] publish state failed: {exc}")


async def send_phone_status(ws_conn: Any, title: str, detail: str, ok: bool = True) -> None:
    try:
        await ws_conn.send(json.dumps({
            "type": "status",
            "title": title,
            "detail": detail,
            "ok": ok,
            "voice_node_connected": ws_is_open(current_voice_node_ws),
            "phone_clients": len(phone_clients),
            "ts": time.time(),
        }, ensure_ascii=False))
    except Exception:
        pass


async def broadcast_phone_pcm(data: bytes) -> None:
    if not phone_clients:
        return
    stale: List[Any] = []
    for client in list(phone_clients):
        if not ws_is_open(client):
            stale.append(client)
            continue
        try:
            await client.send(data)
        except Exception:
            stale.append(client)
    for client in stale:
        phone_clients.discard(client)


async def forward_phone_pcm_to_voice_node(data: bytes) -> bool:
    if not data or len(data) % 2 != 0 or len(data) > SETTINGS.max_pcm_frame_bytes:
        return False
    with ws_lock:
        ws_conn = current_voice_node_ws
        session = current_voice_session if current_voice_session and current_voice_session.websocket is ws_conn else None
    if not ws_is_open(ws_conn):
        clear_voice_ws_if_matches(ws_conn)
        return False
    try:
        if session:
            session.playback_tail_until = time.time() + SETTINGS.phone_call_echo_tail_ms / 1000.0
        await send_voice_node_binary(ws_conn, data)
        return True
    except Exception as exc:
        clear_voice_ws_if_matches(ws_conn)
        print(f"[call] phone -> voice node failed: {exc}")
        return False


async def handle_phone_client(websocket: websockets.WebSocketServerProtocol, path: str) -> None:
    parsed = urlparse(path or SETTINGS.phone_ws_path)
    query = parse_qs(parsed.query)
    device_id = (query.get("device_id") or ["fishery-001"])[0]
    phone_clients.add(websocket)
    peer = getattr(websocket, "remote_address", None)
    print(f"[call] phone connected device={device_id} peer={peer} clients={len(phone_clients)}")
    publish_call_state("phone_connected", {"device_id": device_id})
    await send_phone_status(
        websocket,
        "呼叫已连接" if ws_is_open(current_voice_node_ws) else "等待语音节点",
        "手机音频会转发到鱼缸端喇叭。" if ws_is_open(current_voice_node_ws) else "ESP32 语音节点还没有连上 voice_gateway.py。",
        ok=ws_is_open(current_voice_node_ws),
    )
    with ws_lock:
        voice_ws = current_voice_node_ws
    if ws_is_open(voice_ws):
        await send_control_if_open(voice_ws, {"type": "call_start", "source": "phone", "device_id": device_id})
    last_missing_notice = 0.0
    try:
        async for message in websocket:
            if isinstance(message, str):
                print(f"[call] phone text: {message}")
                continue
            ok = await forward_phone_pcm_to_voice_node(message)
            if not ok:
                now = time.time()
                if now - last_missing_notice > 2.0:
                    await send_phone_status(websocket, "等待语音节点", "请确认 ESP32 语音节点已连接 /audio。", ok=False)
                    last_missing_notice = now
    finally:
        with ws_lock:
            voice_ws = current_voice_node_ws
        if ws_is_open(voice_ws):
            await send_control_if_open(voice_ws, {"type": "call_end", "source": "phone", "device_id": device_id})
        phone_clients.discard(websocket)
        publish_call_state("phone_disconnected", {"device_id": device_id})
        print(f"[call] phone disconnected clients={len(phone_clients)}")


def load_call_page() -> bytes:
    path = Path(__file__).with_name("web") / "call.html"
    try:
        return path.read_bytes()
    except Exception as exc:
        return f"call page missing: {exc}".encode("utf-8")


def http_response(status: int, content_type: str, body: bytes) -> Tuple[int, List[Tuple[str, str]], bytes]:
    return status, [
        ("Content-Type", content_type),
        ("Content-Length", str(len(body))),
        ("Cache-Control", "no-store"),
        ("Access-Control-Allow-Origin", "*"),
    ], body


def make_http_response(status: int, content_type: str, body: bytes) -> Any:
    headers = [
        ("Content-Type", content_type),
        ("Content-Length", str(len(body))),
        ("Cache-Control", "no-store"),
        ("Access-Control-Allow-Origin", "*"),
    ]
    try:
        serve_params = inspect.signature(websockets.serve).parameters
        if "ws_handler" in serve_params:
            return status, headers, body
    except Exception:
        return status, headers, body
    try:
        from websockets.datastructures import Headers
        from websockets.http11 import Response

        reason = "OK" if status == 200 else "Not Found"
        return Response(status, reason, Headers(headers), body)
    except Exception:
        return status, headers, body


def request_path_from_args(args: Tuple[Any, ...]) -> str:
    if not args:
        return "/"
    if len(args) >= 2 and isinstance(args[0], str):
        return args[0] or "/"
    request = args[1] if len(args) >= 2 else args[0]
    path = getattr(request, "path", None)
    if path:
        return str(path)
    connection_request = getattr(args[0], "request", None)
    path = getattr(connection_request, "path", None)
    return str(path or "/")


async def process_http_request(*args: Any) -> Any:
    path = request_path_from_args(args)
    parsed = urlparse(path or "/")
    route = parsed.path.rstrip("/") or "/"
    call_base = SETTINGS.call_page_path.rstrip("/") or "/call"
    if route in ("/", "/call.html") or route == call_base or route.startswith(call_base + "/"):
        return make_http_response(200, "text/html; charset=utf-8", load_call_page())
    if route == "/healthz":
        body = json.dumps({
            "ok": True,
            "voice_node_connected": ws_is_open(current_voice_node_ws),
            "phone_clients": len(phone_clients),
            "voice_ws_path": SETTINGS.gateway_path,
            "phone_ws_path": SETTINGS.phone_ws_path,
        }, ensure_ascii=False).encode("utf-8")
        return make_http_response(200, "application/json; charset=utf-8", body)
    return None


class WavPcmExtractor:
    def __init__(self) -> None:
        self.header_done = False
        self.header_buf = bytearray()

    def feed(self, raw: bytes) -> bytes:
        if self.header_done:
            return raw
        self.header_buf.extend(raw)
        if len(self.header_buf) < 12:
            return b""
        if self.header_buf[:4] != b"RIFF":
            self.header_done = True
            out = bytes(self.header_buf)
            self.header_buf.clear()
            return out
        data_idx = self.header_buf.find(b"data", 12)
        if data_idx < 0:
            if len(self.header_buf) > 4096:
                self.header_done = True
                out = bytes(self.header_buf[44:]) if len(self.header_buf) > 44 else b""
                self.header_buf.clear()
                return out
            return b""
        data_start = data_idx + 8
        if len(self.header_buf) < data_start:
            return b""
        self.header_done = True
        out = bytes(self.header_buf[data_start:])
        self.header_buf.clear()
        return out


async def send_downlink_pcm_chunks(
    ws_conn: Any,
    raw_pcm: bytes,
    chunk_bytes: int,
    session: Optional[VoiceNodeSession],
    first_audio_sent: bool,
    t_start: float,
) -> Tuple[int, int, bool, bool]:
    chunks_sent = 0
    bytes_sent = 0
    ok = True
    for i in range(0, len(raw_pcm), chunk_bytes):
        chunk = raw_pcm[i:i + chunk_bytes]
        if len(chunk) % 2:
            chunk = chunk[:-1]
        if not chunk:
            continue
        try:
            if not ws_is_open(ws_conn):
                raise ConnectionError("voice node websocket is closed")
            await send_voice_node_binary(ws_conn, chunk)
            chunks_sent += 1
            bytes_sent += len(chunk)
            if session:
                session.playback_tail_until = time.time() + SETTINGS.playback_tail_ms / 1000.0
            if not first_audio_sent:
                first_audio_sent = True
                t_first_audio = time.time()
                print(f"[LATENCY] omni_first_audio={t_first_audio:.3f} elapsed={(t_first_audio - t_start):.3f}s", flush=True)
        except Exception as exc:
            clear_voice_ws_if_matches(ws_conn)
            print(f"[omni] ws send failed: {exc}")
            ok = False
            break
    return chunks_sent, bytes_sent, first_audio_sent, ok


async def handle_query_with_omni(client: mqtt.Client, text: str, ws_conn: Any) -> None:
    """Qwen-Omni 流式响应：text_delta 累积发 MQTT agent/history，
    audio_b64 解码后按 N 字节切块通过 WebSocket 下行推 voice_node 喇叭。"""
    print(f"[omni] query: {text}")
    state_ctx = json.dumps(latest_state, ensure_ascii=False) if latest_state else "无状态数据"
    vision_payload = latest_vision_for_voice()
    vision_ctx = json.dumps(vision_payload, ensure_ascii=False) if vision_payload else "无视觉识别数据"
    now_text = time.strftime("%Y-%m-%d %H:%M:%S %Z", time.localtime())
    system_prompt = (
        "你是智慧循环水养殖系统的语音助手。当前设备状态：\n"
        f"{state_ctx}\n"
        f"当前视觉识别结果：{vision_ctx}\n"
        f"当前本地时间：{now_text}\n"
        "如果用户问日期或时间，必须使用上面的当前本地时间回答。\n"
        "你没有实时联网搜索能力；不要声称刚刚查询了互联网。\n"
        "安全规则：water_level=low 时不要建议开水泵；传感器无效时不要建议开设备。\n"
        "只回答用户问到的内容，不要把所有温度、溶氧、水位、设备状态全部念出来。"
        "如果用户问摄像头、画面、鱼数量或颜色，就根据视觉识别结果回答。"
        "用简短口语化中文回答，不超过 50 字。"
        "不要添加寒暄、追问、反问或服务型结尾。"
        "禁止说“如果还有其他想和我说的，请告诉我呀”等类似句子。"
    )
    content_text = f"{system_prompt}\n用户语音文本：{text}"

    summary_zh = ""
    first_audio_sent = False
    t_start = time.time()
    chunk_bytes = SETTINGS.omni_audio_chunk_bytes
    audio_chunks_sent = 0
    audio_bytes_sent = 0
    audio_b64_pending = ""
    pcm_extractor = WavPcmExtractor()

    with ws_lock:
        session = current_voice_session if current_voice_session and current_voice_session.websocket is ws_conn else None
    if session:
        session.downlink_active = True
        session.playback_tail_until = time.time() + SETTINGS.playback_tail_ms / 1000.0
    if not await send_control_if_open(ws_conn, {"type": "playback_start"}):
        summary_zh = "语音节点连接已断开，请等待副板重连后再试。"
        publish_history(client, summary_zh, ascii_summary(summary_zh), "ai_done")
        if session:
            session.downlink_active = False
        print("[omni] voice node websocket is closed before playback_start")
        return

    try:
        async for text_delta, audio_b64 in qwen_omni_stream_async(content_text, SETTINGS.qwen_omni_voice, "wav"):
            if text_delta:
                summary_zh += text_delta
                print(f"[omni] text_delta: {text_delta}", flush=True)
            if audio_b64:
                audio_b64_pending += audio_b64
                decode_len = (len(audio_b64_pending) // 4) * 4
                if decode_len == 0:
                    continue
                try:
                    raw = base64.b64decode(audio_b64_pending[:decode_len])
                except Exception as exc:
                    print(f"[omni] base64 decode failed: {exc}")
                    audio_b64_pending = ""
                    continue
                audio_b64_pending = audio_b64_pending[decode_len:]
                raw = pcm_extractor.feed(raw)
                sent_chunks, sent_bytes, first_audio_sent, ok = await send_downlink_pcm_chunks(
                    ws_conn, raw, chunk_bytes, session, first_audio_sent, t_start
                )
                audio_chunks_sent += sent_chunks
                audio_bytes_sent += sent_bytes
                if not ok:
                    break
        if audio_b64_pending:
            try:
                padded = audio_b64_pending + ("=" * ((4 - len(audio_b64_pending) % 4) % 4))
                raw = pcm_extractor.feed(base64.b64decode(padded))
                sent_chunks, sent_bytes, first_audio_sent, _ = await send_downlink_pcm_chunks(
                    ws_conn, raw, chunk_bytes, session, first_audio_sent, t_start
                )
                audio_chunks_sent += sent_chunks
                audio_bytes_sent += sent_bytes
            except Exception as exc:
                print(f"[omni] final base64 decode failed: {exc}")
    except Exception as exc:
        print(f"[omni] stream error: {exc}")
        summary_zh = summary_zh or f"AI 处理失败：{exc}"
    finally:
        if session:
            session.downlink_active = False
            session.playback_tail_until = time.time() + SETTINGS.playback_tail_ms / 1000.0
        if not await send_control_if_open(ws_conn, {"type": "playback_end"}):
            print("[omni] voice node websocket is closed before playback_end")

    summary_ui = ascii_summary(summary_zh) if summary_zh else "AI query answered."
    publish_history(client, summary_zh, summary_ui, "ai_done")
    schedule_oled_ready(1.5)
    print(f"[omni] downlink audio chunks={audio_chunks_sent} bytes={audio_bytes_sent}")
    if audio_chunks_sent == 0:
        print(
            f"[omni] no audio returned; check model/voice. "
            f"model={SETTINGS.qwen_omni_model} voice={SETTINGS.qwen_omni_voice}"
        )
    print(f"[omni] done summary_zh='{summary_zh}' ui='{summary_ui}'")


def validate_hello(payload: Dict[str, Any]) -> Tuple[bool, str, VoiceNodeSession]:
    session = VoiceNodeSession(websocket=None, connected_at=time.time())
    if payload.get("type") != "hello":
        return False, "first text frame must be hello", session
    session.node_id = str(payload.get("node_id") or "unknown")
    session.protocol_version = int(payload.get("version") or 0)
    upstream = payload.get("upstream") or {}
    downstream = payload.get("downstream") or {}
    session.upstream_sample_rate = int(upstream.get("sample_rate") or 0)
    session.downstream_sample_rate = int(downstream.get("sample_rate") or 0)
    if session.protocol_version != 1:
        return False, "unsupported protocol version", session
    if upstream.get("encoding") != "pcm_s16le" or session.upstream_sample_rate != 16000 or upstream.get("channels") != 1:
        return False, "unsupported upstream format", session
    if downstream.get("encoding") != "pcm_s16le" or session.downstream_sample_rate != 24000 or downstream.get("channels") != 1:
        return False, "unsupported downstream format", session
    session.ready = True
    return True, "ok", session


async def handle_voice_node(websocket: websockets.WebSocketServerProtocol, path: Optional[str] = None) -> None:
    global current_voice_node_ws, current_voice_session
    if path is None:
        request = getattr(websocket, "request", None)
        path = getattr(request, "path", None) or getattr(websocket, "path", "")
    if path != SETTINGS.gateway_path:
        await websocket.close(code=1008, reason="bad path")
        return

    session = VoiceNodeSession(websocket=websocket, connected_at=time.time())
    with ws_lock:
        current_voice_node_ws = websocket
        current_voice_session = session
    print(f"[ws] voice node connected from {websocket.remote_address}")

    asr: Optional[DashScopeAsrSession] = None
    debug_wav: Optional[DebugWavWriter] = None
    total_bytes = 0
    dropped_echo = 0
    stat_samples = 0
    stat_abs_total = 0
    stat_peak_abs = 0
    last_log = time.time()
    try:
        if SETTINGS.require_hello:
            try:
                first = await asyncio.wait_for(websocket.recv(), timeout=5.0)
            except asyncio.TimeoutError:
                await websocket.close(code=1008, reason="hello timeout")
                return
            if not isinstance(first, str):
                await websocket.close(code=1008, reason="hello required")
                return
            try:
                payload = json.loads(first)
            except Exception:
                await websocket.close(code=1008, reason="bad hello json")
                return
            ok, reason, hello_session = validate_hello(payload)
            session.node_id = hello_session.node_id
            session.protocol_version = hello_session.protocol_version
            session.upstream_sample_rate = hello_session.upstream_sample_rate
            session.downstream_sample_rate = hello_session.downstream_sample_rate
            session.ready = ok
            await send_control(websocket, {"type": "hello_ack", "ok": ok, "reason": reason, "asr_mode": SETTINGS.asr_mode, "query_mode": SETTINGS.query_mode})
            if ok:
                await send_control(websocket, {"type": "oled_status", "phase": "ready", "ts": time.time()})
            print(f"[ws] hello node={session.node_id} ok={ok} reason={reason}")
            if not ok:
                await websocket.close(code=1008, reason=reason)
                return
        else:
            session.ready = True
        publish_call_state("voice_node_connected", {"node_id": session.node_id})

        asr = DashScopeAsrSession(MQTT_CLIENT) if SETTINGS.asr_mode == "dashscope" else None
        debug_wav = DebugWavWriter(session.node_id, session.upstream_sample_rate or 16000)

        async for message in websocket:
            if isinstance(message, str):
                print(f"[ws] text: {message}")
                handle_voice_node_text_frame(message)
                continue
            if len(message) == 0 or len(message) % 2 != 0 or len(message) > SETTINGS.max_pcm_frame_bytes:
                print(f"[ws] ignored invalid pcm frame len={len(message)}")
                continue
            now = time.time()
            if session.downlink_active or now < session.playback_tail_until:
                dropped_echo += 1
            else:
                samples, abs_total, peak_abs = pcm16_stats(message)
                total_bytes += len(message)
                stat_samples += samples
                stat_abs_total += abs_total
                if peak_abs > stat_peak_abs:
                    stat_peak_abs = peak_abs
                if debug_wav:
                    debug_wav.write(message)
                if asr:
                    asr.send(message)
                if phone_clients:
                    await broadcast_phone_pcm(message)

            if now - last_log >= 1.0:
                avg_abs = stat_abs_total // stat_samples if stat_samples else 0
                level = audio_level_label(avg_abs, stat_peak_abs)
                print(f"[ws] node={session.node_id} pcm bytes={total_bytes}, avg_abs={avg_abs}, peak_abs={stat_peak_abs}, level={level}, echo_drop={dropped_echo}, asr={SETTINGS.asr_mode}")
                total_bytes = 0
                dropped_echo = 0
                stat_samples = 0
                stat_abs_total = 0
                stat_peak_abs = 0
                last_log = now
    finally:
        if debug_wav:
            debug_wav.close()
        if asr:
            asr.stop()
        with ws_lock:
            if current_voice_node_ws is websocket:
                current_voice_node_ws = None
            if current_voice_session and current_voice_session.websocket is websocket:
                current_voice_session = None
        publish_call_state("voice_node_disconnected")
        print("[ws] voice node disconnected")


async def handle_gateway_ws(websocket: websockets.WebSocketServerProtocol, path: Optional[str] = None) -> None:
    if path is None:
        request = getattr(websocket, "request", None)
        path = getattr(request, "path", None) or getattr(websocket, "path", "")
    parsed = urlparse(path or "")
    if parsed.path == SETTINGS.phone_ws_path:
        await handle_phone_client(websocket, path)
        return
    await handle_voice_node(websocket, parsed.path)


def console_input_thread() -> None:
    print("[voice] console input enabled. Type Chinese commands such as: 打开气泵 / 当前水质怎么样")
    while True:
        try:
            line = input("voice> ").strip()
        except EOFError:
            return
        if line:
            recognized_text_queue.put(line)


def recognized_worker(client: mqtt.Client) -> None:
    while True:
        text = recognized_text_queue.get()
        try:
            handle_recognized_text(client, text)
        except Exception as exc:
            print(f"[voice] command handling failed: {exc}")


async def main() -> None:
    global main_loop, voice_node_send_lock
    main_loop = asyncio.get_running_loop()
    voice_node_send_lock = asyncio.Lock()

    print_startup_banner(
        "PC Voice Gateway",
        "ESP32-S3 voice node -> WebSocket PCM -> ASR/LLM -> MQTT command bridge",
        [
            ("MQTT prefix", SETTINGS.mqtt_prefix),
            ("WebSocket", f"ws://{SETTINGS.gateway_host}:{SETTINGS.gateway_port}{SETTINGS.gateway_path}"),
            ("Phone call", f"http://{SETTINGS.gateway_host}:{SETTINGS.gateway_port}{SETTINGS.call_page_path}/fishery-001"),
            ("ASR mode", SETTINGS.asr_mode),
            ("Query mode", SETTINGS.query_mode),
            ("Omni search", "on" if SETTINGS.omni_enable_search else "off"),
        ],
    )
    print(f"[gateway] MQTT prefix: {SETTINGS.mqtt_prefix}")
    print(f"[gateway] WebSocket: ws://{SETTINGS.gateway_host}:{SETTINGS.gateway_port}{SETTINGS.gateway_path}")
    print(f"[gateway] phone page: http://{SETTINGS.gateway_host}:{SETTINGS.gateway_port}{SETTINGS.call_page_path}/fishery-001")
    print(f"[gateway] phone ws: ws://{SETTINGS.gateway_host}:{SETTINGS.gateway_port}{SETTINGS.phone_ws_path}")
    print(f"[gateway] ASR mode: {SETTINGS.asr_mode}")
    print(f"[gateway] query mode: {SETTINGS.query_mode}"
          + (f" (model={SETTINGS.qwen_omni_model}, voice={SETTINGS.qwen_omni_voice})"
             if SETTINGS.query_mode == "qwen-omni" else ""))
    if SETTINGS.query_mode == "qwen-omni":
        print(f"[gateway] omni web search: {'enabled' if SETTINGS.omni_enable_search else 'disabled'}")

    threading.Thread(target=recognized_worker, args=(MQTT_CLIENT,), daemon=True).start()
    if SETTINGS.asr_mode in ("console", "mock"):
        threading.Thread(target=console_input_thread, daemon=True).start()

    async with websockets.serve(
        handle_gateway_ws,
        SETTINGS.gateway_host,
        SETTINGS.gateway_port,
        process_request=process_http_request,
    ):
        await asyncio.Future()


MQTT_CLIENT = create_mqtt_client()

if __name__ == "__main__":
    try:
        asyncio.run(main())
    finally:
        MQTT_CLIENT.loop_stop()
        MQTT_CLIENT.disconnect()
