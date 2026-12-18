#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
小智 · AI 语音服务器

链路：
    ESP32-S3 上传 16kHz / 16-bit / 单声道 PCM
      -> faster-whisper（本机语音识别）
      -> DeepSeek API（deepseek-flash，非思考模式）
      -> Windows OneCore TTS（默认 Yaoyao，失败回退到 SAPI Huihui）
      -> 电脑扬声器播放（Windows 默认音频设备）
      -> 同时下发 PCM 给 ESP32，仅用于保持 SPEAK 时长和 BOOT 打断

另提供 8766 端口的 HTTP 传感器接口，接收 ESP8266 上报的 DHT11 温湿度和
光敏电阻原始读数。

API Key 从 server/.env 或环境变量 DEEPSEEK_API_KEY 读取。
Key 只在本机使用，不会出现在日志里，也不要提交到代码仓库。
"""

from __future__ import annotations

import asyncio
import io
import json
import math
import os
import socket
import subprocess
import tempfile
import threading
import time
import wave
from datetime import datetime
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import numpy as np
import requests

from memory_store import MemoryStore

try:
    from websockets.asyncio.server import ServerConnection, serve
    from websockets.exceptions import ConnectionClosed
except ModuleNotFoundError:
    raise SystemExit(
        "缺少 websockets 库。请在项目目录运行：\n"
        "    python -m pip install -r requirements.txt"
    )


BASE_DIR = Path(__file__).resolve().parent
AUDIO_DIR = BASE_DIR / "audio"
MODEL_DIR = BASE_DIR / "models" / "faster-whisper-small"
ENV_FILE = BASE_DIR / ".env"
TTS_SCRIPT = BASE_DIR / "sapi_tts.ps1"

UPLOAD_WAV = AUDIO_DIR / "last_upload.wav"
REPLY_WAV = AUDIO_DIR / "last_reply.wav"
CHAT_LOG = BASE_DIR / "chat_log.txt"
MEMORY_FILE = BASE_DIR / "memory.json"
AUDIO_DIR.mkdir(parents=True, exist_ok=True)

PORT = 8765
WS_PATH = "/ws"
SENSOR_HTTP_PORT = 8766
SENSOR_STALE_SECONDS = 30
VERBOSE_LOGS = os.environ.get("XIAOZHI_VERBOSE_LOGS", "").strip().lower() in (
    "1",
    "true",
    "yes",
    "on",
)
SENSOR_LOG_INTERVAL_SECONDS = 30
LIGHT_BRIGHT_MAX = 20       # light_raw 越小越亮
LIGHT_NORMAL_MAX = 45
LIGHT_DIM_MAX = 200
SAMPLE_RATE = 16000
CHANNELS = 1
BITS = 16
BYTES_PER_SECOND = SAMPLE_RATE * CHANNELS * (BITS // 8)  # 32000
CHUNK_BYTES = 640
MAX_RECORD_BYTES = SAMPLE_RATE * 2 * 15
MAX_TTS_BYTES = 320000
MAX_TTS_SECONDS = 9.5

DEEPSEEK_URL = "https://api.deepseek.com/chat/completions"
DEEPSEEK_MODEL = "deepseek-flash"
API_KEY_PLACEHOLDER = "PLEASE_REPLACE_WITH_YOUR_DEEPSEEK_API_KEY"
HISTORY_MAX_MESSAGES = 20  # 约 10 轮 user/assistant
MAX_ASR_CHARS = 400
MAX_REPLY_CHARS_FOR_TTS = 180
PC_PLAYBACK_ENABLED = True
TTS_VOICE = "Yaoyao"  # Windows OneCore: Kangkang(男) / Yaoyao(女) / Huihui(女)

SYSTEM_PROMPT = (
    "你是一个运行在 ESP32 上的桌面 AI 语音机器人，正在用中文和用户语音聊天。"
    "请用自然、友好、口语化的简体中文回答；每次最多两句话，"
    "总字数尽量不超过 30 个汉字。不要用 Markdown、列表、表情符号，"
    "也不要提到你是语言模型。不知道的事情就简短地说不知道。"
    "名字、用户资料和偏好以本轮系统消息里的“长期记忆”为准；"
    "如果系统消息提供了本轮最新传感器读数，必须以它为准；"
    "历史对话里旧的“没数据、离线、没更新”说法已经过时，不要照抄。"
)

# 已加载的模型和会话历史
_asr_model = None
_asr_lock = asyncio.Lock()
_histories: dict[str, list[dict[str, str]]] = {}
_memory: MemoryStore | None = None
_sensor_lock = threading.Lock()
_sensor_state: dict[str, object] = {
    "device_id": None,
    "temperature": None,
    "humidity": None,
    "timestamp": 0.0,
    "light_raw": None,
}
_sensor_httpd: ThreadingHTTPServer | None = None
_last_sensor_log_at = 0.0


def log(message: str) -> None:
    print(f"[{datetime.now():%H:%M:%S}] {message}", flush=True)


def detect_lan_ip() -> str:
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.connect(("8.8.8.8", 80))
        return sock.getsockname()[0]
    except OSError:
        return "0.0.0.0"
    finally:
        sock.close()


def load_api_key() -> str | None:
    """.env 优先读，也允许环境变量覆盖。不会打印 Key 本身。"""
    value = os.environ.get("DEEPSEEK_API_KEY", "").strip()
    if not value and ENV_FILE.exists():
        for raw_line in ENV_FILE.read_text(encoding="utf-8-sig").splitlines():
            line = raw_line.strip()
            if not line or line.startswith("#"):
                continue
            if line.startswith("export "):
                line = line[7:].strip()
            if "=" not in line:
                continue
            name, raw_value = line.split("=", 1)
            if name.strip() != "DEEPSEEK_API_KEY":
                continue
            value = raw_value.strip().strip('"').strip("'")
    if not value or value == API_KEY_PLACEHOLDER or len(value) < 20:
        return None
    return value


def append_chat_log(user_text: str, reply_text: str) -> None:
    try:
        with CHAT_LOG.open("a", encoding="utf-8") as f:
            f.write(
                f"[{datetime.now():%Y-%m-%d %H:%M:%S}]\n"
                f"你：{user_text}\n"
                f"小智：{reply_text}\n\n"
            )
    except OSError as exc:
        log(f"写 chat_log.txt 失败：{exc}")


def load_asr_model() -> None:
    global _asr_model
    os.environ.setdefault("HF_HUB_DISABLE_SYMLINKS_WARNING", "1")
    from faster_whisper import WhisperModel

    log("正在加载本地 Whisper small 模型（CPU int8）...")
    t0 = time.perf_counter()
    _asr_model = WhisperModel(
        "small",
        device="cpu",
        compute_type="int8",
        download_root=str(MODEL_DIR),
        cpu_threads=8,
        local_files_only=True,
    )
    log(f"Whisper 模型已加载，用时 {time.perf_counter() - t0:.1f}s")


def transcribe_audio(pcm_bytes: bytes) -> str:
    """把 16k / 16bit / mono 的 PCM 转成文本。"""
    if _asr_model is None:
        raise RuntimeError("ASR 模型尚未加载")
    audio = np.frombuffer(pcm_bytes, dtype="<i2").astype(np.float32) / 32768.0
    if audio.size == 0:
        return ""
    segments, _info = _asr_model.transcribe(
        audio,
        language="zh",
        beam_size=5,
        condition_on_previous_text=False,
        vad_filter=False,
        initial_prompt="以下是小智和用户的中文日常对话。",
    )
    text = "".join(segment.text for segment in segments).strip()
    return text[:MAX_ASR_CHARS]


def sensor_snapshot() -> dict[str, object]:
    with _sensor_lock:
        snap = dict(_sensor_state)
    timestamp = float(snap.get("timestamp") or 0.0)
    now = time.time()
    if timestamp > 0:
        age = max(0.0, now - timestamp)
        snap["age_seconds"] = round(age, 1)
        snap["stale"] = age > SENSOR_STALE_SECONDS
        snap["updated_at"] = datetime.fromtimestamp(timestamp).strftime("%Y-%m-%d %H:%M:%S")
    else:
        snap["age_seconds"] = None
        snap["stale"] = True
        snap["updated_at"] = None
    light_raw = snap.get("light_raw")
    if light_raw is not None:
        if light_raw <= LIGHT_BRIGHT_MAX:
            snap["light_label"] = "明亮"
        elif light_raw <= LIGHT_NORMAL_MAX:
            snap["light_label"] = "一般"
        elif light_raw <= LIGHT_DIM_MAX:
            snap["light_label"] = "偏暗"
        else:
            snap["light_label"] = "很暗"
    return snap


def sensor_context_text() -> str:
    snap = sensor_snapshot()
    parts: list[str] = []
    if not snap.get("timestamp"):
        parts.append(
            "当前没有收到室内温湿度传感器数据。用户问温度或湿度时，"
            "请如实说还没收到传感器读数，不要编造。"
        )
    else:
        temperature = float(snap["temperature"])
        humidity = float(snap["humidity"])
        age = float(snap["age_seconds"])
        updated_at = snap["updated_at"]
        readings = (
            f"ESP8266 DHT11 室内温湿度读数：温度 {temperature:.1f}℃，"
            f"湿度 {humidity:.1f}%（{updated_at}，{age:.0f} 秒前）。"
        )
        if snap["stale"]:
            parts.append(
                readings
                + " 这组数据已经过期，不能当作当前实时读数；"
                "请提醒用户传感器可能离线或在重新连接。"
            )
        else:
            parts.append(
                readings
                + " 这些是室内温湿度，不是室外天气预报。"
                "用户问现在温度或湿度时，请优先使用这组最新数据。"
            )

    light_raw = snap.get("light_raw")
    if light_raw is not None and snap.get("timestamp"):
        light_label = str(snap.get("light_label") or "")
        parts.append(
            f"ESP8266 光敏电阻模块最新读数：light_raw="
            f"{int(light_raw)}，当前大致 {light_label}（0–1023 原始 ADC 值，"
            "数值越小越亮，"
            f"{float(snap.get('age_seconds') or 0):.0f} 秒前）。"
            "这是光敏电阻的相对读数，不是照度计；"
            "用户问光线或亮度时可以使用这个大致描述。"
        )
    else:
        parts.append(
            "当前没有收到光敏电阻读数。用户问光线或亮度时，"
            "请如实说还没收到光敏数据，不要编造。"
        )
    return " ".join(parts)


def call_deepseek(
    api_key: str,
    history: list[dict[str, str]],
    user_text: str,
    sensor_context: str = "",
    memory_context: str = "",
) -> str:
    messages: list[dict[str, str]] = [{"role": "system", "content": SYSTEM_PROMPT}]
    messages.extend(history[-HISTORY_MAX_MESSAGES:])
    if memory_context:
        # 每次实时读取内存快照；语音指令更新后下一轮立即生效。
        messages.append({"role": "system", "content": memory_context})
    if sensor_context:
        # 放在历史对话之后，避免模型的回答被历史里的“传感器离线”旧话术带偏。
        messages.append(
            {
                "role": "system",
                "content": (
                    "本轮服务器刚刚读取到的最新传感器信息如下，"
                    "它的优先级高于上面历史里任何旧的读数或“没有数据/离线”说法：\n"
                    + sensor_context
                ),
            }
        )
    messages.append({"role": "user", "content": user_text})

    payload = {
        "model": DEEPSEEK_MODEL,
        "messages": messages,
        "max_tokens": 90,
        "temperature": 0.8,
        "thinking": {"type": "disabled"},
        "stream": False,
    }
    headers = {
        "Authorization": f"Bearer {api_key}",
        "Content-Type": "application/json",
    }

    last_error: Exception | None = None
    for attempt in range(2):
        try:
            response = requests.post(
                DEEPSEEK_URL, headers=headers, json=payload, timeout=(5, 28)
            )
            if response.status_code != 200:
                body_excerpt = response.text[:300].replace("\n", " ")
                raise RuntimeError(
                    f"DeepSeek HTTP {response.status_code}: {body_excerpt}"
                )
            data = response.json()
            content = (data["choices"][0]["message"].get("content") or "").strip()
            if not content:
                raise RuntimeError("DeepSeek 返回了空内容")
            return content
        except (requests.RequestException, RuntimeError, KeyError, ValueError) as exc:
            last_error = exc
            log(f"DeepSeek 请求失败（第 {attempt + 1} 次）：{str(exc)[:240]}")
            if attempt == 0:
                time.sleep(1.0)
    raise RuntimeError(f"DeepSeek 请求失败：{last_error}")


def synthesize_sapi_wav(text: str) -> bytes:
    """Huihui Desktop 的 SAPI 合成，作为 OneCore 失败时的备用。"""
    with tempfile.TemporaryDirectory(prefix="xiaozhi_tts_") as temp_dir:
        text_file = Path(temp_dir) / "tts.txt"
        wav_file = Path(temp_dir) / "tts.wav"
        text_file.write_text(text, encoding="utf-8")
        completed = subprocess.run(
            [
                "powershell.exe",
                "-NoProfile",
                "-ExecutionPolicy",
                "Bypass",
                "-Sta",
                "-File",
                str(TTS_SCRIPT),
                "-TextFile",
                str(text_file),
                "-OutFile",
                str(wav_file),
            ],
            capture_output=True,
            timeout=40,
        )
        if completed.returncode != 0 or not wav_file.exists():
            stderr = completed.stderr.decode("mbcs", errors="replace")[:500]
            raise RuntimeError(f"Windows SAPI TTS 失败：{stderr}")
        return wav_file.read_bytes()


def synthesize_onecore_wav(text: str) -> bytes:
    """用 Windows OneCore 音色合成 16k/mono WAV（本机 Kangkang 等）。"""
    from winrt.windows.media.speechsynthesis import SpeechSynthesizer
    from winrt.windows.storage.streams import DataReader

    synth = SpeechSynthesizer()
    stream = None
    reader = None
    try:
        voice = next(
            (
                item
                for item in SpeechSynthesizer.all_voices
                if TTS_VOICE.lower() in item.display_name.lower()
            ),
            None,
        )
        if voice is None:
            raise RuntimeError(f"找不到 OneCore 音色：{TTS_VOICE}")
        synth.voice = voice
        stream = synth.synthesize_text_to_stream_async(text).get()
        size = int(stream.size)
        if size <= 0:
            raise RuntimeError("OneCore 合成结果为空")
        reader = DataReader(stream.get_input_stream_at(0))
        loaded = int(reader.load_async(size).get())
        if loaded != size:
            raise RuntimeError(f"OneCore 读取不完整：{loaded}/{size}")
        wav_bytes = bytearray(size)
        reader.read_bytes(wav_bytes)
        log(f"TTS 音色：{voice.display_name}")
        return bytes(wav_bytes)
    finally:
        if reader is not None:
            try:
                reader.close()
            except Exception:
                pass
        if stream is not None:
            try:
                stream.close()
            except Exception:
                pass
        try:
            synth.close()
        except Exception:
            pass


def synthesize_tts_pcm(text: str) -> bytes:
    """用 Windows 中文音色合成语音，转成 16k/16bit/mono PCM。"""
    text = " ".join(text.split()).strip()
    if not text:
        raise ValueError("TTS 文本为空")
    text = text[:MAX_REPLY_CHARS_FOR_TTS]

    try:
        wav_data = synthesize_onecore_wav(text)
    except Exception as exc:
        log(f"OneCore 音色 {TTS_VOICE} 合成失败，回退到 Huihui SAPI：{exc}")
        wav_data = synthesize_sapi_wav(text)

    with wave.open(io.BytesIO(wav_data), "rb") as wav:
        if (
            wav.getframerate() != SAMPLE_RATE
            or wav.getnchannels() != CHANNELS
            or wav.getsampwidth() != 2
        ):
            raise RuntimeError(
                "TTS 输出格式不是 16kHz/16bit/mono："
                f"{wav.getframerate()}Hz/{wav.getsampwidth() * 8}bit/"
                f"{wav.getnchannels()}ch"
            )
        raw = wav.readframes(wav.getnframes())

    samples = np.frombuffer(raw, dtype="<i2").astype(np.float32)
    if samples.size == 0:
        raise RuntimeError("TTS 输出为空")

    samples -= float(samples.mean())
    peak = float(np.max(np.abs(samples)))
    if peak < 1.0:
        raise RuntimeError("TTS 输出没有有效声音")
    target_peak = 14500.0
    samples *= target_peak / peak

    # 留一点头尾静音，同时给放大器启动/收尾留时间。
    samples = np.concatenate(
        [
            np.zeros(int(0.10 * SAMPLE_RATE), dtype=np.float32),
            samples,
            np.zeros(int(0.20 * SAMPLE_RATE), dtype=np.float32),
        ]
    )

    max_samples = int(MAX_TTS_SECONDS * SAMPLE_RATE)
    if samples.size > max_samples:
        samples = samples[:max_samples]
        fade = int(0.015 * SAMPLE_RATE)
        samples[-fade:] *= np.linspace(1.0, 0.0, fade, dtype=np.float32)

    samples = np.clip(samples, -32768.0, 32767.0)
    pcm_bytes = samples.astype("<i2").tobytes()

    # 电脑扬声器直接播放这个最终 WAV，和发给 ESP32 的 PCM 保持一致。
    try:
        with wave.open(str(REPLY_WAV), "wb") as wav:
            wav.setnchannels(CHANNELS)
            wav.setsampwidth(2)
            wav.setframerate(SAMPLE_RATE)
            wav.writeframes(pcm_bytes)
    except OSError as exc:
        log(f"写 last_reply.wav 失败：{exc}")

    return pcm_bytes


def save_upload(pcm_bytes: bytes) -> None:
    with wave.open(str(UPLOAD_WAV), "wb") as wav:
        wav.setnchannels(CHANNELS)
        wav.setsampwidth(2)
        wav.setframerate(SAMPLE_RATE)
        wav.writeframes(pcm_bytes)


def start_pc_playback() -> None:
    """把刚生成的回复 WAV 交给 Windows 默认播放设备（电脑扬声器）。"""
    if not PC_PLAYBACK_ENABLED:
        return
    try:
        import winsound

        if not REPLY_WAV.exists():
            raise FileNotFoundError(str(REPLY_WAV))
        winsound.PlaySound(
            str(REPLY_WAV),
            winsound.SND_FILENAME | winsound.SND_ASYNC,
        )
        log(f"电脑扬声器开始播放回复（{REPLY_WAV.name}）。")
    except Exception as exc:
        log(f"电脑扬声器播放失败：{exc}")


def stop_pc_playback() -> None:
    """收到 ESP32 的 interrupted 回执时，同步停掉电脑正在播放的回复。"""
    if not PC_PLAYBACK_ENABLED:
        return
    try:
        import winsound

        winsound.PlaySound(None, 0)
    except Exception as exc:
        log(f"停止电脑扬声器播放失败：{exc}")


def is_meaningful_text(text: str) -> bool:
    return any(ch.isalnum() or "\u4e00" <= ch <= "\u9fff" for ch in text)


async def send_error(websocket: ServerConnection, message: str) -> None:
    try:
        await websocket.send(
            json.dumps({"type": "error", "message": message}, ensure_ascii=False)
        )
    except ConnectionClosed:
        pass


async def send_tts_pcm(websocket: ServerConnection, pcm_bytes: bytes) -> None:
    duration = len(pcm_bytes) / BYTES_PER_SECOND
    start_frame = {
        "type": "tts",
        "action": "start",
        "format": "pcm_s16le",
        "sample_rate": SAMPLE_RATE,
        "channels": CHANNELS,
        "bits": BITS,
        "bytes": len(pcm_bytes),
        "duration_ms": int(round(duration * 1000)),
    }
    await websocket.send(json.dumps(start_frame, ensure_ascii=False))
    for offset in range(0, len(pcm_bytes), CHUNK_BYTES):
        await websocket.send(pcm_bytes[offset : offset + CHUNK_BYTES])
    await websocket.send(json.dumps({"type": "tts", "action": "stop"}))


class SensorHTTPHandler(BaseHTTPRequestHandler):
    """ESP8266 传感器上报端点：GET /sensor 查询，POST /sensor 上报。"""

    server_version = "XiaozhiSensorHTTP/1.0"

    def log_message(self, fmt: str, *args: object) -> None:
        # 每 5 秒一次的原始 HTTP 访问日志默认不打印，避免刷屏。
        if VERBOSE_LOGS:
            log(f"[传感器HTTP] {self.client_address[0]} {fmt % args}")

    def send_json(self, status: int, payload: dict[str, object]) -> None:
        body = json.dumps(payload, ensure_ascii=False).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self) -> None:
        path = self.path.split("?", 1)[0]
        if path in ("/sensor", "/api/sensor"):
            self.send_json(200, sensor_snapshot())
        elif path in ("/health", "/api/health"):
            self.send_json(200, {"ok": True, "service": "xiaozhi-sensor"})
        else:
            self.send_json(404, {"ok": False, "error": "not found"})

    def do_POST(self) -> None:
        path = self.path.split("?", 1)[0]
        if path not in ("/sensor", "/api/sensor"):
            self.send_json(404, {"ok": False, "error": "not found"})
            return
        try:
            length = int(self.headers.get("Content-Length", "0") or 0)
            if length <= 0 or length > 4096:
                raise ValueError("body length must be 1..4096 bytes")
            body = self.rfile.read(length)
            data = json.loads(body.decode("utf-8"))
            if not isinstance(data, dict):
                raise ValueError("JSON object required")
            temperature = float(data["temperature"])
            humidity = float(data["humidity"])
            if not (math.isfinite(temperature) and math.isfinite(humidity)):
                raise ValueError("temperature/humidity must be finite")
            # 过滤 DHT11 偶发的 0.5℃/0%RH 之类的假读数，避免污染最新状态。
            if not (5.0 <= temperature <= 60.0) or not (5.0 <= humidity <= 100.0):
                raise ValueError("temperature/humidity outside plausible range")
            light_raw_present = "light_raw" in data
            light_raw: float | None = None
            if light_raw_present and data.get("light_raw") is not None:
                light_raw = float(data["light_raw"])
                if (
                    not math.isfinite(light_raw)
                    or not 0.0 <= light_raw <= 1023.0
                ):
                    raise ValueError("light_raw outside plausible range")
            device_id = str(data.get("device_id") or "esp8266-dht11")[:64]
        except (ValueError, TypeError, KeyError, json.JSONDecodeError) as exc:
            log(f"[传感器] 丢弃无效上报：{exc}")
            self.send_json(400, {"ok": False, "error": str(exc)})
            return

        now = time.time()
        with _sensor_lock:
            _sensor_state.update(
                {
                    "device_id": device_id,
                    "temperature": temperature,
                    "humidity": humidity,
                    "timestamp": now,
                }
            )
            if light_raw_present:
                _sensor_state["light_raw"] = (
                    None if light_raw is None else int(round(light_raw))
                )
        light_text = ""
        if light_raw_present:
            light_text = (
                "，光线 未读数"
                if light_raw is None
                else f"，光敏 light_raw={light_raw:.0f}"
            )
        global _last_sensor_log_at
        if (
            VERBOSE_LOGS
            or now - _last_sensor_log_at >= SENSOR_LOG_INTERVAL_SECONDS
        ):
            _last_sensor_log_at = now
            log(
                f"[传感器] 收到 {device_id} 上报："
                f"温度 {temperature:.1f}℃，湿度 {humidity:.1f}%RH{light_text}"
            )
        self.send_json(200, {"ok": True})


def start_sensor_http_server() -> None:
    global _sensor_httpd
    _sensor_httpd = ThreadingHTTPServer(("0.0.0.0", SENSOR_HTTP_PORT), SensorHTTPHandler)
    threading.Thread(
        target=_sensor_httpd.serve_forever,
        name="sensor-http",
        daemon=True,
    ).start()


async def handle_turn(
    websocket: ServerConnection,
    api_key: str,
    history: list[dict[str, str]],
    audio_pcm: bytes,
) -> None:
    """一轮完整对话：ASR -> DeepSeek -> TTS -> 下发。"""
    save_upload(audio_pcm)
    log(
        f"[录音] {len(audio_pcm)} 字节 / "
        f"{len(audio_pcm) / BYTES_PER_SECOND:.2f} 秒（last_upload.wav 已保存）"
    )

    t_start = time.perf_counter()
    try:
        async with _asr_lock:
            user_text = await asyncio.to_thread(transcribe_audio, audio_pcm)
    except Exception as exc:
        log(f"ASR 失败：{exc}")
        await send_error(websocket, "asr failed")
        return
    t_asr = time.perf_counter()
    log(f"[ASR] {user_text or '（空）'}（{t_asr - t_start:.2f}s）")
    await websocket.send(json.dumps({"type": "asr", "text": user_text}, ensure_ascii=False))

    if not is_meaningful_text(user_text):
        reply_text = "我没听清，请再说一遍。"
    else:
        memory_reply = _memory.apply_command(user_text) if _memory is not None else None
        if memory_reply is not None:
            reply_text = memory_reply
            log(f"[长期记忆] {memory_reply}")
        else:
            sensor_context = sensor_context_text()
            memory_context = _memory.prompt_context() if _memory is not None else ""
            log(f"[传感器上下文] {sensor_context}")
            try:
                reply_text = await asyncio.to_thread(
                    call_deepseek,
                    api_key,
                    history,
                    user_text,
                    sensor_context,
                    memory_context,
                )
            except Exception as exc:
                log(f"DeepSeek 失败：{str(exc)[:500]}")
                await send_error(websocket, "deepseek failed")
                return
        history.append({"role": "user", "content": user_text})
        history.append({"role": "assistant", "content": reply_text})
        if len(history) > HISTORY_MAX_MESSAGES:
            del history[: len(history) - HISTORY_MAX_MESSAGES]
    t_llm = time.perf_counter()
    log(f"[小智] {reply_text}（LLM {t_llm - t_asr:.2f}s）")

    try:
        tts_pcm = await asyncio.to_thread(synthesize_tts_pcm, reply_text)
    except Exception as exc:
        log(f"TTS 失败：{exc}")
        await send_error(websocket, "tts failed")
        return
    t_tts = time.perf_counter()

    if len(tts_pcm) > MAX_TTS_BYTES:
        log("TTS 音频超过 ESP32 缓冲上限，已拒绝发送")
        await send_error(websocket, "tts overflow")
        return

    try:
        await send_tts_pcm(websocket, tts_pcm)
    except ConnectionClosed:
        log("发送 TTS 时 ESP32 已断开")
        return

    start_pc_playback()

    append_chat_log(user_text, reply_text)
    log(
        f"TTS 已发送 {len(tts_pcm)} 字节 / {len(tts_pcm) / BYTES_PER_SECOND:.2f} 秒；"
        f"耗时 ASR {t_asr - t_start:.2f}s | LLM {t_llm - t_asr:.2f}s | "
        f"TTS {t_tts - t_llm:.2f}s，等待 tts/done..."
    )


async def handle_connection(websocket: ServerConnection) -> None:
    remote = websocket.remote_address
    peer = f"{remote[0]}:{remote[1]}" if remote else "unknown"
    request = getattr(websocket, "request", None)
    path = getattr(request, "path", "")
    log(f"ESP32 已连接：{peer}，路径={path or '?'}")

    if path and path.split("?", 1)[0] not in (WS_PATH, WS_PATH + "/"):
        log("路径不是 /ws，关闭连接")
        await websocket.close(code=1008, reason="invalid path")
        return

    api_key = load_api_key()
    if not api_key:
        log("尚未配置 DeepSeek API Key，请先填写 server/.env")
        await websocket.close(code=1011, reason="missing api key")
        return

    try:
        greeting_raw = await asyncio.wait_for(websocket.recv(), timeout=15)
    except asyncio.TimeoutError:
        log("等待 hello 超时，关闭连接")
        await websocket.close(code=1002, reason="hello timeout")
        return
    except ConnectionClosed:
        log("连接在 hello 之前关闭")
        return

    if not isinstance(greeting_raw, str):
        await websocket.close(code=1003, reason="hello must be text")
        return
    try:
        hello = json.loads(greeting_raw)
    except json.JSONDecodeError as exc:
        log(f"hello 不是合法 JSON：{exc}")
        await websocket.close(code=1007, reason="invalid hello json")
        return

    device_id = str(hello.get("device_id") or "default")
    history = _histories.setdefault(device_id, [])
    log(
        "收到 hello："
        f"device_id={device_id} firmware={hello.get('firmware', '?')} "
        f"sample_rate={hello.get('sample_rate', '?')}"
    )
    log("等待 ESP32 上传录音（按 BOOT 说一句话）...")

    recording: bytearray | None = None
    declared_bytes = 0
    logged_bytes = 0

    try:
        async for message in websocket:
            if isinstance(message, str):
                try:
                    data = json.loads(message)
                except json.JSONDecodeError:
                    log(f"收到无法解析的文本：{message[:120]}")
                    continue

                msg_type = data.get("type")
                if msg_type == "listen":
                    action = data.get("action")
                    if action == "start":
                        recording = bytearray()
                        declared_bytes = int(data.get("bytes", 0) or 0)
                        logged_bytes = 0
                        log(
                            "开始接收录音："
                            f"sample_rate={data.get('sample_rate', '?')} "
                            f"bits={data.get('bits', '?')} declared_bytes={declared_bytes}"
                        )
                    elif action == "stop":
                        if recording is None:
                            log("收到 listen/stop，但当前没有录音")
                            continue
                        audio = bytes(recording)
                        recording = None
                        log(f"收到 listen/stop：实际 {len(audio)} 字节（声明 {declared_bytes}）")
                        if not audio:
                            await send_error(websocket, "empty recording")
                            continue
                        if len(audio) != declared_bytes:
                            log("警告：实际字节数和声明不一致，仍继续处理")
                        try:
                            await handle_turn(websocket, api_key, history, audio)
                        except ConnectionClosed:
                            log("处理这一轮时 ESP32 已断开")
                            return
                        except Exception as exc:
                            log(f"处理对话失败：{type(exc).__name__}: {exc}")
                            await send_error(websocket, "turn failed")
                elif msg_type == "tts" and data.get("status") == "done":
                    log(f"ESP32 回执：TTS 播放完成，{data.get('bytes', '?')} 字节")
                elif msg_type == "tts" and data.get("status") == "interrupted":
                    log("ESP32 回执：TTS 播放被用户按键打断，已回到 LISTEN。")
                    stop_pc_playback()
                elif msg_type == "hello":
                    log("收到重复 hello")
                else:
                    log(f"收到 JSON：{json.dumps(data, ensure_ascii=False)[:200]}")

            elif isinstance(message, (bytes, bytearray)):
                if recording is None:
                    log(f"忽略未处于录音状态的二进制帧（{len(message)} 字节）")
                    continue
                recording.extend(message)
                if VERBOSE_LOGS and len(recording) - logged_bytes >= 32000:
                    logged_bytes = len(recording)
                    log(f"已收到录音 {len(recording)} 字节...")
                if len(recording) > MAX_RECORD_BYTES:
                    log("录音超过 15 秒上限，丢弃本次录音")
                    recording = None
                    await send_error(websocket, "recording too long")
    except ConnectionClosed:
        log("ESP32 已断开连接")


async def main() -> int:
    global _memory
    api_key = load_api_key()
    if not api_key:
        log("=== 小智 AI 服务器未启动：缺少 DeepSeek API Key ===")
        log(f"请用记事本打开 {ENV_FILE}，把 DEEPSEEK_API_KEY= 后面替换成你的 Key。")
        log("Key 申请：https://platform.deepseek.com/api_keys")
        return 1
    log("已读取 DeepSeek API Key（内容不显示）。")

    _memory = MemoryStore(MEMORY_FILE)
    if _memory.load_error:
        log(f"长期记忆读取失败：{_memory.load_error}")
        log("将暂时使用默认空白记忆；原文件不会被覆盖，请检查 server/memory.json。")
    else:
        memory_summary = _memory.summary()
        log(
            f"长期记忆已加载：{MEMORY_FILE.name}"
            f"（用户名字{'已记录' if memory_summary['user_name_set'] else '未记录'}，"
            f"用户偏好 {memory_summary['user_preferences']} 条）"
        )

    try:
        load_asr_model()
    except Exception as exc:
        log(f"Whisper 模型加载失败：{exc}")
        return 1

    lan_ip = detect_lan_ip()
    try:
        start_sensor_http_server()
    except OSError as exc:
        log(f"传感器 HTTP 端口 {SENSOR_HTTP_PORT} 启动失败：{exc}")
        return 1

    log("=== 小智 · AI 语音服务器 ===")
    log(f"ESP32 连接地址：ws://{lan_ip}:{PORT}{WS_PATH}")
    log(f"ESP8266 传感器上报：POST http://{lan_ip}:{SENSOR_HTTP_PORT}/sensor")
    log(f"浏览器查看最新传感器数据：http://{lan_ip}:{SENSOR_HTTP_PORT}/sensor")
    log(f"语音识别：本机 faster-whisper small | LLM：DeepSeek {DEEPSEEK_MODEL}（非思考） | TTS：Windows OneCore {TTS_VOICE}（回退 SAPI）")
    log("电脑扬声器播放：已启用（回复会同时由这台电脑的默认音频设备播放）")
    log(
        f"日志模式：{'详细' if VERBOSE_LOGS else '精简'}"
        f"（传感器终端摘要每 {SENSOR_LOG_INTERVAL_SECONDS}s 一条；"
        "实时数据请 GET /sensor；XIAOZHI_VERBOSE_LOGS=1 可看全部记录）"
    )
    log("对话文本会同时写入 server/chat_log.txt，回复音频保留在 audio/last_reply.wav。")
    log("请保持这个窗口打开。")

    try:
        async with serve(
            handle_connection,
            "0.0.0.0",
            PORT,
            ping_interval=20,
            ping_timeout=20,
        ):
            log(f"服务器已启动（0.0.0.0:{PORT}），等待 ESP32 连接...")
            await asyncio.Future()
    except OSError as exc:
        log(f"启动失败：{exc}")
        log(f"请检查端口 {PORT} 是否被旧服务器占用。")
        return 1


if __name__ == "__main__":
    try:
        raise SystemExit(asyncio.run(main()))
    except KeyboardInterrupt:
        log("服务器已停止。")
        raise SystemExit(0)
