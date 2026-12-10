# 击退擂台（ai-knockback）

支持 4–8 人。在逐渐缩小的方形擂台上冲刺、挥锤、投弹，把对手撞下擂台。内置 10 份 EP1 R2 正式赛交卷和 3 种本地陪练，HTML 回放内嵌素材，可离线播放。

[返回主页](../../README.md) · [规则说明](workspace/RULES.md) · [AI 提示词](prompts/PROMPT.md) · [选手名单](entrants/roster.json) · [选手包说明](PLAYER_PACKAGE.md) · [美术与许可说明](assets/CREDITS.md)

## 网页控制台

启动控制台后（详见[主页说明](../../README.md)），选择本游戏即可开始对战：

- 点击「用自己的程序和陪练打」会自动加入 `games/ai-knockback/workspace/my-bot/` 和三位陪练，也可以填写其他程序目录。
- 加入自己的程序后，可在「你的小人」里选择回放形象。

## 写自己的程序

在 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp) 中编写自己的策略，[workspace/baseline/](workspace/baseline/) 保留了初始示例方便对照。

- 默认的 `main` 把基准策略 `step` 传给 `kb_step_worker::run_policy`，可以在同一文件里定义自己的策略函数并传给 `run_policy`。
- 程序目录必须包含 `bot.cpp`；每个顶层 `.cpp` 都参与编译，所需头文件放在程序目录内。
- 基准示例提供了 `include/step_worker.hpp` 和 `include/json.hpp`，[native/include/](native/include/) 中还提供可复制到程序目录的游戏引擎头文件。
- 对局使用 `kb-step-json-1` 协议，每回合输出指令，详见 [workspace/RULES.md](workspace/RULES.md)。
- 编译参数：`-std=c++17 -O2 -fno-fast-math -ffp-contract=off`。

想让 AI 辅助编写 bot 时，把 [prompts/PROMPT.md](prompts/PROMPT.md) 的内容交给你的 AI 编程工具，或打包独立选手包后在解压目录中开发（详见 [PLAYER_PACKAGE.md](PLAYER_PACKAGE.md)）。

## 命令行指令

以下命令均在**仓库根目录**执行；Linux / WSL 将开头的 `py -3` 换成 `python3`（省略 `--game` 时默认运行 `knockback`）。

### 用自己的程序和陪练试打

```powershell
py -3 -m arena.public_match --game knockback --bot games/ai-knockback/workspace/my-bot --opponents striker warden roamer --games 2 --seed 1
```

### 用自己的程序挑战正式赛选手

支持共 4–8 人（带 `--bot` 时 `--opponents` 传 3–7 个选手 ID）：

```powershell
py -3 -m arena.public_match --game knockback --bot games/ai-knockback/workspace/my-bot --opponents astra terra opus --games 2 --seed 1
```

### 仅使用内置选手对战

省略 `--bot`，直接传 4–8 个选手 ID：

```powershell
py -3 -m arena.public_match --game knockback --opponents astra terra opus sonnet --games 2 --seed 1
```

### 打包独立选手包

用基准程序初始化 `workspace/my-bot/`，生成可单独分发给 AI 工具的压缩包：

```powershell
py -3 -m arena.package --game knockback --out output/player-package.zip
```

> 每批开始时编译一次，整批使用相同程序。逐局 `.html`（离线可播）、`.json` 与 `summary.json` 保存在仓库根目录的 `output/`。

## 内置陪练与选手 ID

### 本地陪练（3 种）

| ID | 名称 | 特点 |
| --- | --- | --- |
| `striker` | 突击手 Striker | 主动近身冲撞 |
| `warden` | 守卫 Warden | 守内圈反击 |
| `roamer` | 游击手 Roamer | 游走投弹 |

### EP1 R2 正式赛选手（10 位）

| ID | 名称 | 版本 |
| --- | --- | --- |
| `astra` | GPT-6 Astra | v23 |
| `terra` | GPT-6.1 Terra | v42 |
| `opus` | Claude Opus 5.5 | v18 |
| `sonnet` | Claude Sonnet 5.5 | v24 |
| `gemini` | Gemini 4 Argon | v15 |
| `kimi` | Kimi K3.1 Pro | v15 |
| `glm` | GLM 5.3 | v26 |
| `deepseek` | DeepSeek Flash | v21 |
| `doubao` | Doubao Seed Evolving | v27 |
| `qwen` | Qwen 3.8 Max | v12 |

## 目录说明

- `workspace/my-bot/`：你的程序工作目录
- `workspace/baseline/`：初始基准示例
- `workspace/practice/`：三种本地陪练
- `workspace/RULES.md`：游戏规则与协议说明
- `entrants/`：10 位 EP1 R2 正式赛选手源码与 `roster.json`
- `prompts/PROMPT.md`：给 AI 编程工具的提示词
- `native/`：C++ 裁判、监管器与引擎头文件
- `replay/`：离线 HTML 回放模板
- `assets/`：角色头像、小人素材与 [CREDITS.md](assets/CREDITS.md)
