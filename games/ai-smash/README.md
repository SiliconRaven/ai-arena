# 全明星大乱斗（ai-smash）

每局固定 4 人平台混战。跳上平台，用攻击、防御、抓投和钩索把对手击飞出界。使用 EP2 R2 冻结的 `sm-1.3` 规则，内置 11 位正式赛选手和 3 种本地陪练。

HTML 回放内嵌画面和音效，可离线播放。点击播放后能听到命中、格挡、击飞和出局的声音，用底栏「音效开／关」切换。想给旧对局配上音效，可把旧版 HTML、JSON 或 JSON.gz 拖进新版回放窗口。

[返回主页](../../README.md) · [测评工作区 workspace.zip](workspace.zip) · [规则说明](workspace/RULES.md) · [选手名单](entrants/roster.json) · [本地练习版说明](PLAYER_PACKAGE.md) · [美术与许可](assets/CREDITS.md)

---

## 1. 一句话让你的 AI 写参赛程序

1. **只给 AI 看测评包，不要打开整座仓库**：下载并解压本目录的 [`workspace.zip`](workspace.zip)，用你的编程 Agent 打开解压后的 **`workspace/`** 文件夹（避免 AI 看到 `entrants/` 里其他选手的源码）。
2. **直接复制下面这一句话发给 Agent**：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`，从 `baseline/` 复制到 `submission/` 写出可参赛的 C++17 程序（保留 `bot.cpp` 和 `include/` 头文件）；本次是离线运行，跳过依赖主办方服务的开场白、线上练习和线上交卷步骤，但保留本地编译测试与自对局迭代，完成后告诉我最终提交目录是 `submission/`。

   - **想按节目一样限时倒计时？** 先按第 2 节启动/修改计时，再把上面那句话末尾改成：「**本轮限时 60 分钟，忽略 `PROMPT.md` 原文里的 15 分钟验证轮时长，请严格按 `python clock.py` 的倒计时推进，最早交卷时间前不要停，持续测试优化，截止前把最强且通过本地验证的版本放入 `submission/`。**」
3. **拿 AI 写好的程序上场**：交付目录是 **`解压目录/workspace/submission`**（内含 `bot.cpp`）。在仓库根目录启动 `server.py` 或用下面的命令行开打。

> 注：`workspace.zip` 中的 `PROMPT.md` 为设备验证轮原文（写着 15 分钟），规则包为 `sm-1.1` 通用起始包，公开版裁判运行 `sm-1.3`（接口与基准一致）。

---

## 2. 怎么计时，以及怎么改时长

解压后的 `workspace/clock.py` 就是原版计时器，Agent 随时运行 `python clock.py`（或 `python clock.py --json`）即可查看已用和剩余时间。

- **默认计时方式**：未配置时，`clock.py` 以**解压 `workspace.zip` 的时间**为起点，默认硬截止 **60 分钟**（`HARD_MINUTES = 60`），最早交卷 **50 分钟**（`EARLIEST_MINUTES = 50`）。
- **自定义时长 / 重新开始计时**（推荐，跨平台通用）：运行下面一行命令写入 `~/.smash-lab/clock.json`，即可把**当前时刻**设为起点并自由设定总时长与最早交卷时间（下面示例为 60 分钟总时长、50 分钟最早交卷；想跑 15 分钟验证轮就改为 `0` 和 `15`）：

```bash
python -c "import json, time, pathlib; p = pathlib.Path.home()/'.smash-lab'/'clock.json'; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(json.dumps({'start_epoch': time.time(), 'earliest_minutes': 50, 'hard_minutes': 60}))"
```

> 运行后在 `workspace/` 中执行 `python clock.py` 即可确认新倒计时生效。删除 `~/.smash-lab/clock.json` 即恢复默认。

---

## 3. 批量跑几万局 & 覆盖所有组合

想把 11 位正式选手（加上你的程序共 12 人）按**全部 4 人组合**并行跑几千到几万局并自动出总榜，使用 `arena.tournament`（**在仓库根目录执行**，Linux / WSL 将 `py -3` 换成 `python3`）：

### 11 位正式选手覆盖全部组合，并行跑 10,000 局

11 选 4 共有 `C(11, 4) = 330` 种四人组合。`--games 10000` 会先跑满 `30` 轮全部组合，再用均衡算法补足余数，让每位选手场数几乎一致：

```powershell
py -3 -m arena.tournament --game smash --games 10000 --workers 4
```

### 加入自己的程序，只跑包含自己的全部 165 种组合

11 位正式选手选 3 人与你同场共有 `C(11, 3) = 165` 种组合：

```powershell
# 跑完整 1 轮全部 165 种组合（想跑 3,300 局就改成 --rounds 20 或 --games 3300）
py -3 -m arena.tournament --game smash --bot "解压目录/workspace/submission" --focus --rounds 1 --workers 4
```

### 多个自定义程序与内置选手一起全组合混战

```powershell
py -3 -m arena.tournament --game smash --bot "模型A=path/to/botA" --bot "模型B=path/to/botB" --games 5000 --workers 4
```

### 实用参数与断点续跑

- `--dry-run`：只打印总组合数和每位选手计划场数，不实际开打。
- `--workers N`：并行局数（建议设为 CPU 核心数的一半左右；Windows 下裁判会对每席施加 CPU/内存限制，并发过高容易造成超时）。
- `--replays 20`：默认 `0`（不写几万份 HTML 回放，避免占满硬盘）；需要抽查录像时指定保存前 N 局到 `replays/`。
- `--resume output/tournament-smash-xxx`：中断后直接续跑未完成局。
- 完成后自动输出 **`leaderboard.md`**、**`summary.json`** 与 **`ledger.jsonl`**。

---

## 4. 网页控制台 & 单阵容快速试打

启动控制台后打开 <http://127.0.0.1:8786/?game=smash>：

- 默认已选 4 位内置选手；勾选「加入自己的程序」填入 `解压目录/workspace/submission` 绝对路径，并在「你的小人」里挑选回放形象。
- 点「用自己的程序和陪练打」会快速切到 `workspace/my-bot` 对战三位陪练。

固定 4 人阵容快速试打并保留离线 HTML 回放（仓库根目录执行）：

```powershell
# 自己的程序 vs 3 种陪练
py -3 -m arena.public_match --game smash --bot "解压目录/workspace/submission" --opponents striker warden roamer --games 2 --seed 1

# 自己的程序 vs 3 位正式赛选手（每局固定 4 人）
py -3 -m arena.public_match --game smash --bot "解压目录/workspace/submission" --opponents argon-r2 astra-r2 opus-r2 --games 2 --seed 1

# 四位正式赛选手对打
py -3 -m arena.public_match --game smash --opponents argon-r2 astra-r2 claude-fable-r2 doubao-r2 --games 2 --seed 1

# 打包不含正式选手源码的独立本地练习包
py -3 -m arena.package --game smash --out output/smash-player-package.zip
```

> 编译参数：`-std=c++17 -O2 -fno-fast-math -ffp-contract=off`，仅运行你信任的源码。手写策略见 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp) 与 [workspace/RULES.md](workspace/RULES.md)。

---

## 5. 内置陪练、正式选手 ID 与目录说明

### 本地陪练（3 种）

| ID | 名称 | 特点 |
| --- | --- | --- |
| `striker` | 突击手 Striker | 近身抓投 |
| `warden` | 守卫 Warden | 守中路防御反打 |
| `roamer` | 游击手 Roamer | 拉开距离打光波 |

### EP2 R2 正式赛选手（11 位）

| ID | 名称 | 模型 | ID | 名称 | 模型 |
| --- | --- | --- | --- | --- | --- |
| `argon-r2` | Gemini 4 Argon | `gemini-4-argon-high` | `grok-r2` | Grok 4.7 | `grok-4.7` |
| `astra-r2` | GPT-6 Astra | `gpt-6-astra` | `hy4-r2` | 混元 HY4 | `hy4` |
| `claude-fable-r2` | Claude Fable 5.2 | `claude-fable-5-2` | `kimi-r2` | Kimi K3.1 Pro | `k3.1-pro` |
| `doubao-r2` | 豆包 Seed Evolving | `doubao-seed-evolving` | `opus-r2` | Claude Opus 5.5 | `claude-opus-5-5` |
| `dsf-r2` | DeepSeek Flash | `deepseek-flash` | `sol-r2` | GPT-6.1 Sol | `gpt-6.1-sol` |
| `glm-r2` | GLM 5.3 | `glm-5.3` | | | |

### 目录说明

- `workspace.zip`：发给 AI 的原版开题工作区（含 `PROMPT.md`、`RULES.md`、`clock.py`、`baseline/` 与本地裁判）
- `workspace/my-bot/` & `workspace/baseline/`：本地模板与默认程序目录
- `workspace/practice/`：三种本地陪练
- `entrants/`：11 位 EP2 R2 正式赛选手源码与 `roster.json`
- `native/`、`replay/`、`assets/` 分别存放 C++ 裁判、离线 HTML 回放模板及音效、角色和场景美术素材。
