# AI 链球大战（锁链大乱斗）

2–4 名选手在八张浮岛地图上混战。甩球能把对手撞出场，也能让自己滑下悬崖。程序每秒决策 20 次，一局最多 45 秒。

[返回主页](../../README.md) · [完整规则和协议](workspace/RULES.md) · [开发提示词](prompts/PROMPT.md) · [选手包](PLAYER_PACKAGE.md) · [正式选手](entrants/roster.json) · [回放与许可](assets/CREDITS.md)

## 先看一局

在仓库根目录运行 `py -3 server.py`，或在 Linux / WSL 运行 `python3 server.py`。打开[链球大战控制台](http://127.0.0.1:8786/?game=chain)，选择地图和选手，点击「开始对战」。首次运行会编译裁判和所选程序。

- 想看下半场前四名同场较量，可以直接用默认的 Astra、Sol、Neon、Opus 试打一局。更换选手后可进行双人、三人或四人对战。
- 想从模板开始，点「用自己的程序和陪练打」，会选中你的程序和三位陪练。把地图改为「湖心群岛」、种子设为 42，看看自己的程序能不能走过木桥。
- 点「观看 3D 回放」可切换俯视、跟随、环绕或自由视角。四个席位用不同颜色的陪练小人区分。头顶的上条是生命，下条是体力。[回放台](http://127.0.0.1:8786/chain-replay/viewer.html)也能打开保存的 JSON。

**只运行你信任的源码。** 本地模式直接运行 C++ 程序，每席一个进程。它对等待回复设有超时保护，没有正式赛的容器隔离和逐回合 CPU 计量。比赛中按时间安排搜索的程序，在不同电脑上可能作出不同决策。

## 写自己的程序

修改 [workspace/my-bot/bot.cpp](workspace/my-bot/bot.cpp) 中的 `decide`。保留模板里的消息收发和 `flush`，先尝试让程序根据脚下的平台、附近的深坑和安全圈调整方向。[baseline](workspace/baseline/bot.cpp) 保留初始版本。编译入口为单个 `bot.cpp`，可引用同目录头文件及 [engine.hpp](native/include/engine.hpp)、[json.hpp](native/include/json.hpp)。

对战使用第一期的 [chain-0.3 参数](rules.json) 和[八张原图](game/maps.json)。地图和出生位会随种子旋转、洗牌，寻路要用本局观测。第 8 秒开始缩圈，第 35 秒进入决赛圈。存活到最后获胜，积分另算。四人局如无并列，名次分依次为 100、66.67、33.33、0，每次击杀加 50 分。结果表中的场均击杀分等于总击杀数乘 50 再除以已完成局数。

## 命令行

在仓库根目录执行，Linux / WSL 把 `py -3` 换为 `python3`。

### 用自己的程序挑战陪练

```powershell
py -3 -m arena.public_match --game chain --bot games/ai-chain/workspace/my-bot --opponents brawler anchor whipmaster --map all --games 8 --seed 42
```

### 单挑或三人试打

```powershell
py -3 -m arena.public_match --game chain --opponents starter brawler --map meadow_village --games 1 --seed 42
py -3 -m arena.public_match --game chain --opponents starter anchor whipmaster --map snow_peaks --games 1 --seed 43
```

### 复现选手阵容

```powershell
py -3 -m arena.public_match --game chain --opponents astra sol neon opus --map volcano_crater --games 1 --seed 42
```

每批开始只编译一次，程序缓存放在 `output/cache/chain/`。每局种子增加 1，取值范围为 0 到 2147483647。支持 1–100000 局，完整回放会占用磁盘空间，建议先从一局试起。`output/<批次号>/summary.json` 给出总分、胜场、击杀、故障数和逐局链接，`0001.json` 等文件保存逐帧对局。汇总采用百分制，原始回放中的得分乘以 100 即为网页分数。

### 打包独立选手包

```powershell
py -3 -m arena.package --game chain --out output/chain-player-package.zip
```

选手包使用初始模板，含四种陪练、地图、裁判和离线回放资源。你的工作副本、正式选手代码和本机对局记录均不打入选手包。

需要单独分发本游戏时，可在完整仓库生成含 16 位正式选手的观众版。网页上的「下载选手包」仍然只提供模板和陪练。

```powershell
py -3 -m arena.package --game chain --with-entrants --out output/chain-audience.zip
```

## 可选阵容

`--opponents` 后用空格分开不同的 ID。使用 `--bot` 时自己的程序占第一席。其余席位可自由混用陪练和正式选手，同一内置 ID 只能选一次。

| 陪练 ID | 名称 |
| --- | --- |
| `starter` | 起手陪练 |
| `brawler` | 近战陪练 |
| `anchor` | 重心陪练 |
| `whipmaster` | 锁链大师 |

完整仓库收录第一期下半场的 16 份 C++ 交卷。这里的名字用于选择策略，运行对战不调用在线模型。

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

## 地图

`--map all` 从第一张开始按下表顺序循环。指定单张地图时仍逐局改变种子。

| 顺序 | 地图 | ID |
| --- | --- | --- |
| 1 | 草原小村 | `meadow_village` |
| 2 | 湖心群岛 | `lake_isles` |
| 3 | 雪山索桥 | `snow_peaks` |
| 4 | 冰湖破洞 | `frozen_lake` |
| 5 | 沙漠遗迹 | `desert_ruins` |
| 6 | 林间古迹 | `forest_shrine` |
| 7 | 火山熔坑 | `volcano_crater` |
| 8 | 海港小镇 | `harbor_town` |
