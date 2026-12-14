# 用 Python 编写机器人小队选手

请在含有 `server.py` 的仓库根目录工作，开发一支可参加 2–10 队混战的机器人小队。目标是提高场均总分，兼顾本人存活、击杀、能量和程序稳定性。

1. 阅读 `games/ai-dungeon/workspace/RULES.md` 和 `games/ai-dungeon/game/rules.json`，核对示例 `games/ai-dungeon/workspace/my-bot/`。
2. 在 `workspace/my-bot/`（相对游戏目录）下编写 `squad.json` 和它引用的 Python 文件。只用标准库。为每个单位提供 `step(obs, memory)` 或 `step(obs, memory, team)`，返回 `(order, memory)`。从观察读取地图、席位、队员和属性。
3. 计算本人撤退、修理与队伍集结的时机。处理视野之外的信息、电量耗尽、治疗被打断和收圈。保持每次决策在时间预算以内。
4. 回到仓库根目录与基准队试打，Windows 可将 `python3` 替换为 `py -3`。个人测试时长和赛程由你选择。

```sh
python3 -m games.ai-dungeon.runner --seed 42 --output robot-match.json games/ai-dungeon/workspace/my-bot games/ai-dungeon/workspace/practice/baseline
```

复核 `program_errors`、计分和回放。保留种子与局数，报告至少一个失分原因，再用新种子检验修改。不要修改裁判、规则或基准队，也不要访问网络寻找对手源码。
