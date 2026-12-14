# 机甲大战 · 第一期

[原始测评工作区与各席提示词](workspace.zip) · [本地练习](PLAYER_PACKAGE.md) · [配装和对战规则](workspace/RULES.md) · [原始阵容](entrants/roster.json) · [模型与组件许可](replay/assets/CREDITS.txt)

2 对 2。16 位选手在两轮团体赛和一次双机单人赛中共占 64 个席位。每队两台机甲共用 140 金预算，每台还要分别满足重量与供电限制。机甲采用各席提交的配装。原始规则版本为 me-0.11，共 12 张地图。

## 让 AI 写一台机甲

下载工作区，打开 `workspace/round-1/starter/`，将同轮 `prompts/队名/seat-0/prompt.txt` 交给编程 AI。告诉它按题目在 `submission/` 交付 C++17 的 `bot.cpp`、依赖的头文件和 `loadout.json`，本地跳过依赖赛务服务的队内通信、计时及提交。要单人写两台机甲可使用第二轮任务。两轮均保留原始公共文件和按席位发送的提示词，第二轮未包含往期私人作答、队内邮箱和服务器比赛录像。

在仓库根目录运行 `python server.py`，打开 [机甲大战](http://127.0.0.1:8786/?game=mech)，可选往期原配阵容或自行指定四席。勾选加入自己的程序后，把文件夹填为 AI 交付的 submission，自己占青方 1 号。请只运行可信代码。

## 命令行

需要 Python 3.10+ 与支持 C++17 的 g++。四席顺序为青方两台、橙方两台。后缀 `-team1`、`-team2` 表示两轮团体赛，`-solo1`、`-solo2` 为双机单人赛的两个席位。

```sh
python -m arena.public_match --game mech --opponents astra-team2 deepseek-team2 hydrogen-team2 grok-team2 --games 1 --seed 42
python -m arena.public_match --game mech --bot games/ai-mech/workspace/my-bot --opponents rush orbit anchor --map corners --games 1 --seed 42
python -m arena.mech_match --bots A1=games/ai-mech/workspace/my-bot A2=games/ai-mech/workspace/baseline baseline anchor --games 1 --seed 42
python -m arena.package --game mech
```

陪练为 baseline、rush、orbit、anchor。首次编译写入 output/cache。指定地图时种子调整到对应地图，同图连战每次增加 12。回放 JSON 和 summary.json 存入 output，可通过本地服务的 [3D 回放页](http://127.0.0.1:8786/mech-replay/index.html) 导入。回放包含原版轻型、重型机体和 17 套涂装，需要 WebGL 2。
