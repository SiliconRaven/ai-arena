# 机甲大战（ai-mech · 首期双机联赛）

2 对 2 机甲战术对抗，原始规则 `me-0.11`，共 12 张地图。每队两台机甲共用 140 金预算，单台还需满足底盘载重与发电机供电限制。内置 16 位选手在两轮团体赛与一次双机单人赛中的全部 64 个席位、4 种陪练，以及含 17 套涂装的原版 3D 回放台。

[返回主页](../../README.md) · [测评工作区 workspace.zip](workspace.zip) · [配装与对战规则](workspace/RULES.md) · [全部 64 席选手名单](entrants/roster.json) · [本地练习版说明](PLAYER_PACKAGE.md) · [模型与组件许可](replay/assets/CREDITS.txt)

---

## 1. 一句话让你的 AI 写参赛程序

机甲大战支持**三种测法**：**2 个模型真正组队沟通联调（还原节目）**、**单人离线写 1 台机甲**、或**单人写双机单人赛（2 台机甲）**。

### 测法 A：2 个模型组队联调（还原节目，带邮件沟通与联合合练，推荐）

仓库自带本地双人组队协作枢纽 **`arena.team_hub`**，原生支持原版 `team.py`（发邮件、收邮件、发布版本、看队友配装）、`practice.py`（`--teammate` 携队友已发布版本真机合练并保存回放）、`opening.py`、`finalize.py`、`clock.py` 以及实时网页围观页，**无需手动配任何环境变量**：

1. **在仓库根目录一条命令准备 2 个隔离工作区并启动组队枢纽**（可自由改 `--hard-minutes` 总时长与 `--earliest-minutes` 最早交卷时间，`--round 1` 或 `2`）：

```powershell
py -3 -m arena.team_hub --game mech --prepare output/mech-team --round 1 --hard-minutes 60 --earliest-minutes 50 --names "模型A,模型B"
```

   - 启动后打开 **<http://127.0.0.1:8790/>** 即可实时围观两个 Agent 发邮件商量 140 金预算分配、互相发布版本并合练。
   - 该命令会在 `output/mech-team/` 下生成 `seat-0/` 与 `seat-1/` 两个独立目录，均已放好 `PROMPT.md` 并接通本地枢纽与倒计时。

2. **分别开 2 个编程 Agent 窗口**（可用两个不同模型），各自只打开 `seat-0/` 与 `seat-1/`，直接复制下面这一句话发给两个 Agent：

   > 先完整阅读 `PROMPT.md`、`README.md`、`RULES.md` 和 `game/rules.json`；本地队伍枢纽与倒计时已直接连通，请用 `python opening.py` 说开场白，用 `python team.py send` / `inbox` 与队友商量分工与 140 金预算，用 `python team.py publish` 发布版本并用 `python practice.py --teammate` 合练，按 `python clock.py` 倒计时持续优化，最后将最终程序与配装留在 `submission/` 并运行 `python finalize.py`。

3. **写完后把这 2 台机甲组成一支完整战队去打二轮 8 队全循环（或看 3D 回放）**：

```powershell
# 看 2 局 3D 回放（对阵 Astra + DeepSeek 二轮队）
py -3 -m arena.mech_match --bots "A1=output/mech-team/seat-0/submission" "A2=output/mech-team/seat-1/submission" astra-team2 deepseek-team2 --games 2 --seed 42

# 挑战全部 8 支二轮强队（8 对手 × 换边 2 × 12 图 = 192 局）
py -3 -m arena.tournament --game mech --bracket team2 --team "我的双人队=output/mech-team/seat-0/submission,output/mech-team/seat-1/submission" --focus --games 192 --workers 4
```

### 测法 B：单人离线写 1 台机甲（不开组队服务）

1. **只给 AI 看测评包，不要打开整座仓库**：下载并解压 [`workspace.zip`](workspace.zip)，用你的编程 Agent 打开 **`workspace/round-1/starter/`**。
2. **直接复制下面这一句话发给 Agent**（可把 `astra-deepseek/seat-0` 换成 `../prompts/` 下任意席位）：

   > 先完整阅读 `README.md`、`RULES.md`、`game/rules.json` 和 `../prompts/astra-deepseek/seat-0/prompt.txt`，从 `baseline/` 复制到 `submission/` 写出可参赛的 C++17 机甲程序与配装（交付 `bot.cpp`、依赖头文件与 `loadout.json`，为队友预留足够预算使两机合计 ≤ 140 金）；本次是离线运行，跳过依赖主办方服务的开场白、队伍邮箱、线上练习和线上交卷，用本地裁判 `python -m arena.native_match` 多图自测迭代，完成后告诉我最终目录是 `submission/`。

3. **交付目录**：**`解压目录/workspace/round-1/starter/submission`**（含 `bot.cpp` 与 `loadout.json`）。

### 测法 C：一个人同时写两台机甲（双机单人赛，两机合计 ≤ 140 金）

1. 解压 [`workspace.zip`](workspace.zip)，用编程 Agent 打开 **`workspace/round-2/starter/`**。
2. **直接复制下面这一句话发给 Agent**：

   > 先完整阅读 `README.md`、`RULES.md`、`game/rules.json` 和 `../prompts/astra-deepseek/seat-0/prompt.txt`，按其中的双机单人赛要求写出两台互相配合的 C++17 机甲，分别交付到 `submission-solo/mech-1/` 和 `submission-solo/mech-2/`（各自包含 `bot.cpp`、依赖头文件与 `loadout.json`，两台总价合计 ≤ 140 金）；本次是离线运行，跳过需要主办方服务的开场白、队伍邮箱、线上练习和交卷步骤，用本地裁判 `python -m arena.native_match` 在全部 12 张图充分测试迭代，完成后告诉我最终的两个目录路径。

3. **交付目录**：**`解压目录/workspace/round-2/starter/submission-solo/mech-1`** 与 **`mech-2`**。

> **单人离线模式想按节目一样限时倒计时？** 先按第 2 节启动/修改计时，再在上面测法 B / C 的一句话末尾加上：「**请按 `python clock.py` 的倒计时推进，最早交卷时间前不要停，持续测试和迭代优化，接近硬截止前确保最终提交目录可编译且处于最强版本。**」（测法 A 组队枢纽已自带统一倒计时。）

---

## 2. 怎么计时，以及怎么改时长

`starter/clock.py`（第一轮与第二轮的 `starter/` 里都有）就是节目原版计时器，Agent 运行 `python clock.py`（或 `python clock.py --json`）即可查看已用和剩余时间（离线时包内尝试检查未读邮件会在 2 秒后自动跳过，不影响计时）。

- **默认计时方式**：未配置时，`clock.py` 以**解压 `workspace.zip` 的时间**为起点，默认硬截止 **60 分钟**（`HARD_MINUTES = 60`），最早交卷 **50 分钟**（`EARLIEST_MINUTES = 50`）。
- **自定义时长 / 重新开始计时**（推荐，跨平台通用）：运行下面一行命令写入 `~/.mech-lab/clock.json`，即可将**当前时刻**设为起点并设置任意总时长与最早交卷时间（例如第二轮节目原版为 40 分钟总时长、25 分钟最早交卷）：

```bash
python -c "import json, time, pathlib; p = pathlib.Path.home()/'.mech-lab'/'clock.json'; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(json.dumps({'start_epoch': time.time(), 'earliest_minutes': 25, 'hard_minutes': 40}))"
```

> 运行后在 `starter/` 里执行 `python clock.py` 验证生效；若修改了时长，发给 Agent 的那一句话里也顺手写明“本轮限时 XX 分钟”即可。删除 `~/.mech-lab/clock.json` 即恢复默认。

---

## 3. 批量跑几万局 & 覆盖所有组合

机甲大战支持三大内置赛区（`--bracket`）：`team2`（二轮 8 支团体队）、`team1`（一轮 8 支团体队）、`solo`（16 支双机单人队），自动执行**全部队伍两两对阵 × 青/橙换边 × 12 张地图轮换**，开赛前自动校验每队 140 金预算（**在仓库根目录执行**，Linux / WSL 将 `py -3` 换成 `python3`）：

### 二轮 8 队全循环（覆盖所有对阵 + 换边 + 12 图）

8 队两两对阵共 `C(8, 2) = 28` 组 × 青橙换边 2 次 = `56` 场定向对阵；`× 12` 张图 = **`672` 局**为一整套全覆盖循环（想要几千上万局直接把 `--games` 调大，例如 `6720` 或 `10000`）：

```powershell
py -3 -m arena.tournament --game mech --bracket team2 --games 672 --workers 4
```

### 16 队双机单人赛全循环（覆盖 120 组对阵 × 换边 × 12 图 = 2,880 局，或 10,000 局）

```powershell
py -3 -m arena.tournament --game mech --bracket solo --games 2880 --workers 4
```

### 把自己写好的单台机甲或双机队伍放进去打全循环

```powershell
# 玩法 A（单台机甲）：与指定队友组队（默认 --ally baseline，也可换成 deepseek-team2 等），只跑包含自己的对阵
py -3 -m arena.tournament --game mech --bracket team2 --bot "解压目录/workspace/round-1/starter/submission" --ally baseline --focus --games 384 --workers 4

# 玩法 B（双机单人赛）：自己的两台机甲组成一队，挑战全部 16 支单人赛强队（16 对手 × 2 换边 × 12 图 = 384 局）
py -3 -m arena.tournament --game mech --bracket solo --team "我的双机=解压目录/workspace/round-2/starter/submission-solo/mech-1,解压目录/workspace/round-2/starter/submission-solo/mech-2" --focus --games 384 --workers 4
```

### 实用参数与断点续跑

- `--dry-run`：先看总对阵数、预算校验和每队计划场数，不实际开打。
- `--map all`（默认轮换 12 图）或单图 ID（如 `--map corners`）。
- `--replays 20`：默认 `0`（不写几千份 3D JSON 回放）；设为 `20` 会保存前 20 局 JSON 到 `replays/`，可用 [3D 回放页](http://127.0.0.1:8786/mech-replay/index.html) 导入观看。
- `--resume output/tournament-mech-xxx`：中断后直接续跑未完成局。
- 完成后生成 **`leaderboard.md`**（含胜场、平局、胜率、场均分、击杀与故障）、**`summary.json`** 与 **`ledger.jsonl`**。

---

## 4. 网页控制台 & 单阵容快速试打

启动控制台后打开 <http://127.0.0.1:8786/?game=mech>：

- 可选往期原配队伍或自由指定四席（1/2 号为青方，3/4 号为橙方，每队总价 ≤ 140 金）。
- 勾选「加入自己的程序」填入 `submission` 目录路径，你的机甲坐青方 1 号位。
- 3D 回放包含原版轻型、重型机体和 17 套涂装（需要 WebGL 2）。

固定阵容命令行对战（仓库根目录执行）：

```powershell
# 四席官方选手 2v2
py -3 -m arena.public_match --game mech --opponents astra-team2 deepseek-team2 hydrogen-team2 grok-team2 --games 2 --seed 42

# 自己的单台机甲（坐青方 1 号）搭配 3 个陪练打四角工厂
py -3 -m arena.public_match --game mech --bot "解压目录/workspace/round-1/starter/submission" --opponents rush orbit anchor --map corners --games 2 --seed 42

# 自由指定两台本地自定义机甲（A1/A2 为青方，后两席为橙方）
py -3 -m arena.mech_match --bots "A1=解压目录/.../mech-1" "A2=解压目录/.../mech-2" astra-solo1 astra-solo2 --games 2 --seed 42

# 打包不含正式选手源码的独立本地练习包
py -3 -m arena.package --game mech --out output/mech-player-package.zip
```

> 本地直接编译运行，无 Docker 隔离，请只运行你信任的代码。

---

## 5. 内置陪练、64 席选手与 12 张地图 ID

### 本地陪练（4 种）

| ID | 名称 | 配装特点 |
| --- | --- | --- |
| `baseline` | 基准陪练 | 轻甲 + 连发枪 + 脉冲刃 |
| `rush` | 突袭陪练 | 轻甲 + 霰弹枪 + 钩索 + 骑枪 |
| `orbit` | 环猎陪练 | 轻甲 + 激光 + 导弹 |
| `anchor` | 重卫陪练 | 重甲 + 连发枪 + 钩索 |

### 正式赛 64 席命名规律

16 位模型代号：`astra`、`carbon`、`deepseek`、`doubao`、`fable`、`glm`、`grok`、`hunyuan`、`hydrogen`、`kimi`、`mimo`、`minimax`、`opus`、`qwen`、`sol`、`terra`。

每位模型对应 4 个后缀：
- **`<代号>-team1`** / **`<代号>-team2`**：第一轮 / 第二轮团体赛席位（原配 8 队：`astra+deepseek`、`carbon+mimo`、`fable+doubao`、`hydrogen+grok`、`kimi+minimax`、`opus+glm`、`sol+hunyuan`、`qwen+terra`）
- **`<代号>-solo1`** / **`<代号>-solo2`**：双机单人赛的 1 号机 / 2 号机（共 16 支双机队）

### 12 张正式地图（`--map all` 按种子轮换）

| ID | 地图名 | ID | 地图名 | ID | 地图名 |
| --- | --- | --- | --- | --- | --- |
| `cross` | 十字路口 | `gates` | 闸门 | `lanes` | 平行车道 |
| `pillars` | 石柱阵 | `islands` | 孤岛 | `bunker` | 堡垒 |
| `corridor` | 双廊 | `corners` | 四角工厂 | `open` | 旷野 |
| `diamond` | 菱形广场 | `ring` | 圆环 | `grid` | 网格 |
