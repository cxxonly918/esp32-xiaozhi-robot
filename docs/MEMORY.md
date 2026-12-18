# 长期记忆

小智的长期记忆保存在本机 `server/memory.json`，由 `server/memory_store.py` 读写。服务器启动时读取该文件；每轮调用 DeepSeek 时，把当前名字和偏好作为一条 system 消息放在历史对话之后，因此重启服务器后仍然有效。

## 数据文件

`server/memory.json` 属于本地个人数据，已加入 `.gitignore`，不会上传到 GitHub。首次启动且文件不存在时，服务器会创建一个空白模板；也可以先复制 `memory.example.json` 再编辑。

```json
{
  "user": {
    "name": "",
    "preferences": []
  },
  "assistant": {
    "name": "小智",
    "english_name": "",
    "preferences": []
  }
}
```

| 字段 | 含义 |
|---|---|
| `user.name` | 用户的名字 |
| `user.preferences` | 用户明确要求记住的偏好，字符串列表 |
| `assistant.name` | 机器人对外使用的名字 |
| `assistant.english_name` | 机器人的英文名（可选） |
| `assistant.preferences` | 机器人自己的固定设定或喜好 |

手工修改文件后，需要重启服务器才会重新加载；通过语音“记住……”修改时立即写盘，下一轮即可使用。

## 语音指令

不需要解锁手机或打开界面，按键说话后直接说：

- **“记住，我叫小明”** → 更新 `user.name`
- **“记住，我的名字是李明”** → 同上
- **“以后叫我小明”** → 同上
- **“记住，我喜欢吃甜的”** → 追加到 `user.preferences`
- **“记住，我的偏好是早起”** → 追加到 `user.preferences`
- **“记住，我最喜欢的一句话是慢慢来”** → 追加到 `user.preferences`

说明：

- 只有明确的“记住，……”或“以后叫我……”才会写入长期记忆，普通聊天和提问不会自动保存。
- 重复的偏好不会添加两次。
- 说“记住，我明天要考试”这类当前只支持名字和偏好以外的事项，会得到使用提示，不会假装已经永久保存。
- 命令是规则匹配的，不经过 DeepSeek；ASR 识别错了名字时，再说一次“记住，我叫……”即可覆盖。

## 在对话里怎么生效

1. 语音识别出用户文本。
2. `handle_turn()` 先用 `MemoryStore.apply_command()` 检查“记住……”指令；命中则直接回复并写盘。
3. 其他问题交给预设或 DeepSeek；调用前把 `MemoryStore.prompt_context()` 作为 system 消息放在历史对话后面。
4. 历史较短（最多 20 条）且只在内存中；长期记忆在单独的 JSON 文件中，所以**服务器重启后历史对话清空，但名字和偏好仍在**。

例如，保存“我叫小明”和“我喜欢喝无糖可乐”后重启，再问“我叫什么？”“我喜欢什么？”，模型能从长期记忆里回答。

## 容错

- 写入使用临时文件 + `os.replace()`，避免写到一半留下损坏的 JSON。
- 如果 `memory.json` 无法解析，服务器会记录错误并在本轮使用默认空白记忆，不会覆盖原文件，方便手动修复。
- 运行时日志会显示 `长期记忆已加载：memory.json（用户名字已记录/未记录，用户偏好 N 条）`；语音更新会打印 `[长期记忆] ...`。

## 测试

```powershell
python -m unittest discover -s server/tests -v
```

`server/tests/test_memory_store.py` 覆盖：名字/偏好的多种说法、问句不误记、重复偏好去重、重启后重新加载、损坏文件保护。
