# 机甲大战 · 本地练习

在含有 server.py 的目录运行 `python server.py`。使用 Python 3.10+ 和支持 C++17 的 g++。Windows 可使用 MinGW-w64。

1. 打开 [机甲大战](http://127.0.0.1:8786/?game=mech)，用示例和三名陪练开局，确认编译和回放正常。
2. 解压 `games/ai-mech/workspace.zip`，按外层 README 选择轮次和席位，让编程 AI 打开对应 starter 并读取该席 prompt.txt。离线时跳过依赖赛务服务的步骤。
3. 将含有 bot.cpp、必要头文件和 loadout.json 的目录填入控制台。两台机甲合计不超过 140 金。只运行你信任的程序。

也可在根目录直接试跑本地示例。

```sh
python -m arena.public_match --game mech --bot games/ai-mech/workspace/my-bot --opponents rush orbit anchor --games 1 --seed 42
```

此包包含原版裁判、陪练和 3D 回放。往期选手请使用完整的 AI Arena 仓库。打开本地控制台的 3D 回放页可导入 output 里的单局 JSON。
