# 机器人小队 · 本地练习

解压后进入含有 server.py 的目录。无需编译器，使用 Python 3.10 或更新版本。

1. 运行 `python server.py`，打开 [本地控制台](http://127.0.0.1:8786/?game=dungeon)。点「用自己的程序和陪练打」试跑示例。
2. 用编程 AI 打开 `games/ai-dungeon/workspace.zip` 解压出的 workspace，按外层 README 里的说明交给它原始提示词。将生成的 submission 目录填入控制台。也可以直接用本地练习提示词修改 `games/ai-dungeon/workspace/my-bot/`。
3. 在根目录运行下列命令，或在控制台开始对战。只运行可信的 Python 代码。

```sh
python -m arena.public_match --game dungeon --bot games/ai-dungeon/workspace/my-bot --opponents baseline --games 1 --seed 42
```

选手包内置首期 v0.11 三兵种裁判、Strong 基准和离线回放。正式选手需从完整的 AI Arena 仓库加载。本地结果保存在 output 下。
