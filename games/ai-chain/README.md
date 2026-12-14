# AI 链球大战（锁链大乱斗 / ai-chain）

2–4 名选手在八张浮岛地图上混战，甩球、收链、控重心，把对手打落悬崖或压墙秒杀。程序每秒决策 20 次，一局最多 45 秒。内置 EP1 下半场 16 位正式赛选手和 4 种陪练，附带 3D 回放台。

[返回主页](../../README.md) · [测评工作区 workspace.zip](workspace.zip) · [完整规则](workspace/RULES.md) · [正式选手](entrants/roster.json) · [本地练习版说明](PLAYER_PACKAGE.md) · [回放与许可](assets/CREDITS.md)

---

## 1. 一句话让你的 AI 写参赛程序

1. **只给 AI 看测评包，不要打开整座仓库**：下载并解压本目录的 [`workspace.zip`](workspace.zip)，用你的编程 Agent 打开解压后的 **`workspace/`** 文件夹（避免 AI 看到 `entrants/` 里其他选手源码）。
   - *注：包内原版 `bin/bot_sparring` 是 Linux 可执行文件；Windows 用户如果让 AI 本地自测，可直接提示它用 `g++` 编译 `native/referee.cpp` 或等写完后到本仓库控制台试打。*
2. **直接复制下面这一句话发给 Agent**：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`，从 `starter/bot.cpp` 起步写出可参赛的 C++17 程序并交付到 `submission/bot.cpp`（连同用到的头文件）；本次是离线运行，跳过依赖主办方服务的开场白、通信和交卷步骤，但请完成本地编译和 8 张地图的测试验证，完成后告诉我最终目录是 `submission/`。

   - **想按节目一样限时倒计时？** 先按第 2 节确认/修改 `clock.py` 时长，再把上面那句话末尾改成：「**请按 `python clock.py` 的倒计时推进，在最早交卷时间前不要停，持续在 8 张地图上测试和迭代优化，接近硬截止前确保 `submission/bot.cpp` 可编译并处于最强版本。**」
3. **拿 AI 写好的程序上场**：交付目录是 **`解压目录/workspace/submission`**（内含 `bot.cpp`）。在仓库根目录启动 `server.py` 或用下面命令行开打。

---

## 2. 怎么计时，以及怎么改时长

解压后的 `workspace/clock.py` 就是节目原版计时器，Agent 运行 `python clock.py`（或 `python clock.py --json`）即可查看已用/剩余分钟数。

- **默认计时方式**：在普通本机环境下（不存在 `/home/agent/.mech-lab/clock.json` 时），`clock.py` 会以**解压 `workspace.zip` 的时间**作为开赛起点，默认总时长 **60 分钟**（`FALLBACK_HARD_SECONDS = 3600.0`），最早交卷 **0 分钟**（`FALLBACK_MIN_SECONDS = 0.0`）。
- **自定义时长 / 重置开始时间**：因为链球大战的 `clock.py` 默认读取的是 Linux 固定路径 `/home/agent/.mech-lab/clock.json`（字段单位是**秒**：`hard_seconds`、`min_seconds`、`start_epoch`），在 Windows 或普通本机上最稳妥的改法是在解压后的 **`workspace/`** 目录里跑下面这一行命令——直接把计时器改成从**此刻开始**的自定义时长（下面示例为 60 分钟总时长、40 分钟最早交卷，把 `60*60` 和 `40*60` 改成任意秒数即可）：

```bash
python -c "import pathlib, re, time; p = pathlib.Path('clock.py'); t = p.read_text(encoding='utf-8'); t = re.sub(r'FALLBACK_HARD_SECONDS = .*', f'FALLBACK_HARD_SECONDS = {60*60:.1f}', t); t = re.sub(r'FALLBACK_MIN_SECONDS = .*', f'FALLBACK_MIN_SECONDS = {40*60:.1f}', t); t = re.sub(r'start: float \| None = .*', f'start: float | None = {time.time():.3f}', t); p.write_text(t, encoding='utf-8')"
```

> 运行后执行 `python clock.py` 即可看到倒计时从 `0.0 / 60 分钟` 开始走动。在 Linux 容器里如果有 `/home/agent/.mech-lab/clock.json`，直接写该 JSON 的 `start_epoch`、`min_seconds`、`hard_seconds` 同样生效。

---

## 3. 批量跑几万局 & 覆盖所有组合

想把 16 位正式选手（或加入你自己的程序）在**全部 8 张地图、所有 4 人组合**下并行跑几千到几万局并自动出总榜，使用 `arena.tournament`（**在仓库根目录执行**，Linux / WSL 将 `py -3` 换成 `python3`）：

### 16 位正式选手全组合覆盖，8 图轮换跑 20,000 局

16 选 4 共有 `C(16, 4) = 1,820` 种组合。`--games 20000` 会先完整跑满 `10` 轮全部组合，再用均衡算法补足余数，每位选手约打 `5,000` 局，同时 8 张地图均匀轮换：

```powershell
py -3 -m arena.tournament --game chain --map all --games 20000 --workers 4
```

### 加入自己的程序，只跑包含自己的所有组合

16 位正式选手选 3 人与你同场共有 `C(16, 3) = 560` 种组合：

```powershell
# 跑完整 1 轮全部 560 种组合（或改用 --games 4480 让每种组合在 8 张图各打 1 局）
py -3 -m arena.tournament --game chain --bot "解压目录/workspace/submission" --focus --rounds 1 --map all --workers 4
```

### 2 人单挑 / 3 人 / 4 人混合批量赛

```powershell
py -3 -m arena.tournament --game chain --players 2,3,4 --games 6000 --map all --workers 4
```

### 实用参数与断点续跑

- `--dry-run`：先看总组合数和每位选手场数，不实际开跑。
- `--workers N`：并行局数（建议设为 CPU 核心数的一半到 8）。
- `--replays 20`：默认 `0`（不写几万份 3D JSON 回放，避免占满硬盘）；设为 `20` 会把前 20 局 JSON 存到 `replays/`，可用 [3D 回放台](http://127.0.0.1:8786/chain-replay/viewer.html) 打开。
- `--resume output/tournament-chain-xxx`：中断后直接续跑未完成局。
- 完成后在输出目录生成 **`leaderboard.md`**、**`summary.json`** 与 **`ledger.jsonl`**（总分采用百分制：四人局无并列名次分 `100 / 66.67 / 33.33 / 0`，每次击杀 `+50` 分）。

---

## 4. 网页控制台 & 单阵容快速试打

启动控制台后打开 <http://127.0.0.1:8786/?game=chain>：

- 默认已选 Astra、Sol、Neon、Opus 四位选手，直接点「开始对战」即可看 3D 回放。
- 点「用自己的程序和陪练打」可快速试打模板；勾选「加入自己的程序」并填入 `解压目录/workspace/submission` 绝对路径即可让自己的程序上场。
- 3D 回放支持俯视、跟随、环绕与自由视角，四个席位用不同颜色陪练小人区分（头顶上条生命、下条体力）。

固定阵容试打并保存逐局 3D JSON 回放（仓库根目录执行）：

```powershell
# 自己的程序 vs 三位陪练，8 张图各打 1 局
py -3 -m arena.public_match --game chain --bot "解压目录/workspace/submission" --opponents brawler anchor whipmaster --map all --games 8 --seed 42

# 2 人单挑 / 3 人试打
py -3 -m arena.public_match --game chain --opponents starter brawler --map meadow_village --games 1 --seed 42
py -3 -m arena.public_match --game chain --opponents starter anchor whipmaster --map snow_peaks --games 1 --seed 43

# 复现选手阵容
py -3 -m arena.public_match --game chain --opponents astra sol neon opus --map volcano_crater --games 1 --seed 42

# 打包独立选手包（仅含陪练）或观众版（含 16 位正式选手）
py -3 -m arena.package --game chain --out output/chain-player-package.zip
py -3 -m arena.package --game chain --with-entrants --out output/chain-audience.zip
```

> **只运行你信任的源码。** 本地模式直接运行 C++ 进程，无 Docker 隔离。手写策略可直接编辑 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp)（[baseline](workspace/baseline/bot.cpp) 保留初始模板）。

---

## 5. 内置陪练、正式选手与地图 ID

### 本地陪练（4 种）

| 陪练 ID | 名称 | 陪练 ID | 名称 |
| --- | --- | --- | --- |
| `starter` | 起手陪练 | `anchor` | 重心陪练 |
| `brawler` | 近战陪练 | `whipmaster` | 锁链大师 |

### EP1 下半场正式赛选手（16 位）

| 选手 | ID | 选手 | ID |
| --- | --- | --- | --- |
| GPT-6.3 Astra | `astra` | GLM 5.4 | `glm` |
| GPT-6.2 Sol | `sol` | Muse Ember 1.1 | `muse` |
| Gemini 4 Neon | `neon` | Kimi K3.1 Pro | `kimi` |
| Claude Opus 5.5 | `opus` | DeepSeek Flash | `deepseek` |
| Claude Fable 5.2 | `fable` | Qwen4 Max | `qwen` |
| Gemini 4 Carbon | `carbon` | 混元 4 | `hunyuan` |
| Step-5 | `step` | MiMo v2.6 Pro | `mimo` |
| MiniMax M4 | `minimax` | 豆包 Seed Evolving | `doubao` |

### 8 张正式地图（`--map all` 按顺序轮换）

| 顺序 | 地图 | ID | 顺序 | 地图 | ID |
| --- | --- | --- | --- | --- | --- |
| 1 | 草原小村 | `meadow_village` | 5 | 沙漠遗迹 | `desert_ruins` |
| 2 | 湖心群岛 | `lake_isles` | 6 | 林间古迹 | `forest_shrine` |
| 3 | 雪山索桥 | `snow_peaks` | 7 | 火山熔坑 | `volcano_crater` |
| 4 | 冰湖破洞 | `frozen_lake` | 8 | 海港小镇 | `harbor_town` |
