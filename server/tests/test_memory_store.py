# -*- coding: utf-8 -*-
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from memory_store import (  # noqa: E402
    MEMORY_HELP,
    MemoryStore,
    parse_memory_command,
)


class ParseMemoryCommandTests(unittest.TestCase):
    def test_user_name_variants(self):
        for text, expected in [
            ("记住，我叫小明", "小明"),
            ("小智，请记住我的名字是李华。", "李华"),
            ("记住我的名字叫阿杰", "阿杰"),
            ("记住，以后叫我小宝吧", "小宝"),
        ]:
            with self.subTest(text=text):
                cmd = parse_memory_command(text)
                self.assertIsNotNone(cmd)
                self.assertEqual(cmd.kind, "user_name")
                self.assertEqual(cmd.value, expected)

    def test_preference_variants(self):
        for text in [
            "记住，我喜欢吃甜的",
            "记住，我不喜欢香菜。",
            "小智，记住我最喜欢的一句话是慢慢来。",
            "记住，我的偏好是早起。",
        ]:
            with self.subTest(text=text):
                cmd = parse_memory_command(text)
                self.assertIsNotNone(cmd)
                self.assertEqual(cmd.kind, "user_preference")

    def test_questions_and_ordinary_chat_are_not_saved(self):
        for text in [
            "你叫什么名字",
            "帮我看看温度",
            "记住，我叫什么名字",
            "记住，我喜欢什么",
            "记住了吗",
        ]:
            with self.subTest(text=text):
                self.assertIsNone(parse_memory_command(text))


class MemoryStoreTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / "memory.json"
        self.store = MemoryStore(self.path)

    def tearDown(self):
        self.tmp.cleanup()

    def test_name_and_preferences_survive_restart(self):
        reply = self.store.apply_command("记住，我叫小明")
        self.assertIn("小明", reply)
        reply = self.store.apply_command("记住，我喜欢喝无糖可乐")
        self.assertIn("喜欢喝无糖可乐", reply)
        self.assertTrue(self.path.exists())

        reloaded = MemoryStore(self.path)
        data = reloaded.snapshot()
        self.assertEqual(data["user"]["name"], "小明")
        self.assertEqual(data["user"]["preferences"], ["我喜欢喝无糖可乐"])
        context = reloaded.prompt_context()
        self.assertIn("用户的名字：小明", context)
        self.assertIn("我喜欢喝无糖可乐", context)

    def test_duplicate_preference_is_not_added_twice(self):
        self.store.apply_command("记住，我喜欢蓝色")
        self.store.apply_command("记住，我喜欢蓝色")
        self.assertEqual(len(self.store.snapshot()["user"]["preferences"]), 1)

    def test_unrecognized_remember_request_returns_help(self):
        reply = self.store.apply_command("记住，我明天要考试")
        self.assertEqual(reply, MEMORY_HELP)
        self.assertEqual(self.store.snapshot()["user"]["name"], "")
        self.assertEqual(self.store.snapshot()["user"]["preferences"], [])

    def test_non_memory_chat_returns_none(self):
        self.assertIsNone(self.store.apply_command("今天天气怎么样"))

    def test_corrupt_file_keeps_file_and_reports_error(self):
        self.path.write_text("{not json", encoding="utf-8")
        broken = MemoryStore(self.path)
        self.assertIsNotNone(broken.load_error)
        self.assertEqual(self.path.read_text(encoding="utf-8"), "{not json")

    def test_assistant_seed_is_kept_and_user_preferences_are_separate(self):
        seed = {
            "user": {"name": "", "preferences": []},
            "assistant": {
                "name": "康康",
                "english_name": "ZMJJKK",
                "preferences": ["最喜欢的一句话：慢慢来。"],
            },
        }
        self.path.write_text(json.dumps(seed, ensure_ascii=False), encoding="utf-8")
        store = MemoryStore(self.path)
        context = store.prompt_context()
        self.assertIn("你的名字：康康", context)
        self.assertIn("用户的偏好：尚未记录", context)
        self.assertEqual(store.snapshot()["user"]["name"], "")


if __name__ == "__main__":
    unittest.main()
