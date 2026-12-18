#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""小智的本地长期记忆。

把用户名字、用户偏好和助手资料保存在 server/memory.json；服务器每次启动时
加载，每轮对话把当前内容作为 system 消息交给 DeepSeek。用户说“记住，我叫…”
“记住，我喜欢…”等明确指令时，这里会把资料写回文件。
"""

from __future__ import annotations

import copy
import json
import os
import re
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import Any


MEMORY_HELP = (
    "我目前会自动记住你的名字和偏好。可以说："
    "“记住，我叫小明”，或者“记住，我喜欢吃甜的”。"
)


def default_memory() -> dict[str, Any]:
    """没有 memory.json 时使用的初始资料。"""
    return {
        "user": {"name": "", "preferences": []},
        "assistant": {"name": "小智", "english_name": "", "preferences": []},
    }


def _clean_name(value: object, max_len: int = 24) -> str:
    if not isinstance(value, str):
        return ""
    return value.strip()[:max_len]


def _clean_preferences(value: object) -> list[str]:
    if not isinstance(value, list):
        return []
    result: list[str] = []
    for item in value:
        if not isinstance(item, str):
            continue
        text = item.strip()[:200]
        if text and text not in result:
            result.append(text)
    return result


def _normalise(raw: dict[str, Any]) -> dict[str, Any]:
    """只保留已知的结构，避免手工编辑出错后让服务器启动失败。"""
    base = default_memory()
    user_raw = raw.get("user") if isinstance(raw.get("user"), dict) else {}
    assistant_raw = raw.get("assistant") if isinstance(raw.get("assistant"), dict) else {}

    base["user"]["name"] = _clean_name(user_raw.get("name"))
    base["user"]["preferences"] = _clean_preferences(user_raw.get("preferences"))
    name = _clean_name(assistant_raw.get("name"))
    if name:
        base["assistant"]["name"] = name
    base["assistant"]["english_name"] = _clean_name(assistant_raw.get("english_name"))
    base["assistant"]["preferences"] = _clean_preferences(assistant_raw.get("preferences"))
    return base


def _strip_leading(text: str) -> str:
    text = re.sub(r"^[\s，,。.!！?？:：、~～…]+", "", text.strip())
    text = re.sub(
        r"^(?:喂?小智|小志)(?:同学|呀|啊)?[\s，,。.!！?？:：、~～…]*",
        "",
        text,
    )
    return text.strip()


_MEMORY_PREFIX_RE = re.compile(
    r"^(?:请|麻烦)?(?:你)?(?:要|帮我)?(?:记住|记一下)[\s，,:：、]*"
)
_USER_NAME_RE = re.compile(
    r"^(?:以后|今后|往后|平时)?[\s，,:：]*"
    r"(?:我的名字|我的姓名|我名字|我姓名|我叫|我名叫|称呼我为|称呼我叫|叫我|本人叫)"
    r"[\s:：]*(?:是|叫|为)?[\s:：]*"
    r"([^\s，,。.!！?？;；]{1,24})"
)
_PREFERENCE_RE = re.compile(
    r"^(?:我(?:最|很|特别|比较|一直|通常|平时)?"
    r"(?:喜欢|喜爱|爱|讨厌|不喜欢|偏好|偏爱|爱好|兴趣)"
    r"|我的(?:偏好|爱好|兴趣)是)"
)
_BAD_NAME_WORDS = ("什么", "谁", "啥", "吗", "呢")


@dataclass(frozen=True)
class MemoryCommand:
    kind: str  # "user_name" 或 "user_preference"
    value: str


def _looks_like_remember_request(text: str) -> bool:
    return bool(_MEMORY_PREFIX_RE.match(_strip_leading(text)))


def parse_memory_command(text: str) -> MemoryCommand | None:
    """解析明确的“记住，……”指令；普通聊天返回 None。"""
    command_text = _strip_leading(text)
    match = _MEMORY_PREFIX_RE.match(command_text)
    if match:
        body = command_text[match.end():].strip()
    else:
        # 也接受“以后叫我小明”这种很自然的名字声明。
        alias = re.match(r"^(?:以后|今后|往后)(?:你)?(?:就)?叫我[\s:：]*", command_text)
        if not alias:
            return None
        body = "叫我" + command_text[alias.end():].strip()
    if not body:
        return None

    name_match = _USER_NAME_RE.match(body)
    if name_match:
        value = name_match.group(1).strip()
        value = re.sub(r"(?:呀|啊|哦|哈|啦|吧|呢|嘛)+$", "", value)
        if not value or value in _BAD_NAME_WORDS or any(w in value for w in _BAD_NAME_WORDS):
            return None
        return MemoryCommand("user_name", value)

    if (
        _PREFERENCE_RE.match(body)
        and "什么" not in body
        and not body.rstrip().endswith(("吗", "呢"))
    ):
        value = body.strip(" \t，,。.!！?？;；")[:200]
        if len(value) >= 4:
            return MemoryCommand("user_preference", value)
    return None


class MemoryStore:
    """线程安全的 memory.json 读写器。"""

    def __init__(self, path: Path):
        self.path = Path(path)
        self._lock = threading.RLock()
        self.load_error: str | None = None
        self.data: dict[str, Any] = default_memory()
        self._load()

    def _write_locked(self) -> None:
        self.path.parent.mkdir(parents=True, exist_ok=True)
        tmp = self.path.with_name(self.path.name + ".tmp")
        try:
            with tmp.open("w", encoding="utf-8", newline="\n") as f:
                json.dump(self.data, f, ensure_ascii=False, indent=2)
                f.write("\n")
            os.replace(tmp, self.path)
        finally:
            try:
                if tmp.exists():
                    tmp.unlink()
            except OSError:
                pass

    def _load(self) -> None:
        with self._lock:
            if not self.path.exists():
                self.data = default_memory()
                try:
                    self._write_locked()
                except OSError as exc:
                    self.load_error = f"{type(exc).__name__}: {exc}"
                return
            try:
                raw = json.loads(self.path.read_text(encoding="utf-8-sig"))
                if not isinstance(raw, dict):
                    raise ValueError("memory.json 顶层必须是 JSON 对象")
                self.data = _normalise(raw)
            except (OSError, ValueError, TypeError) as exc:
                self.load_error = f"{type(exc).__name__}: {exc}"
                # 不覆盖损坏的文件，给用户留下手动修复的机会。
                self.data = default_memory()

    def snapshot(self) -> dict[str, Any]:
        with self._lock:
            return copy.deepcopy(self.data)

    def summary(self) -> dict[str, object]:
        with self._lock:
            return {
                "user_name_set": bool(self.data["user"]["name"]),
                "user_preferences": len(self.data["user"]["preferences"]),
                "assistant_name": self.data["assistant"]["name"],
            }

    def prompt_context(self) -> str:
        """生成每轮放进 messages 的长期记忆 system 消息。"""
        data = self.snapshot()
        user = data["user"]
        assistant = data["assistant"]
        lines = ["长期记忆（本机 server/memory.json 保存的资料；最新资料优先于旧对话）："]
        if assistant["name"]:
            lines.append(f"- 你的名字：{assistant['name']}。")
        if assistant["english_name"]:
            lines.append(f"- 你的英文名字：{assistant['english_name']}。")
        if assistant["preferences"]:
            lines.append(
                "- 你自己的偏好："
                + "；".join(p.rstrip("。") for p in assistant["preferences"])
                + "。"
            )
        if user["name"]:
            lines.append(f"- 用户的名字：{user['name']}。")
        else:
            lines.append("- 用户的名字：尚未记录。")
        if user["preferences"]:
            lines.append(
                "- 用户的偏好："
                + "；".join(p.rstrip("。") for p in user["preferences"])
                + "。"
            )
        else:
            lines.append("- 用户的偏好：尚未记录。")
        lines.append("请自然地使用这些信息；不要假装记得没有记录的内容。")
        return "\n".join(lines)

    def apply_command(self, text: str) -> str | None:
        """处理“记住……”语音指令；不是记忆指令时返回 None。"""
        command = parse_memory_command(text)
        if command is None:
            if _looks_like_remember_request(text):
                return MEMORY_HELP
            return None

        with self._lock:
            previous = copy.deepcopy(self.data)
            if command.kind == "user_name":
                if self.data["user"]["name"] == command.value:
                    return f"我记得，你叫{command.value}。"
                self.data["user"]["name"] = command.value
                reply = f"好的，我记住了，你叫{command.value}。"
            else:
                if command.value in self.data["user"]["preferences"]:
                    return "这个偏好我已经记住了。"
                self.data["user"]["preferences"].append(command.value)
                reply = f"好的，我记住了：{command.value}。"
            try:
                self._write_locked()
            except OSError as exc:
                self.data = previous
                self.load_error = f"{type(exc).__name__}: {exc}"
                return "我暂时没能把这条记忆写入本地文件，请检查 server/memory.json 的权限。"
            return reply
