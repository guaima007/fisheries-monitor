"""
DashScope 三模型调用测试脚本
==========================

不接 ESP32 板子，单独验证：
  1. Qwen-Flash 文本 LLM（流 C 传感器告警诊断用的模型）
  2. Qwen-Omni-Turbo 多模态流式（流 B 语音对话+TTS 用的模型）
  3. Paraformer real-time-v2 ASR（流式语音识别）

读 .env 配置，直接调 DashScope API。
用法：
  cd cloud_adapter
  .\\.venv\\Scripts\\Activate.ps1
  python test_dashscope.py
"""

import base64
import json
import os
import sys
import time
import wave
from typing import Optional

from dotenv import load_dotenv

from terminal_style import install_pretty_print, print_kv, print_result, print_section, print_startup_banner

load_dotenv()
install_pretty_print()

API_KEY = os.getenv("DASHSCOPE_API_KEY", "")
COMPATIBLE_URL = os.getenv(
    "DASHSCOPE_COMPATIBLE_BASE_URL",
    "https://dashscope.aliyuncs.com/compatible-mode/v1",
)
WS_URL = os.getenv(
    "DASHSCOPE_WEBSOCKET_BASE_URL",
    "wss://dashscope.aliyuncs.com/api-ws/v1/inference",
)
QWEN_TEXT_MODEL = os.getenv("DASHSCOPE_QWEN_MODEL", "qwen-flash")
QWEN_OMNI_MODEL = os.getenv("DASHSCOPE_QWEN_OMNI_MODEL", "qwen-omni-turbo")
QWEN_VOICE = os.getenv("DASHSCOPE_QWEN_VOICE", "Cherry")
ASR_MODEL = os.getenv("DASHSCOPE_ASR_MODEL", "paraformer-realtime-v2")


def banner(title: str) -> None:
    print_section(title)


def show_config() -> None:
    print_kv("API_KEY", f"{API_KEY[:12]}...{API_KEY[-4:] if len(API_KEY) > 16 else ''}")
    print_kv("Compatible URL", COMPATIBLE_URL)
    print_kv("WebSocket URL", WS_URL)
    print_kv("Text model", QWEN_TEXT_MODEL)
    print_kv("Omni model", QWEN_OMNI_MODEL)
    print_kv("Omni voice", QWEN_VOICE)
    print_kv("ASR model", ASR_MODEL)
    if not API_KEY:
        print("\n[FAIL] DASHSCOPE_API_KEY 未配置，请填 .env")
        sys.exit(1)


# ============ 测试 1: Qwen-Flash 文本 LLM ============

def test_qwen_flash() -> bool:
    banner(f"测试 1: Qwen-Flash 文本 LLM ({QWEN_TEXT_MODEL})")
    print(f"  POST {COMPATIBLE_URL}/chat/completions")
    try:
        import requests
    except ImportError:
        print("  [SKIP] requests 未装")
        return False

    t0 = time.time()
    try:
        resp = requests.post(
            f"{COMPATIBLE_URL}/chat/completions",
            json={
                "model": QWEN_TEXT_MODEL,
                "messages": [{"role": "user", "content": "用一句话介绍 ESP32-S3"}],
            },
            headers={
                "Authorization": f"Bearer {API_KEY}",
                "Content-Type": "application/json",
            },
            timeout=30,
        )
        elapsed = time.time() - t0
        if resp.status_code != 200:
            print(f"  [FAIL] HTTP {resp.status_code}: {resp.text[:300]}")
            return False
        data = resp.json()
        content = data["choices"][0]["message"]["content"]
        print(f"  [OK]  {elapsed:.2f}s 返回")
        print(f"  回答: {content[:200]}")
        return True
    except Exception as exc:
        print(f"  [FAIL] 异常: {exc}")
        return False


# ============ 测试 2: Qwen-Omni-Turbo 多模态流式 ============

def test_qwen_omni() -> bool:
    banner(f"测试 2: Qwen-Omni-Turbo 流式（{QWEN_OMNI_MODEL}, voice={QWEN_VOICE}）")
    print(f"  POST {COMPATIBLE_URL}/chat/completions  (modalities=text+audio)")
    try:
        from openai import OpenAI
    except ImportError:
        print("  [SKIP] openai 未装，跑 pip install openai")
        return False

    client = OpenAI(api_key=API_KEY, base_url=COMPATIBLE_URL)
    t0 = time.time()
    text_acc = ""
    audio_bytes = 0
    first_audio_t: Optional[float] = None
    try:
        completion = client.chat.completions.create(
            model=QWEN_OMNI_MODEL,
            messages=[{"role": "user", "content": [{"type": "text", "text": "用一句话说你好"}]}],
            modalities=["text", "audio"],
            audio={"voice": QWEN_VOICE, "format": "wav"},
            stream=True,
            stream_options={"include_usage": True},
            extra_body={"enable_thinking": False},
        )
        for chunk in completion:
            if not getattr(chunk, "choices", None):
                continue
            c0 = chunk.choices[0]
            delta = getattr(c0, "delta", None)
            if delta:
                if getattr(delta, "content", None):
                    text_acc += delta.content
                if getattr(delta, "audio", None):
                    aud = delta.audio
                    b64 = aud.get("data") if isinstance(aud, dict) else getattr(aud, "data", None)
                    if b64:
                        audio_bytes += len(base64.b64decode(b64))
                        if first_audio_t is None:
                            first_audio_t = time.time() - t0
        elapsed = time.time() - t0
        if first_audio_t is None:
            first_audio_t = 0.0
        print(f"  [OK]  总耗时 {elapsed:.2f}s，首音频块 {first_audio_t:.2f}s")
        print(f"  文本: {text_acc[:200]}")
        print(f"  音频: 共 {audio_bytes} 字节 (含 WAV header)")
        return bool(text_acc or audio_bytes)
    except Exception as exc:
        print(f"  [FAIL] 异常: {exc}")
        return False


# ============ 测试 3: Paraformer real-time ASR ============

def make_sine_wav(path: str, duration_sec: float = 1.0, freq: int = 440) -> None:
    """生成一个 16kHz/16bit/mono 的正弦波 WAV，仅用于测 WebSocket 连通。
    实际识别不会出文字（正弦波不是语音），但能验证握手 + 鉴权成功。"""
    import struct
    import math
    sr = 16000
    n = int(sr * duration_sec)
    with wave.open(path, "wb") as w:
        w.setnchannels(1)
        w.setsampwidth(2)
        w.setframerate(sr)
        for i in range(n):
            v = int(8000 * math.sin(2 * math.pi * freq * i / sr))
            w.writeframesraw(struct.pack("<h", v))


def test_paraformer_asr() -> bool:
    banner(f"测试 3: Paraformer real-time ASR ({ASR_MODEL})")
    print(f"  WebSocket: {WS_URL}")
    try:
        import dashscope
        from dashscope.audio.asr import Recognition, RecognitionCallback, RecognitionResult
    except ImportError:
        print("  [SKIP] dashscope 未装，跑 pip install dashscope")
        return False

    dashscope.api_key = API_KEY

    state = {"opened": False, "errors": [], "events": 0, "complete": False}

    class CB(RecognitionCallback):
        def on_open(self):
            state["opened"] = True
            print("  [INFO] WebSocket 已连接，鉴权通过")
        def on_event(self, result: RecognitionResult):
            state["events"] += 1
        def on_complete(self):
            state["complete"] = True
        def on_error(self, result):
            state["errors"].append(str(result))
        def on_close(self):
            pass

    # 生成 1 秒正弦波当 dummy 音频
    wav_path = "/tmp/test_sine.wav" if os.name != "nt" else os.path.join(os.environ.get("TEMP", "."), "test_sine.wav")
    try:
        make_sine_wav(wav_path, 1.0)
    except Exception as exc:
        print(f"  [FAIL] 生成测试音频失败: {exc}")
        return False

    with wave.open(wav_path, "rb") as w:
        frames = w.readframes(w.getnframes())

    t0 = time.time()
    try:
        recognition = Recognition(
            model=ASR_MODEL,
            format="pcm",
            sample_rate=16000,
            callback=CB(),
        )
        recognition.start()
        # 分块送 100ms 一块
        chunk = 1600  # 16kHz*16bit*0.1s = 3200B? 实际 1600 samples * 2B = 3200B
        # 上面 chunk 是 samples 数；转 bytes
        chunk_bytes = 3200
        for i in range(0, len(frames), chunk_bytes):
            recognition.send_audio_frame(frames[i:i+chunk_bytes])
            time.sleep(0.05)  # 模拟实时流
        time.sleep(0.5)  # 等 final
        recognition.stop()
        elapsed = time.time() - t0
    except Exception as exc:
        print(f"  [FAIL] 异常: {exc}")
        return False
    finally:
        try: os.remove(wav_path)
        except: pass

    if state["errors"]:
        print(f"  [FAIL] SDK 报错: {state['errors'][0][:300]}")
        return False
    if not state["opened"]:
        print(f"  [FAIL] WebSocket 未连接（鉴权失败？）")
        return False
    print(f"  [OK]  {elapsed:.2f}s，握手成功，收到 {state['events']} 个事件")
    print(f"  （正弦波非语音，识别不出文字是正常的；握手+鉴权通过即说明 ASR 可用）")
    return True


# ============ 主入口 ============

def main() -> None:
    print_startup_banner(
        "DashScope Integration Test",
        "Text LLM, Omni streaming audio, and Paraformer ASR connectivity checks",
        [
            ("Compatible URL", COMPATIBLE_URL),
            ("WebSocket URL", WS_URL),
            ("Text model", QWEN_TEXT_MODEL),
            ("Omni model", QWEN_OMNI_MODEL),
            ("ASR model", ASR_MODEL),
        ],
    )
    show_config()

    results = {
        "Qwen-Flash 文本": test_qwen_flash(),
        "Qwen-Omni 流式": test_qwen_omni(),
        "Paraformer ASR": test_paraformer_asr(),
    }

    banner("汇总")
    for name, ok in results.items():
        print_result(name, ok)
    print()
    if all(results.values()):
        print("  全部通过——可以接板子跑完整链路了。")
    else:
        print("  有失败项，先把 .env / key 权限 / 网关绑定查清楚再继续。")


if __name__ == "__main__":
    main()
