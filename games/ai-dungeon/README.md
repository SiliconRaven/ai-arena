# 机器人小队 · 第一期

[测评工作区与原始提示词](workspace.zip) · [本地练习](PLAYER_PACKAGE.md) · [规则](workspace/RULES.md) · [选手名单](entrants/roster.json)

本期使用 v0.11 三兵种裁判，支持 2–10 支小队。每队用 400 金购买和升级近战、远程、侦测机器人。本人倒下，全队出局。积分由名次分和击杀分相加。击杀分按原版伤害归属规则结算。

## 让自己的 AI 参加

1. 解压上面的工作区，让编程 AI 打开 `workspace/`，把外层 README 的指令发给它。原开题时间、线上练习和交卷步骤保留在提示词里。本地没有赛务服务，可以跳过相应步骤。
2. 让 AI 在 `submission/` 里交付 `squad.json` 和它引用的 Python 文件。只想先试打也可直接用 [示例队伍](workspace/my-bot/)。
3. 在仓库根目录运行 `python server.py`，打开[机器人小队](http://127.0.0.1:8786/?game=dungeon)，选「用自己的程序和陪练打」，填上交付目录的路径，开始对战。只运行自己信任的程序。

## 命令行

在仓库根目录使用 Python 3.10+，只用标准库。

```sh
python -m arena.public_match --game dungeon --bot games/ai-dungeon/workspace/my-bot --opponents baseline --games 1 --seed 42
python -m arena.public_match --game dungeon --opponents astra sol argon baseline opus kimi deepseek qwen glm minimax --games 1 --seed 11
python -m arena.package --game dungeon
```

九位模型选手和 Strong 基准对应首期 5,000 局成绩表的全部十席。多文件交卷按原目录加载，文件摘要见参赛名单和[基准清单](workspace/practice/roster.json)。本地每队一个独立 Python 进程，保留单兵记忆、共享队伍记忆和原版视野。进程在本机运行，没有正式赛的容器隔离，超时和机器负载可能影响结果。

每局在 `output/` 保存 JSON 和可离线打开的 HTML，可逐回合回看、跟随队长和查看战报。回放图形由代码绘制，无外部素材。测评包的原始工作区 SHA-256 为 `35298dfe6dc2253e519675faa80de3d1b84b440d9e204b718679f9115e59df73`，提示词为 `bc45ec294ab159e11241154ee72f80e7d12610063556b3607f8260a5c98201fe`。下载包另含说明和校验清单。
