# 机器人小队（ai-dungeon · 首期三兵种）

2–10 支小队同场混战，使用纯 Python 3.10+（无需安装 `g++`）。每队用 400 金购买和升级近战、远程、侦测机器人，本人倒下则全队出局。内置首期 v0.11 正式赛 9 位模型选手和 Strong 基准，HTML 回放可离线打开。

新导出的回放内嵌参赛队长的[角色图与八帧行走动作](assets/CREDITS.md)。用「队长立绘」切换角色和几何标记。地图太小时会自动显示标记，点击队伍即可放大跟随。也可直接打开 [回放页](replay/index.html) 并拖入旧 JSON。陪练和未知队长仍用编号标记。

[返回主页](../../README.md) · [测评工作区 workspace.zip](workspace.zip) · [规则说明](workspace/RULES.md) · [选手名单](entrants/roster.json) · [本地练习版说明](PLAYER_PACKAGE.md)

---

## 1. 一句话让你的 AI 写参赛程序

1. **只给 AI 看测评包，不要打开整座仓库**：下载并解压本目录的 [`workspace.zip`](workspace.zip)，用你的编程 Agent 打开解压后的 **`workspace/`** 文件夹（避免 AI 看到 `entrants/` 里其他选手源码）。
2. **直接复制下面这一句话发给 Agent**：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`，从 `baseline/` 复制到 `submission/` 写出只用 Python 标准库的参赛小队（交付 `squad.json` 和它引用的 `.py` 文件，需兼容 2–10 队对局）；本次是离线运行，跳过依赖主办方服务的线上练习与线上交卷步骤，但请用本地裁判多人数充分测试和迭代优化，完成后告诉我最终目录是 `submission/`。

   - **想按节目一样限时倒计时？** 先按第 2 节启动/修改计时，再把上面那句话末尾改成：「**请按 `python clock.py` 的倒计时推进，在最早交卷时间前不要停，持续在本地对局中测试和迭代优化，接近硬截止前把最强且通过验证的版本放入 `submission/`。**」
3. **拿 AI 写好的程序上场**：交付目录是 **`解压目录/workspace/submission`**（内含 `squad.json` 和 `.py` 文件）。在仓库根目录启动 `server.py` 或用下面命令行开打。

---

## 2. 怎么计时，以及怎么改时长

解压后的 `workspace/clock.py` 就是节目原版计时器，Agent 随时运行 `python clock.py`（或 `python clock.py --json`）即可查看已用与剩余时间。

- **默认计时方式**：未配置时，`clock.py` 把**解压 `workspace.zip` 的时间**当成开赛起点，默认总时长 **60 分钟**（`HARD_MINUTES = 60`），最早交卷 **50 分钟**（`EARLIEST_MINUTES = 50`）。
- **自定义时长 / 重新开始计时**（推荐，跨平台通用）：在任意终端运行下面这行命令写入 `~/.dungeon-lab/clock.json`，把**当前时刻**设为起点，并自由设置总时长与最早交卷时间（下面示例为首期节目同款 **60 分钟**硬截止、**30 分钟**最早交卷；改成任意分钟数即可）：

```bash
python -c "import json, time, pathlib; p = pathlib.Path.home()/'.dungeon-lab'/'clock.json'; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(json.dumps({'start_epoch': time.time(), 'earliest_minutes': 30, 'hard_minutes': 60}))"
```

> 运行后在 `workspace/` 中执行 `python clock.py` 验证生效；若改成了 30 分钟等非 60 分钟总时长，在发给 Agent 的那一句话里也顺手写明新总时长即可。删除 `~/.dungeon-lab/clock.json` 即恢复默认。

---

## 3. 批量跑几万局 & 覆盖所有组合

想复现首期 10 席（9 位模型选手 + Strong 基准）跨 2/4/6/8/10 人档位的 **5,000 局 / 上万局**批量循环赛，或者把你自己的程序混进去跑全组合出总榜，使用 `arena.tournament`（**在仓库根目录执行**，Linux / WSL 将 `py -3` 换成 `python3`）：

### 复现首期全阵容 5,000 局（2/4/6/8/10 人多档全组合）

10 席在 2/4/6/8/10 人局共有 `45 + 210 + 210 + 45 + 1 = 511` 种组合，下面命令会先完整覆盖所有组合多轮，并让每位选手总出场数几乎完全相同：

```powershell
py -3 -m arena.tournament --game dungeon --entrants all+practice --players 2,4,6,8,10 --games 5000 --workers 4
```

### 加入自己的程序，只跑包含自己的全组合

```powershell
# 与 9 位正式选手 + Strong 基准混排 4 人局，只跑包含自己程序的全部 C(10,3)=120 种组合（想要 1,200 局就改成 --rounds 10 或 --games 1200）
py -3 -m arena.tournament --game dungeon --entrants all+practice --bot "解压目录/workspace/submission" --players 4 --focus --rounds 1 --workers 4

# 跨 2/4/6/8/10 人局，专门跑 2,000 局测自己程序的综合强度
py -3 -m arena.tournament --game dungeon --entrants all+practice --bot "解压目录/workspace/submission" --players 2,4,6,8,10 --focus --games 2000 --workers 4
```

### 实用参数与断点续跑

- `--dry-run`：先看各人数档位的组合数与每位选手计划场数，不实际开跑。
- `--workers N`：多进程并行局数（机器人小队使用 Python 进程池，建议设为 CPU 物理核心数的一半到 8，避免负载过高导致超时判负）。
- `--replays 10`：默认 `0`（不写几千份 HTML/JSON 回放，省磁盘）；需要抽查录像时指定前 N 局，保存在 `replays/`。
- `--resume output/tournament-dungeon-xxx`：中断后直接续跑未完成局。
- 完成后在输出目录生成 **`leaderboard.md`**、**`summary.json`** 与 **`ledger.jsonl`**。

---

## 4. 网页控制台 & 单阵容快速试打

启动控制台后打开 <http://127.0.0.1:8786/?game=dungeon>：

- 勾选「加入自己的程序」，填入 `解压目录/workspace/submission` 的绝对路径（或直接点「用自己的程序和陪练打」用内置示例 `workspace/my-bot` 试跑）。
- 每局输出可离线打开的 HTML 回放，支持逐回合回看、跟随队长和查看战报。

固定阵容命令行对战（仓库根目录执行，只需 Python 3.10+ 标准库）：

```powershell
# 自己的程序 vs Strong 基准
py -3 -m arena.public_match --game dungeon --bot "解压目录/workspace/submission" --opponents baseline --games 2 --seed 42

# 首期十席全员同场 10 人混战
py -3 -m arena.public_match --game dungeon --opponents astra sol argon baseline opus kimi deepseek qwen glm minimax --games 2 --seed 11

# 打包不含正式选手源码的独立本地练习包
py -3 -m arena.package --game dungeon --out output/dungeon-player-package.zip
```

> 本地每队一个独立 Python 进程，没有 Docker 隔离，请只运行你信任的代码。

---

## 5. 内置基准、正式选手 ID 与校验信息

### 组织方基准（1 位）

| ID | 名称 | 说明 |
| --- | --- | --- |
| `baseline` | 组织方基准 · Strong | 首期官方基准小队 |

### 首期正式赛选手（9 位）

| ID | 名称 | 版本 | ID | 名称 | 版本 |
| --- | --- | --- | --- | --- | --- |
| `astra` | GPT-6 Astra | v21 | `deepseek` | DeepSeek Flash | v8 |
| `sol` | GPT-6.1 Sol | v15 | `qwen` | Qwen3.8-Max | v12 |
| `argon` | Gemini 4 Argon | v6 | `glm` | GLM-5.3 | v20 |
| `opus` | Claude Opus 5.5 | v7 | `minimax` | MiniMax-M3.1-Flash | v19 |
| `kimi` | Kimi K3.1 Pro | v18 | | | |

### 原始测评包 SHA-256 校验

- 原始工作区：`35298dfe6dc2253e519675faa80de3d1b84b440d9e204b718679f9115e59df73`
- 原始提示词：`bc45ec294ab159e11241154ee72f80e7d12610063556b3607f8260a5c98201fe`
