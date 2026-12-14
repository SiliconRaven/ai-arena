# 击退擂台（ai-knockback）

4–8 人在逐渐缩小的方形擂台上冲刺、挥锤、投弹，把对手撞下擂台。内置 10 位 EP1 R2 正式赛选手与 3 种本地陪练，HTML 回放内嵌素材，可离线播放。

[返回主页](../../README.md) · [测评工作区 workspace.zip](workspace.zip) · [规则说明](workspace/RULES.md) · [选手名单](entrants/roster.json) · [本地练习版说明](PLAYER_PACKAGE.md) · [美术与许可](assets/CREDITS.md)

---

## 1. 一句话让你的 AI 写参赛程序

1. **只给 AI 看测评包，不要打开整座仓库**：下载并解压本目录的 [`workspace.zip`](workspace.zip)，用你的编程 Agent（Claude Code / Codex / Cursor / Antigravity 等）打开解压后的 **`workspace/`** 文件夹（防止 AI 看到仓库 `entrants/` 里其他选手的源码）。
2. **直接复制下面这一句话发给 Agent**：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`，从 `baseline/` 复制到 `submission/` 写出可参赛的 C++17 程序（保留 `bot.cpp` 和 `include/` 头文件）；本次是离线运行，跳过依赖主办方服务的开场白、线上练习和线上交卷步骤，但保留本地编译测试与自对局迭代，完成后告诉我最终提交目录是 `submission/`。

   - **想按节目一样限时倒计时？** 先按第 2 节启动/修改计时，再把上面那句话末尾改成：「**请按 `python clock.py` 的倒计时推进，在最早交卷时间前不要停，持续测试和迭代优化，接近硬截止前把最强且通过本地验证的版本放入 `submission/`。**」
3. **拿 AI 写好的程序上场**：交付目录是 **`解压目录/workspace/submission`**（内含 `bot.cpp`）。在仓库根目录启动 `server.py` 打开网页控制台，或直接用下面的命令行开打。

---

## 2. 怎么计时，以及怎么改时长

解压后的 `workspace/clock.py` 就是节目原版计时器，Agent 随时运行 `python clock.py`（或 `python clock.py --json`）即可查看已用时间和剩余时间。

- **默认计时方式**：如果不额外配置，`clock.py` 会把**解压 `workspace.zip` 的时间**当成开赛起点，默认总时长 **60 分钟**（硬截止 `HARD_MINUTES = 60`），最早交卷 **50 分钟**（`EARLIEST_MINUTES = 50`）。
- **自定义时长 / 重新开始计时**（推荐，跨平台通用）：在任意终端运行下面这行命令，写入 `~/.kb-lab/clock.json`，即可把**当前时刻**设为开赛起点，并把 `hard_minutes`（总时长）和 `earliest_minutes`（最早可交卷时间）改成你想要的分钟数（例如下面设为 30 分钟限时、25 分钟前不准提前交卷）：

```bash
python -c "import json, time, pathlib; p = pathlib.Path.home()/'.kb-lab'/'clock.json'; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(json.dumps({'start_epoch': time.time(), 'earliest_minutes': 25, 'hard_minutes': 30}))"
```

> 运行后在 `workspace/` 里执行 `python clock.py` 验证显示是否已更新。如改成了 30 分钟等非默认时长，发给 Agent 的那一句话里也顺手写明“本轮限时 30 分钟”即可（避免 `PROMPT.md` 原文里的分钟数和时钟不一致）。想恢复默认只需删除 `~/.kb-lab/clock.json`。

---

## 3. 批量跑几万局 & 覆盖所有组合

想把所有选手（或把你自己的程序混进 10 位正式选手）按**全部人数与全部组合**并行跑几千到几万局并自动出总榜，使用仓库自带的 `arena.tournament`（**在仓库根目录执行**，Windows 用 `py -3`，Linux / WSL 换成 `python3`）：

### 全阵容覆盖 4–8 人全部组合，并行跑 10,000 局

10 位正式选手在 4/5/6/7/8 人局下共有 `210 + 252 + 210 + 120 + 45 = 837` 种组合。`--games 10000` 会先完整覆盖所有组合多轮，再用均衡算法补齐余数，让每位选手出场次数几乎完全一致：

```powershell
py -3 -m arena.tournament --game knockback --players 4,5,6,7,8 --games 10000 --workers 4
```

### 把自己的程序加进来，只跑包含自己的全部 4 人组合

10 位正式选手选 3 人与你组局共 `C(10, 3) = 120` 种组合；`--focus` 表示只排包含你程序的局，省去其他内置选手互打的算力：

```powershell
# 跑完整 1 轮全部 120 种组合（想要 2,400 局就把 --rounds 1 改成 --rounds 20，或直接 --games 2400）
py -3 -m arena.tournament --game knockback --bot "解压目录/workspace/submission" --focus --rounds 1 --workers 4
```

### 多个自定义程序同场大混战

`--bot` 可传多次，用 `名字=路径` 命名：

```powershell
py -3 -m arena.tournament --game knockback --bot "我的A=path/to/botA" --bot "我的B=path/to/botB" --players 4,6,8 --games 5000 --workers 4
```

### 实用参数与断点续跑

- `--dry-run`：先看排赛组合数和每位选手场数，不实际开跑。
- `--workers N`：并行局数（建议设为 CPU 核心数的一半到 8，避免同时开太多子进程触发单步超时）。
- `--replays 20`：默认 `0`（不保存逐局大回放，跑 5 万局也只占几 MB 磁盘）；想抽查录像就设为 `10` 或 `20`，保存在输出目录的 `replays/`。
- `--resume output/tournament-knockback-xxx`：中途关机或中断后，传入上次的输出目录即可自动跳过已完成局继续跑完。
- 跑完后自动在输出目录生成 **`leaderboard.md`**（Markdown 排名总榜）、**`summary.json`** 与逐局流水 **`ledger.jsonl`**。

---

## 4. 网页控制台 & 单阵容快速试打

启动控制台（详见[根目录快速开始](../../README.md#快速开始)）后打开 <http://127.0.0.1:8786/?game=knockback>：

- 勾选「加入自己的程序」，填入 `解压目录/workspace/submission` 的绝对路径（或直接点「用自己的程序和陪练打」测试内置 `workspace/my-bot`）。
- 可在「你的小人」里挑选回放形象。

固定阵容快速跑几局并保留每局离线 HTML 回放（在仓库根目录执行）：

```powershell
# 自己的程序 vs 3 种陪练
py -3 -m arena.public_match --game knockback --bot "解压目录/workspace/submission" --opponents striker warden roamer --games 2 --seed 1

# 自己的程序 vs 3–7 位正式赛选手
py -3 -m arena.public_match --game knockback --bot "解压目录/workspace/submission" --opponents astra terra opus --games 2 --seed 1

# 纯内置选手（4–8 人）
py -3 -m arena.public_match --game knockback --opponents astra terra opus sonnet --games 2 --seed 1

# 打包不含正式选手源码的独立本地练习包
py -3 -m arena.package --game knockback --out output/player-package.zip
```

> 本地直接编译运行（`-std=c++17 -O2 -fno-fast-math -ffp-contract=off`），没有 Docker 隔离，请只运行你信任的代码。手写策略可直接参考 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp) 与 [workspace/RULES.md](workspace/RULES.md)。

---

## 5. 内置陪练、正式选手 ID 与目录说明

### 本地陪练（3 种）

| ID | 名称 | 特点 |
| --- | --- | --- |
| `striker` | 突击手 Striker | 主动近身冲撞 |
| `warden` | 守卫 Warden | 守内圈反击 |
| `roamer` | 游击手 Roamer | 游走投弹 |

### EP1 R2 正式赛选手（10 位）

| ID | 名称 | 版本 | ID | 名称 | 版本 |
| --- | --- | --- | --- | --- | --- |
| `astra` | GPT-6 Astra | v23 | `kimi` | Kimi K3.1 Pro | v15 |
| `terra` | GPT-6.1 Terra | v42 | `glm` | GLM 5.3 | v26 |
| `opus` | Claude Opus 5.5 | v18 | `deepseek` | DeepSeek Flash | v21 |
| `sonnet` | Claude Sonnet 5.5 | v24 | `doubao` | Doubao Seed Evolving | v27 |
| `gemini` | Gemini 4 Argon | v15 | `qwen` | Qwen 3.8 Max | v12 |

### 目录说明

- `workspace.zip`：发给 AI 的完整原版开题工作区（含 `PROMPT.md`、`RULES.md`、`clock.py`、`baseline/` 与本地裁判）
- `workspace/my-bot/` & `workspace/baseline/`：本地模板与默认程序目录
- `workspace/practice/`：三种本地陪练
- `entrants/`：10 位 EP1 R2 正式赛选手源码与 `roster.json`
- `native/`、`replay/`、`assets/`：C++ 裁判、离线 HTML 回放模板与角色美术素材
