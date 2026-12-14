# 推车护送（ai-escort）

4v4v4 三队共 12 人迷雾地图滑步弓对战。在战争迷雾中用滑步蓄力弓、燃烧瓶和队长无人机争夺电池与公共充电桩，护送推车冲线。内置 EP1 正式赛 3 支战队共 12 位选手的交卷与 5 档内置陪练，12 个席位可自由混搭，附带纯程序化建模的 3D 回放台。

[返回主页](../../README.md) · [测评工作区 workspace.zip](workspace.zip) · [规则说明](workspace/RULES.md) · [选手名单](entrants/roster.json) · [本地练习版说明](PLAYER_PACKAGE.md) · [开源与说明](assets/CREDITS.md)

---

## 1. 一句话让你的 AI 写参赛程序

推车护送支持**单人写 1 席**和**4 个模型真正组队联调（带邮件、会议室、共享池与合练）**两种测法：

### 测法 A：4 个模型组队联调（还原节目，推荐）

仓库自带本地四人组队协作枢纽 **`arena.team_hub`**，内置队内邮件（`team_mail.py`）、讨论室（`team_meeting.py`）、版本共享池与黑盒合练（`team_practice.py`）、统一倒计时（`clock.py`）和实时网页围观页，**无需手动配任何环境变量**：

1. **在仓库根目录一条命令准备 4 个隔离工作区并启动组队枢纽**（可自由改 `--hard-minutes` 总时长与 `--earliest-minutes` 最早交卷时间）：

```powershell
py -3 -m arena.team_hub --game escort --prepare output/escort-team --hard-minutes 80 --earliest-minutes 60 --names "队长,二号,三号,四号"
```

   - 启动后打开 **<http://127.0.0.1:8790/>** 即可实时围观 4 个 Agent 发邮件、开会、上传共享版本与跑合练。
   - 该命令会在 `output/escort-team/` 下自动生成 4 个互不干扰的目录：`slot-0/`（队长，控无人机）和 `slot-1/`、`slot-2/`、`slot-3/`（队员），每个目录已自动放好对应席位的 `PROMPT.md` 并接通本地枢纽。

2. **分别开 4 个编程 Agent 窗口**（Claude Code / Codex / Cursor / Antigravity 等，可用 4 个不同模型），各自只打开对应的 `slot-0/`、`slot-1/`、`slot-2/`、`slot-3/` 文件夹，直接复制下面同一句话发给每个 Agent（启动终端也会逐席打印）：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`；本地队伍枢纽与倒计时已直接连通，请先用 `python opening_statement.py` 说开场白，用 `python team_mail.py` / `team_meeting.py` 与队友沟通战术，修改当前目录 `bot.cpp` 并用 `python team_practice.py share` / `squad` 与队友合练，按 `python clock.py` 倒计时迭代优化，到最早交卷时间后用 `python team_submit.py` 登记最终版本。

3. **写完后把这 4 个模型组成一支完整战队拉去打正式赛**：

```powershell
# 让你的 4 人战队加入 EP1 原班三队（GPT / Gemini / Claude），全组合 × 6 图 × 6 出生位循环赛
py -3 -m arena.tournament --game escort --bracket ep1 --team "我的四人队=output/escort-team/slot-0,output/escort-team/slot-1,output/escort-team/slot-2,output/escort-team/slot-3" --focus --rounds 1 --workers 4
```

### 测法 B：单人离线写 1 席（最简，不开组队服务）

1. **只给 AI 看测评包，不要打开整座仓库**：下载并解压本目录的 [`workspace.zip`](workspace.zip)，用你的编程 Agent 打开解压后的 **`workspace/`** 文件夹（避免 AI 看到 `entrants/` 里其他选手源码）。
   - *默认 `PROMPT.md` 是队长席（1 号位，控无人机）；如果想让 AI 写队员席，把下面那句话里的 `PROMPT.md` 换成 `prompts/team-1-slot-1.md`（2–4 号位为 `slot-1` 到 `slot-3`）。*
2. **直接复制下面这一句话发给 Agent**：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`，按原题修改工作区根目录的 `bot.cpp` 写出可参赛的 C++17 程序（只需负责你自己的席位）；本次是离线运行，跳过依赖主办方服务的开场白、队伍邮箱、线上会议与线上交卷步骤，但请使用 `bench.cpp` 编译并完成本地多图压测迭代，完成后告诉我最终目录是当前工作区根目录。

   - **想按节目一样限时倒计时？** 先按第 2 节初始化本地 `clock.py`，再把上面那句话末尾改成：「**请按 `python clock.py` 的倒计时推进，在最早交卷时间前不要停，持续用 `bench.cpp` 做多图压测并迭代优化，接近硬截止前确保根目录 `bot.cpp` 可编译并处于最强版本。**」
3. **拿 AI 写好的程序上场**：交付目录是 **`解压目录/workspace`**（注意推车护送的 `bot.cpp` 在 `workspace/` 根目录，不在 `submission/`）。在仓库根目录启动 `server.py` 或用下面命令行开打。

---

## 2. 怎么计时，以及怎么改时长

- **注意（原件差异）**：`workspace.zip` 保留了节目原版 `workspace/clock.py`，它直接读取 Linux 容器路径 `/home/agent/.mech-lab/clock.json` 且没有本地兜底；在 Windows 或普通本机直接运行 `python clock.py` 会报找不到文件。
- **本机一键启用计时 & 自定义时长**（推荐，跨平台通用）：解压后在 **`workspace/`** 目录运行下面这行命令，就会把 `clock.py` 替换为从**此刻开始**的本地倒计时（下面示例为节目原版 **80 分钟**硬截止、**60 分钟**最早交卷；想改成 30 分钟/20 分钟就把 `80` 和 `60` 改掉即可）：

```bash
python -c "import pathlib, time; hard, earliest = 80, 60; pathlib.Path('clock.py').write_text('\n'.join(['import json, time', f'START, HARD, EARLIEST = {time.time():.3f}, {hard*60.0}, {earliest*60.0}', 'el = max(0.0, time.time() - START); rem = max(0.0, HARD - el)', f'out = dict(elapsed_minutes=round(el/60,2), remaining_minutes=round(rem/60,2), hard_minutes={hard}, earliest_minutes={earliest}, earliest_reached=el>=EARLIEST, hard_stop_reached=el>=HARD)', 'print(json.dumps(out, ensure_ascii=False))']) + '\n', encoding='utf-8')"
```

> 运行后执行 `python clock.py` 或 `python clock.py --json` 都会输出包含已用/剩余分钟数的 JSON，从 `0.0 / 80` 分钟开始走动。重新运行一次即可重置起点或修改分钟数。若你在 Linux 容器中运行且存在 `/home/agent/.mech-lab/clock.json`，直接在该 JSON 里写 `start_epoch` 与 `hard_seconds` 也可驱动原版 `clock.py`。

---

## 3. 批量跑几万局 & 覆盖所有组合

推车护送每局是 3 队 12 人，共有 6 张正式图 × 6 种出生位排列 = **36 个图位组合**。使用 `arena.tournament` 可自动覆盖所有 3 队组合、全部地图与出生位排列，并多核并行跑出总榜（**在仓库根目录执行**，Linux / WSL 将 `py -3` 换成 `python3`）：

### EP1 原班三队全图全出生位批量跑 3,600 局（或 10,000 局）

```powershell
# 36 个图位组合完整跑 100 轮 = 3,600 局（想跑 10,000 局直接写 --games 10000）
py -3 -m arena.tournament --game escort --bracket ep1 --map all --games 3600 --workers 4
```

### 加入你自己的程序（四排或带陪练），与 EP1 三队全组合循环赛

4 支队伍选 3 队同场共 `C(4, 3) = 4` 种三队组合 × 36 个图位 = `144` 局为一完整轮：

```powershell
# 自己的程序 4 席四排加入，与 GPT/Gemini/Claude 三队全组合跑 1 完整轮（144 局）
py -3 -m arena.tournament --game escort --bot "解压目录/workspace" --rounds 1 --workers 4

# 自己的程序当 1 号位队长 + 3 名 2 档陪练，只跑包含自己的组合（3×36=108 局，或 --games 1080）
py -3 -m arena.tournament --game escort --bot "解压目录/workspace" --teammates tier2_mid --focus --rounds 1 --workers 4
```

### 自定义多支混编战队同场循环

```powershell
py -3 -m arena.tournament --game escort --bracket ep1 --team "我的混编=解压目录/workspace,sol,carbon,opus" --team "大师队=tier4_master" --games 1000 --workers 4
```

### 实用参数与断点续跑

- `--bracket`：内置战队池，默认 `ep1`（EP1 三队），可选 `practice`（T2/T3/T4 三队）、`ep1+practice`（6 支战队，共 `C(6,3)=20` 种三队组合）或 `none`（仅用 `--team`/`--bot`）。
- `--dry-run`：先看三队组合数、图位数与每队场数，不实际开打。
- `--replays 10`：默认 `0`（不记录也不写逐局大回放，裁判跳过录制提速明显且不占磁盘）；需要抽查 3D 录像时设为前 N 局。
- `--resume output/tournament-escort-xxx`：中断后无缝续跑。
- 完成后输出 **`leaderboard.md`**（含场均分、胜率、场均推车进度、场均击杀）、**`summary.json`** 与 **`ledger.jsonl`**。

---

## 4. 网页控制台、单阵容试打与 `bench.cpp` 高速压测

启动控制台后打开 <http://127.0.0.1:8786/?game=escort>：

- 先选地图（单图或「6 张正式图轮换」）和快捷阵容，再把任意席位改为「我的程序」，填入 `解压目录/workspace` 绝对路径。
- 回放保存为 JSON，可在本地控制台的 3D 回放台直接播放。

固定阵容命令行对战（仓库根目录执行）：

```powershell
# 自己的程序打 1 号位队长 + 3 名二档陪练，对阵 3 档与 4 档队
py -3 -m arena.public_match --game escort --bot "解压目录/workspace" --team0 self,tier2_mid,tier2_mid,tier2_mid --team1 tier3_strong --team2 tier4_master --map vortex --games 2 --seed 42

# 4 席全用自己的程序，6 图轮换对阵双大师队
py -3 -m arena.public_match --game escort --bot "解压目录/workspace" --team0 self,self,self,self --team1 tier4_master --team2 tier4_master --map all --games 6 --seed 1

# EP1 原班三队（6 图轮换）
py -3 -m arena.public_match --game escort --team0 astra,sol,stepfun,glm --team1 neon,carbon,kimi,deepseek --team2 fable,opus,qwen,minimax --map all --games 2 --seed 1

# 打包不含正式选手源码的独立本地练习包
py -3 -m arena.package --game escort --out output/escort-player-package.zip
```

使用与正式赛同款的 `bench.cpp` 做高速单机压测（在 `games/ai-escort/` 执行，Linux / WSL 去掉 `-static` 与 `.exe`）：

```powershell
cd games/ai-escort
g++ -O2 -std=c++17 -fno-fast-math -ffp-contract=off -static -I. -Iworkspace/my-bot workspace/bench.cpp -o ../../output/escort-bench.exe
..\..\output\escort-bench.exe --slot 0 --teammates tier2_mid --suite --vs tier2_mid,tier3_strong --seed 42
```

> 本地直接编译运行，无 Docker 隔离，请只运行你信任的代码。手写策略见 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp) 与 [workspace/RULES.md](workspace/RULES.md)。

---

## 5. 内置陪练、选手与地图 ID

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

### 6 张正式地图（`--map all` 按顺序轮换）

| ID | 地图名 | ID | 地图名 |
| --- | --- | --- | --- |
| `vortex` | 星旋回廊 | `prism` | 棱镜温室 |
| `orbit` | 星环枢纽 | `clover` | 三叶迷园 |
| `hive` | 蜂巢花园 | `bastion` | 星芒堡垒 |
