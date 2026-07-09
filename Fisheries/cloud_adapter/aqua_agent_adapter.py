import json
import os
import queue
import re
import ssl
import threading
import time
import uuid
from dataclasses import dataclass
from typing import Any, Dict, List, Optional, Set, Tuple, Union

import paho.mqtt.client as mqtt
import requests
from dotenv import load_dotenv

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
    qwenpaw_api: str = os.getenv("QWENPAW_API", "http://127.0.0.1:8088/api/console/chat")
    qwenpaw_agent_id: str = os.getenv("QWENPAW_AGENT_ID", "default")
    qwenpaw_user_id: str = os.getenv("QWENPAW_USER_ID", "fishery-agent")
    qwenpaw_session_id: str = os.getenv("QWENPAW_SESSION_ID", "fishery-001")
    qwenpaw_channel: str = os.getenv("QWENPAW_CHANNEL", "console")
    # LLM 后端：dashscope（直连 Qwen-Flash，推荐）或 qwenpaw（本地 Desktop 中转，调试期 fallback）
    llm_backend: str = os.getenv("LLM_BACKEND", "dashscope").lower()
    dashscope_api_key: str = os.getenv("DASHSCOPE_API_KEY", "")
    dashscope_qwen_model: str = os.getenv("DASHSCOPE_QWEN_MODEL", "qwen-flash")
    # OpenAI 兼容 API base URL。默认公共端点；填专属网关域名走专属带宽。
    compatible_base_url: str = os.getenv(
        "DASHSCOPE_COMPATIBLE_BASE_URL",
        "https://dashscope.aliyuncs.com/compatible-mode/v1",
    )
    min_command_interval_sec: int = int(os.getenv("MIN_COMMAND_INTERVAL_SEC", "30"))
    health_check_interval_sec: int = int(os.getenv("HEALTH_CHECK_INTERVAL_SEC", "60"))
    agent_trigger_cooldown_sec: int = int(os.getenv("AGENT_TRIGGER_COOLDOWN_SEC", "30"))
    qwenpaw_timeout_sec: int = int(os.getenv("QWENPAW_TIMEOUT_SEC", "45"))
    dashscope_timeout_sec: int = int(os.getenv("DASHSCOPE_TIMEOUT_SEC", "30"))
    voice_input_mode: str = os.getenv("VOICE_INPUT_MODE", "console").lower()
    voice_language: str = os.getenv("VOICE_LANGUAGE", "zh-CN")
    voice_phrase_time_limit_sec: int = int(os.getenv("VOICE_PHRASE_TIME_LIMIT_SEC", "5"))


SETTINGS = Settings()
TOPIC_STATE = f"{SETTINGS.mqtt_prefix}/state"
TOPIC_EVENT = f"{SETTINGS.mqtt_prefix}/event"
TOPIC_CMD = f"{SETTINGS.mqtt_prefix}/cmd"
TOPIC_CMD_ACK = f"{SETTINGS.mqtt_prefix}/cmd_ack"
TOPIC_AGENT_HISTORY = f"{SETTINGS.mqtt_prefix}/agent/history"


latest_state: Optional[Dict[str, Any]] = None
last_health_check = 0.0
last_command: Optional[Tuple[str, bool]] = None
last_command_time = 0.0
agent_jobs: queue.Queue = queue.Queue(maxsize=1)
agent_job_lock = threading.Lock()
queued_or_running_triggers: Set[str] = set()
last_agent_trigger_time: Dict[str, float] = {}


def device_name(target: Any) -> str:
    if target == "air":
        return "气泵"
    if target == "water":
        return "水泵"
    return str(target)


def onoff_text(on: Any) -> str:
    if on is True:
        return "开启"
    if on is False:
        return "关闭"
    return str(on)


def trigger_ui_summary(trigger: str) -> str:
    if trigger == "low_oxygen_alarm":
        return "Low oxygen detected. Air pump check requested."
    if trigger == "low_water_level":
        return "Low water level detected. Water pump protected."
    if trigger == "temperature_alarm":
        return "Temperature alarm detected."
    if trigger == "sensor_invalid":
        return "Sensor data invalid. Control action blocked."
    if trigger == "health_check":
        return "AI health check completed."
    if trigger.startswith("voice_query:"):
        return "Voice query handled by AI."
    if trigger.startswith("device_event:"):
        return "Device event reviewed by AI."
    return "AI diagnosis completed."


def voice_id_for_trigger(trigger: str) -> Optional[str]:
    if trigger == "low_oxygen_alarm":
        return "low_oxygen_alarm"
    if trigger == "low_water_level":
        return "water_low_reject"
    if trigger == "sensor_invalid":
        return "sensor_invalid"
    if trigger == "health_check":
        return "ai_done"
    return None


def ui_ascii(text: Any, fallback: str = "AI event") -> str:
    cleaned = str(text).encode("ascii", errors="ignore").decode("ascii").strip()
    return cleaned or fallback


def build_prompt(state: Dict[str, Any], trigger: str) -> str:
    return f"""/no_think
Do not enter deep-thinking mode. Do not output reasoning, hidden chain-of-thought, Markdown, or code fences.
Return one final JSON object immediately.

你是智慧循环水养殖监测与控制 Agent。你会收到 ESP32 上报的实时状态和触发原因。
你最多只能建议一个安全动作。ESP32 是最终安全裁决者。

输出要求：
- summary_zh 使用中文，用于电脑终端显示。
- summary_ui 使用英文 ASCII，用于 ESP32 LVGL 小屏日志。
- action 为 null，或包含 target/on/reason_zh/reason。
- target 只能是 "air" 或 "water"。

安全规则：
- water_level 为 "low" 时，不要请求开启水泵。
- temperature_valid 为 false 或 ads_ok 为 false 时，不要请求开启任何设备。
- 低溶氧时优先建议开启气泵 air。
- 不需要控制动作时，action 必须为 null。

允许的 JSON 格式：
{{
  "summary_zh": "中文简短诊断",
  "summary_ui": "Short English diagnosis for LVGL",
  "action": {{
    "target": "air|water",
    "on": true,
    "reason_zh": "中文简短原因",
    "reason": "Short English reason"
  }} | null
}}

触发原因: {trigger}
设备状态:
{json.dumps(state, ensure_ascii=False)}
""".strip()


def call_qwenpaw(prompt: str) -> str:
    payload = {
        "channel": SETTINGS.qwenpaw_channel,
        "user_id": SETTINGS.qwenpaw_user_id,
        "session_id": SETTINGS.qwenpaw_session_id,
        "input": [
            {
                "role": "user",
                "content": [{"type": "text", "text": prompt}],
            }
        ],
    }
    response = requests.post(
        SETTINGS.qwenpaw_api,
        json=payload,
        headers={
            "Accept": "text/event-stream",
            "Content-Type": "application/json",
            "X-Agent-Id": SETTINGS.qwenpaw_agent_id,
        },
        stream=True,
        timeout=SETTINGS.qwenpaw_timeout_sec,
    )
    response.raise_for_status()

    chunks: List[str] = []
    last_output_text = ""
    for raw_line in response.iter_lines(decode_unicode=True):
        if not raw_line or not raw_line.startswith("data:"):
            continue
        data = raw_line[5:].strip()
        if data == "[DONE]":
            break
        try:
            event = json.loads(data)
        except json.JSONDecodeError:
            continue
        text = extract_response_text(event)
        if text:
            last_output_text = text
            continue
        chunks.extend(extract_delta_text(event))
    return (last_output_text or "".join(chunks)).strip()


def call_dashscope_qwen(prompt: str) -> str:
    """直连 DashScope OpenAI 兼容 API 调 qwen-flash，替代 QwenPaw Desktop 中转。"""
    if not SETTINGS.dashscope_api_key:
        raise RuntimeError("DASHSCOPE_API_KEY 未配置，无法走 dashscope 后端")
    response = requests.post(
        f"{SETTINGS.compatible_base_url}/chat/completions",
        json={
            "model": SETTINGS.dashscope_qwen_model,
            "messages": [{"role": "user", "content": prompt}],
            "max_tokens": 500,
            "temperature": 0.1,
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


def call_llm(prompt: str) -> str:
    """LLM 后端分发：dashscope 直连（推荐）或 qwenpaw 本地中转（fallback）。"""
    if SETTINGS.llm_backend == "qwenpaw":
        return call_qwenpaw(prompt)
    return call_dashscope_qwen(prompt)


def extract_response_text(event: Dict[str, Any]) -> str:
    output = event.get("output")
    if not isinstance(output, list):
        return ""

    text: List[str] = []
    for message in output:
        if not isinstance(message, dict):
            continue
        content = message.get("content")
        if not isinstance(content, list):
            continue
        for part in content:
            if isinstance(part, dict) and part.get("type") == "text" and isinstance(part.get("text"), str):
                text.append(part["text"])
    return "".join(text)


def extract_delta_text(value: Any) -> List[str]:
    if isinstance(value, dict):
        text = []
        if value.get("type") == "text_delta" and isinstance(value.get("text"), str):
            text.append(value["text"])
        if value.get("type") == "text" and isinstance(value.get("text"), str) and "output" not in value:
            text.append(value["text"])
        for child in value.values():
            text.extend(extract_delta_text(child))
        return text
    if isinstance(value, list):
        text = []
        for item in value:
            text.extend(extract_delta_text(item))
        return text
    return []


def parse_agent_json(text: str) -> Optional[Dict[str, Any]]:
    fenced = re.search(r"```(?:json)?\s*(\{.*?\})\s*```", text, flags=re.S)
    candidates = [fenced.group(1)] if fenced else []
    candidates.append(text)

    for candidate in candidates:
        candidate = candidate.strip()
        if not candidate:
            continue
        try:
            return json.loads(candidate)
        except json.JSONDecodeError:
            pass

        for start in [m.start() for m in re.finditer(r"\{", candidate)]:
            for end in range(len(candidate), start, -1):
                try:
                    return json.loads(candidate[start:end])
                except json.JSONDecodeError:
                    continue
    return None


def is_safe_action(state: Dict[str, Any], action: Dict[str, Any]) -> Tuple[bool, str, str]:
    target = action.get("target")
    on = action.get("on")
    if target not in ("air", "water") or not isinstance(on, bool):
        return False, "invalid action", "动作格式无效"
    if on and (not state.get("temperature_valid", False) or not state.get("ads_ok", False)):
        return False, "sensor invalid", "传感器数据无效"
    if target == "water" and on and state.get("water_level") == "low":
        return False, "low water protection", "低水位保护"
    return True, "ok", "通过"


def publish_history(client: mqtt.Client, summary: str, action: Optional[str] = None, voice_id: Optional[str] = None) -> None:
    payload = {"summary": ui_ascii(summary)}
    if action:
        payload["action"] = action
    if voice_id:
        payload["voice_id"] = voice_id
    client.publish(TOPIC_AGENT_HISTORY, json.dumps(payload), qos=1)


def publish_command(client: mqtt.Client, target: str, on: bool, reason: str, source: str) -> None:
    command = {
        "request_id": f"{source}-{uuid.uuid4().hex[:10]}",
        "target": target,
        "on": on,
        "source": source,
        "reason": ui_ascii(reason, f"{source} command"),
    }
    client.publish(TOPIC_CMD, json.dumps(command), qos=1)
    print(f"[MQTT] 已下发命令：{device_name(target)} {onoff_text(on)}，request_id={command['request_id']}")


def publish_mode_command(client: mqtt.Client, mode: str, reason: str, source: str) -> None:
    command = {
        "request_id": f"{source}-{uuid.uuid4().hex[:10]}",
        "mode": mode,
        "source": source,
        "reason": ui_ascii(reason, f"{source} mode command"),
    }
    client.publish(TOPIC_CMD, json.dumps(command), qos=1)
    print(f"[MQTT] 已下发模式命令：{mode}，request_id={command['request_id']}")


def maybe_publish_command(client: mqtt.Client, state: Dict[str, Any], action: Dict[str, Any]) -> None:
    global last_command, last_command_time

    current_state = latest_state or state
    safe, reason_en, reason_zh = is_safe_action(current_state, action)
    if not safe:
        print(f"[适配器] 已拒绝动作：{reason_zh}，动作={action}")
        publish_history(
            client,
            f"Adapter refused action: {reason_en}",
            "refused",
            "water_low_reject" if reason_en == "low water protection" else None,
        )
        return

    target = action["target"]
    on = action["on"]
    if on and target == "air" and current_state.get("air_on"):
        print("[适配器] 气泵已经开启，跳过重复开启建议")
        return
    if on and target == "water" and current_state.get("water_on"):
        print("[适配器] 水泵已经开启，跳过重复开启建议")
        return

    now = time.time()
    command_key = (target, on)
    if last_command == command_key and now - last_command_time < SETTINGS.min_command_interval_sec:
        print(f"[适配器] 跳过重复命令：{device_name(target)} {onoff_text(on)}")
        return

    last_command = command_key
    last_command_time = now
    publish_command(client, target, on, str(action.get("reason") or "agent command"), "qwenpaw")
    publish_history(client, f"Command sent: {target} {'on' if on else 'off'}", "cmd")


def apply_fast_control_rules(client: mqtt.Client, state: Dict[str, Any], trigger: str) -> None:
    if trigger != "low_oxygen_alarm":
        return
    if state.get("air_on"):
        return
    if not state.get("temperature_valid", False) or not state.get("ads_ok", False):
        return

    action = {
        "target": "air",
        "on": True,
        "reason_zh": "本地快速规则：溶氧过低，立即开启气泵",
        "reason": "Local fast rule: low oxygen, start air pump",
    }
    print("[快速规则] 溶氧过低，立即请求开启气泵；AI 诊断将在后台完成")
    maybe_publish_command(client, state, action)


def run_agent_cycle(client: mqtt.Client, state: Dict[str, Any], trigger: str) -> None:
    prompt = build_prompt(state, trigger)
    print(f"\n[AI] 触发原因：{trigger} (backend={SETTINGS.llm_backend})")
    try:
        answer = call_llm(prompt)
    except Exception as exc:
        print(f"[AI] LLM 调用失败：{exc}")
        publish_history(client, f"LLM call failed: {exc}", "error")
        return

    print(f"[AI] 原始回复：{answer}")
    parsed = parse_agent_json(answer)
    if not parsed:
        print("[AI] 无法解析 JSON 回复")
        publish_history(client, trigger_ui_summary(trigger), "diagnosis", voice_id_for_trigger(trigger))
        return

    summary_zh = str(parsed.get("summary_zh") or parsed.get("summary") or "AI 诊断完成")
    summary_ui = str(parsed.get("summary_ui") or trigger_ui_summary(trigger))
    print(f"[AI] 诊断摘要：{summary_zh}")
    print(f"[AI] 屏幕日志英文：{summary_ui}")
    publish_history(client, summary_ui, "diagnosis", voice_id_for_trigger(trigger))

    action = parsed.get("action")
    if isinstance(action, dict):
        reason_zh = action.get("reason_zh") or action.get("reason") or ""
        print(f"[AI] 建议动作：{device_name(action.get('target'))} {onoff_text(action.get('on'))}，原因：{reason_zh}")
        maybe_publish_command(client, state, action)
    else:
        print("[AI] 建议动作：无")


def enqueue_agent_cycle(state: Dict[str, Any], trigger: str) -> None:
    now = time.time()
    with agent_job_lock:
        if trigger in queued_or_running_triggers:
            return
        last_time = last_agent_trigger_time.get(trigger, 0.0)
        if now - last_time < SETTINGS.agent_trigger_cooldown_sec:
            return
        last_agent_trigger_time[trigger] = now
        queued_or_running_triggers.add(trigger)

    try:
        agent_jobs.put_nowait((dict(state), trigger))
        print(f"[AI] 已加入诊断队列：{trigger}")
    except queue.Full:
        try:
            _, dropped_trigger = agent_jobs.get_nowait()
            agent_jobs.task_done()
            with agent_job_lock:
                queued_or_running_triggers.discard(dropped_trigger)
            print(f"[AI] 已丢弃旧诊断任务，保留最新触发：{trigger}")
        except queue.Empty:
            pass
        try:
            agent_jobs.put_nowait((dict(state), trigger))
            print(f"[AI] 已更新诊断队列：{trigger}")
            return
        except queue.Full:
            pass
        with agent_job_lock:
            queued_or_running_triggers.discard(trigger)
        print(f"[AI] 诊断队列已满，丢弃触发：{trigger}")


def agent_worker(client: mqtt.Client) -> None:
    while True:
        state, trigger = agent_jobs.get()
        try:
            run_agent_cycle(client, state, trigger)
        finally:
            with agent_job_lock:
                queued_or_running_triggers.discard(trigger)
            agent_jobs.task_done()


def should_trigger_agent(state: Dict[str, Any]) -> Tuple[bool, str]:
    global last_health_check

    if state.get("low_oxygen_alarm"):
        return True, "low_oxygen_alarm"
    if state.get("water_level") == "low":
        return True, "low_water_level"
    if state.get("temp_low_alarm") or state.get("temp_high_alarm"):
        return True, "temperature_alarm"
    if not state.get("temperature_valid", True) or not state.get("ads_ok", True):
        return True, "sensor_invalid"

    now = time.time()
    if now - last_health_check >= SETTINGS.health_check_interval_sec:
        last_health_check = now
        return True, "health_check"
    return False, ""


def normalize_command_text(text: str) -> str:
    return re.sub(r"[\s，。,.!?！？：:]+", "", text.strip().lower())


def parse_local_voice_command(text: str) -> Tuple[str, Optional[Union[Dict[str, Any], str]]]:
    normalized = normalize_command_text(text)
    if not normalized:
        return "none", None

    if any(word in normalized for word in ("为什么水泵不能启动", "水泵为什么不能启动", "为什么不能开水泵")):
        return "query", "voice_query:why_water_pump_blocked"

    if any(word in normalized for word in ("打开气泵", "开启气泵", "启动气泵", "开气泵")):
        return "control", {"target": "air", "on": True, "reason": "PC voice command: air on"}
    if any(word in normalized for word in ("关闭气泵", "停止气泵", "关气泵")):
        return "control", {"target": "air", "on": False, "reason": "PC voice command: air off"}
    if any(word in normalized for word in ("打开水泵", "开启水泵", "启动水泵", "开水泵")):
        return "control", {"target": "water", "on": True, "reason": "PC voice command: water on"}
    if any(word in normalized for word in ("关闭水泵", "停止水泵", "关水泵")):
        return "control", {"target": "water", "on": False, "reason": "PC voice command: water off"}
    if any(word in normalized for word in ("自动模式", "切换自动", "进入自动")):
        return "mode", "auto"
    if any(word in normalized for word in ("手动模式", "切换手动", "进入手动")):
        return "mode", "manual"

    if any(word in normalized for word in ("当前水质", "水质怎么样", "现在水质", "状态怎么样", "当前状态")):
        return "query", "voice_query:water_quality"
    if any(word in normalized for word in ("有没有告警", "当前告警", "是否告警", "有告警吗")):
        return "query", "voice_query:alarm_status"

    return "query", f"voice_query:{text}"


def handle_local_voice_text(client: mqtt.Client, text: str) -> None:
    state = latest_state or {}
    kind, payload = parse_local_voice_command(text)
    if kind == "none":
        return

    print(f"[语音] 识别文本：{text}")
    if kind == "control" and isinstance(payload, dict):
        safe, reason_en, reason_zh = is_safe_action(state, payload)
        if not safe:
            print(f"[语音] 已拒绝：{reason_zh}")
            publish_history(
                client,
                f"Voice command refused: {reason_en}",
                "voice_refused",
                "water_low_reject" if reason_en == "low water protection" else "sensor_invalid",
            )
            return
        publish_command(client, payload["target"], payload["on"], payload["reason"], "voice")
        publish_history(client, f"Voice command: {payload['target']} {'on' if payload['on'] else 'off'}", "voice_cmd")
        return

    if kind == "mode" and isinstance(payload, str):
        publish_mode_command(client, payload, f"PC voice command: {payload} mode", "voice")
        publish_history(client, f"Voice mode command: {payload}", "voice_cmd")
        return

    if kind == "query":
        trigger = str(payload)
        if state:
            enqueue_agent_cycle(state, trigger)
        else:
            print("[语音] 还没有收到 ESP32 状态，暂不能诊断")
            publish_history(client, "Voice query received before state is available.", "voice_query", "has_alarm")


def console_voice_worker(client: mqtt.Client) -> None:
    print("[语音] 控制台语音文本入口已开启。可输入：打开气泵 / 关闭气泵 / 当前水质怎么样 / 为什么水泵不能启动 / 当前有没有告警")
    while True:
        try:
            text = input("voice> ").strip()
        except EOFError:
            return
        except Exception as exc:
            print(f"[语音] 控制台输入异常：{exc}")
            time.sleep(1)
            continue
        handle_local_voice_text(client, text)


def microphone_voice_worker(client: mqtt.Client) -> None:
    try:
        import speech_recognition as sr
    except ImportError:
        print("[语音] 未安装 SpeechRecognition，麦克风模式不可用；请 pip install SpeechRecognition，并安装 PyAudio。")
        return

    recognizer = sr.Recognizer()
    try:
        microphone = sr.Microphone()
    except Exception as exc:
        print(f"[语音] 打开麦克风失败：{exc}")
        return

    with microphone as source:
        print("[语音] 正在校准环境噪声...")
        recognizer.adjust_for_ambient_noise(source, duration=1)

    print("[语音] 麦克风监听已开启。")
    while True:
        try:
            with microphone as source:
                audio = recognizer.listen(source, timeout=None, phrase_time_limit=SETTINGS.voice_phrase_time_limit_sec)
            text = recognizer.recognize_google(audio, language=SETTINGS.voice_language)
            handle_local_voice_text(client, text)
        except sr.UnknownValueError:
            print("[语音] 未识别到有效命令")
        except Exception as exc:
            print(f"[语音] 识别异常：{exc}")
            time.sleep(1)


def start_voice_input(client: mqtt.Client) -> None:
    mode = SETTINGS.voice_input_mode
    if mode in ("off", "none", "false", "0"):
        print("[语音] PC 语音/文本入口已关闭")
        return
    if mode == "speech":
        threading.Thread(target=microphone_voice_worker, args=(client,), daemon=True, name="voice_microphone").start()
        return
    threading.Thread(target=console_voice_worker, args=(client,), daemon=True, name="voice_console").start()


def on_connect(client: mqtt.Client, userdata: Any, flags: Dict[str, Any], reason_code: int, properties: Any = None) -> None:
    print(f"[MQTT] 已连接：{reason_code}")
    client.subscribe([(TOPIC_STATE, 1), (TOPIC_EVENT, 1), (TOPIC_CMD_ACK, 1)])


def on_message(client: mqtt.Client, userdata: Any, message: mqtt.MQTTMessage) -> None:
    global latest_state
    try:
        payload = json.loads(message.payload.decode("utf-8"))
    except json.JSONDecodeError:
        print(f"[MQTT] 收到无效 JSON，主题：{message.topic}")
        return

    if message.topic == TOPIC_STATE:
        latest_state = payload
        trigger, reason = should_trigger_agent(payload)
        if trigger:
            apply_fast_control_rules(client, payload, reason)
            enqueue_agent_cycle(payload, reason)
    elif message.topic == TOPIC_CMD_ACK:
        print(f"[MQTT] 命令回执：{payload}")
        publish_history(client, f"Command ack: {payload}", "ack")
    elif message.topic == TOPIC_EVENT:
        event_type = payload.get("type")
        if event_type in ("warning", "alarm"):
            state = latest_state or {}
            enqueue_agent_cycle(state, f"device_event:{payload.get('message', event_type)}")


def main() -> None:
    if not SETTINGS.mqtt_host:
        raise SystemExit("MQTT_HOST is required. Copy .env.example to .env and fill it.")

    print_startup_banner(
        "Aqua Agent Adapter",
        "MQTT telemetry -> safety-aware AI diagnosis -> local command arbitration",
        [
            ("MQTT broker", f"{SETTINGS.mqtt_host}:{SETTINGS.mqtt_port}"),
            ("Topic prefix", SETTINGS.mqtt_prefix),
            ("LLM backend", SETTINGS.llm_backend),
            ("Voice input", SETTINGS.voice_input_mode),
            ("Health check", f"{SETTINGS.health_check_interval_sec}s"),
        ],
    )

    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2, client_id=f"qwenpaw-adapter-{uuid.uuid4().hex[:8]}")
    if SETTINGS.mqtt_username:
        client.username_pw_set(SETTINGS.mqtt_username, SETTINGS.mqtt_password)
    if SETTINGS.mqtt_tls:
        client.tls_set(cert_reqs=ssl.CERT_REQUIRED)

    client.on_connect = on_connect
    client.on_message = on_message
    print(f"[MQTT] 正在连接：{SETTINGS.mqtt_host}:{SETTINGS.mqtt_port}，主题前缀={SETTINGS.mqtt_prefix}")
    client.connect(SETTINGS.mqtt_host, SETTINGS.mqtt_port, keepalive=60)
    threading.Thread(target=agent_worker, args=(client,), daemon=True, name="agent_worker").start()
    start_voice_input(client)
    client.loop_forever()


if __name__ == "__main__":
    main()
