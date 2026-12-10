# 推车护送（ai-escort）

4v4v4 三队共 12 人迷雾地图滑步弓对战。在战争迷雾中用滑步蓄力弓、燃烧瓶和队长无人机争夺电池与公共充电桩，护送推车冲线。内置 EP1 正式赛 3 支战队共 12 位选手的交卷与 5 档内置陪练，3 队 12 个席位的队友和对手可以完全自由混搭；3D 回放台使用纯程序化建模并直接显示选手名字。

[返回主页](../../README.md) · [规则说明](workspace/RULES.md) · [本地开发提示词](prompts/PROMPT.md) · [EP1 队长原版提示词](prompts/EP1_ORIGINAL_CAPTAIN.md) · [EP1 队员原版提示词](prompts/EP1_ORIGINAL_MEMBER.md) · [选手名单](entrants/roster.json) · [选手包说明](PLAYER_PACKAGE.md) · [开源与说明](assets/CREDITS.md)

## 网页控制台

启动控制台后（详见[主页说明](../../README.md)），选择本游戏即可开始对战：

- 可选择单张地图或「6 张正式图轮换」。
- 先点快捷阵容再自由修改任意席位——3 支队伍共 12 个席位（每队 1 号位为控无人机的队长）都可以任选「我的程序」、12 位 EP1 正式选手或 5 档内置陪练，队友与对手完全自由组合，也支持同程序多席出战。
- 回放保存为 JSON，通过本地控制台的 3D 回放台观看。

## 写自己的程序

直接编辑 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp)（[workspace/baseline/](workspace/baseline/) 保留初始起手模板）：

- 在 `namespace contestant` 中实现 `decide_self(eng, nav, my_pid)`，或带队内 24 位消息板的 4 参数版 `decide_self(eng, nav, my_pid, board)`。
- 引擎会按席位在独立命名空间内编译 `bot.cpp`。完整规则、动作结构与迷雾裁剪字段见 [workspace/RULES.md](workspace/RULES.md)。
- 也可直接用与正式赛同款的 [workspace/bench.cpp](workspace/bench.cpp) 做高速单机压测。

想让 AI 辅助编写 bot 时，把 [prompts/PROMPT.md](prompts/PROMPT.md) 的内容交给你的 AI 编程工具（同目录还保留了 EP1 正式赛队长和队员收到的原版提示词 `EP1_ORIGINAL_CAPTAIN.md` 与 `EP1_ORIGINAL_MEMBER.md` 供参考），或打包独立选手包后在解压目录中开发（详见 [PLAYER_PACKAGE.md](PLAYER_PACKAGE.md)）。

## 命令行指令

除 `bench.cpp` 压测外，以下命令均在**仓库根目录**执行；Linux / WSL 将开头的 `py -3` 换成 `python3`。

常用参数说明：

- `--team0` / `--team1` / `--team2`：传 1 个 ID 自动填满 4 席；传逗号分隔的 4 个 ID 分别指定 1–4 号位（1 号位为控无人机的队长）。
- `--bot`：指定你的程序目录，所有填 `self` 的席位都会编译该目录的 `bot.cpp`。
- `--map`：指定单张地图 ID，或填 `all` 做 6 张正式图轮换（默认 `all`）。
- `--names`：可选，逗号分隔自定义三支队伍名。

### 用自己的程序 + 陪练试打

用自己的程序打 1 号位队长 + 3 名二档陪练，对阵 3 档队与 4 档队：

```powershell
py -3 -m arena.public_match --game escort --bot games/ai-escort/workspace/my-bot --team0 self,tier2_mid,tier2_mid,tier2_mid --team1 tier3_strong --team2 tier4_master --map vortex --games 2 --seed 42
```

4 个席位全用自己的程序，6 图轮换对阵双 4 档大师队：

```powershell
py -3 -m arena.public_match --game escort --bot games/ai-escort/workspace/my-bot --team0 self,self,self,self --team1 tier4_master --team2 tier4_master --map all --games 6 --seed 1
```

### EP1 原班三队（6 图轮换）

```powershell
py -3 -m arena.public_match --game escort --team0 astra,sol,stepfun,glm --team1 neon,carbon,kimi,deepseek --team2 fable,opus,qwen,minimax --map all --games 2 --seed 1
```

### 自己的程序与正式选手自由混搭

```powershell
py -3 -m arena.public_match --game escort --bot games/ai-escort/workspace/my-bot --team0 self,sol,carbon,opus --team1 astra,neon,fable,tier4_master --team2 tier3_strong --map vortex --games 1 --seed 42
```

### 使用 `bench.cpp` 高速本地压测

在 `games/ai-escort/` 目录执行（Linux / WSL 去掉 `-static` 与 `.exe`）：

```powershell
cd games/ai-escort
g++ -O2 -std=c++17 -fno-fast-math -ffp-contract=off -static -I. -Iworkspace/my-bot workspace/bench.cpp -o ../../output/escort-bench.exe
..\..\output\escort-bench.exe --slot 0 --teammates tier2_mid --suite --vs tier2_mid,tier3_strong --seed 42
```

### 打包独立选手包

用起手模板初始化 `workspace/my-bot/`，生成可单独分发给 AI 工具的压缩包：

```powershell
py -3 -m arena.package --game escort --out output/escort-player-package.zip
```

> 每批开始时编译一次，整批使用相同程序。逐局回放 `.json` 与 `summary.json` 保存在仓库根目录的 `output/`。

## 内置陪练、选手与地图 ID

### 内置陪练（5 档）

| ID | 名称 | 说明 |
| --- | --- | --- |
| `starter` | 起手模板 | 官方起手模板 |
| `tier1_weak` | 1档陪练 · 新兵 | 入门档内置陪练 |
| `tier2_mid` | 2档陪练 · 正规 | 中等档内置陪练 |
| `tier3_strong` | 3档陪练 · 猎人 | 高强档内置陪练 |
| `tier4_master` | 4档陪练 · 大师 | 最高档内置陪练 |

### EP1 正式赛选手（3 支战队共 12 位）

| 战队 | 1号位（队长） | 2号位 | 3号位 | 4号位 |
| --- | --- | --- | --- | --- |
| GPT 队 | `astra` (Astra) | `sol` (Sol) | `stepfun` (Step) | `glm` (GLM) |
| Gemini 队 | `neon` (Neon) | `carbon` (Carbon) | `kimi` (Kimi) | `deepseek` (DeepSeek) |
| Claude 队 | `fable` (Fable) | `opus` (Opus) | `qwen` (Qwen) | `minimax` (MiniMax) |

### 地图列表（6 张）

| ID | 地图名 |
| --- | --- |
| `vortex` | 星旋回廊 |
| `orbit` | 星环枢纽 |
| `hive` | 蜂巢花园 |
| `prism` | 棱镜温室 |
| `clover` | 三叶迷园 |
| `bastion` | 星芒堡垒 |

传 `--map all` 时按上述 6 张正式图轮换。

## 目录说明

- `workspace/my-bot/bot.cpp`：你的程序工作文件
- `workspace/baseline/bot.cpp`：初始起手模板备份
- `workspace/bench.cpp`：与正式赛一致的 C++ 本地压测器
- `workspace/RULES.md`：完整规则、动作与迷雾字段说明
- `entrants/`：EP1 正式赛 12 位选手源码与 `roster.json`
- `game/`：全部数值表 `rules.json` 与 6 张地图 `maps.json`
- `prompts/`：本地开发提示词与 EP1 原版队长/队员提示词
- `native/`：C++17 引擎、裁判、席位进程壳与 5 档内置陪练
- `replay/`：纯程序化建模的 Three.js 3D 回放器
- `assets/CREDITS.md`：程序化建模与 Three.js 开源说明
