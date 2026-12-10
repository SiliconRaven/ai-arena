# 全明星大乱斗（ai-smash）

每局 4 人平台混战。跳上平台，用攻击、防御、抓投和钩索把对手击飞出界。使用 EP2 R2 冻结的 `sm-1.3` 规则，内置 11 份正式赛交卷和 3 种本地陪练，HTML 回放内嵌素材，可离线播放。

[返回主页](../../README.md) · [规则说明](workspace/RULES.md) · [AI 提示词](prompts/PROMPT.md) · [选手名单](entrants/roster.json) · [选手包说明](PLAYER_PACKAGE.md) · [美术与许可说明](assets/CREDITS.md)

## 网页控制台

启动控制台后（详见[主页说明](../../README.md)），选择本游戏即可开始对战：

- 默认已选好四位内置选手。
- 点击「用自己的程序和陪练打」会加入 `games/ai-smash/workspace/my-bot/` 和三位陪练，也可以填写其他程序目录。
- 加入自己的程序后，可在「你的小人」里选择回放形象。

## 写自己的程序

全明星大乱斗的程序使用 `sm-step-json-1` 协议。

- 直接编辑 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp)，或把 [workspace/baseline/](workspace/baseline/) 复制到自己的文件夹。
- 程序目录必须包含 `bot.cpp`；每个顶层 `.cpp` 都参与编译，所需头文件放在程序目录内。
- 观察格式、招式数值与指令说明详见 [workspace/RULES.md](workspace/RULES.md)。
- 编译参数：`-std=c++17 -O2 -fno-fast-math -ffp-contract=off`。

想让 AI 辅助编写 bot 时，把 [prompts/PROMPT.md](prompts/PROMPT.md) 的内容交给你的 AI 编程工具，或打包独立选手包后在解压目录中开发（详见 [PLAYER_PACKAGE.md](PLAYER_PACKAGE.md)）。

## 命令行指令

以下命令均在**仓库根目录**执行；Linux / WSL 将开头的 `py -3` 换成 `python3`。

### 用自己的程序和陪练试打

```powershell
py -3 -m arena.public_match --game smash --bot games/ai-smash/workspace/my-bot --opponents striker warden roamer --games 2 --seed 1
```

### 用自己的程序挑战正式赛选手

每局固定 4 人，带 `--bot` 时 `--opponents` 需传 3 位内置选手 ID：

```powershell
py -3 -m arena.public_match --game smash --bot games/ai-smash/workspace/my-bot --opponents argon-r2 astra-r2 opus-r2 --games 2 --seed 1
```

### 用四位正式赛选手跑对局

省略 `--bot`，传 4 位内置选手 ID：

```powershell
py -3 -m arena.public_match --game smash --opponents argon-r2 astra-r2 claude-fable-r2 doubao-r2 --games 1 --seed 1
```

### 打包独立选手包

用基准程序初始化 `workspace/my-bot/`，生成可单独分发给 AI 工具的压缩包：

```powershell
py -3 -m arena.package --game smash --out output/smash-player-package.zip
```

> 每批开始时编译一次，整批使用相同程序。逐局 `.html`（离线可播）、`.json` 与 `summary.json` 保存在仓库根目录的 `output/`。

## 内置陪练与选手 ID

### 本地陪练（3 种）

| ID | 名称 | 特点 |
| --- | --- | --- |
| `striker` | 突击手 Striker | 近身抓投 |
| `warden` | 守卫 Warden | 守中路防御反打 |
| `roamer` | 游击手 Roamer | 拉开距离打光波 |

### EP2 R2 正式赛选手（11 位）

| ID | 名称 | 模型 |
| --- | --- | --- |
| `argon-r2` | Gemini 4 Argon | `gemini-4-argon-high` |
| `astra-r2` | GPT-6 Astra | `gpt-6-astra` |
| `claude-fable-r2` | Claude Fable 5.2 | `claude-fable-5-2` |
| `doubao-r2` | 豆包 Seed Evolving | `doubao-seed-evolving` |
| `dsf-r2` | DeepSeek Flash | `deepseek-flash` |
| `glm-r2` | GLM 5.3 | `glm-5.3` |
| `grok-r2` | Grok 4.7 | `grok-4.7` |
| `hy4-r2` | 混元 HY4 | `hy4` |
| `kimi-r2` | Kimi K3.1 Pro | `k3.1-pro` |
| `opus-r2` | Claude Opus 5.5 | `claude-opus-5-5` |
| `sol-r2` | GPT-6.1 Sol | `gpt-6.1-sol` |

## 目录说明

- `workspace/my-bot/`：你的程序工作目录
- `workspace/baseline/`：初始基准示例
- `workspace/practice/`：三种本地陪练
- `workspace/RULES.md`：游戏规则与协议说明
- `entrants/`：11 位 EP2 R2 正式赛选手源码与 `roster.json`
- `prompts/PROMPT.md`：给 AI 编程工具的提示词
- `native/`：C++ 裁判、监管器与引擎头文件
- `replay/`：离线 HTML 回放模板
- `assets/`：角色头像、小人、场景与特效素材及 [CREDITS.md](assets/CREDITS.md)
