# AI Arena · 本地对战与批量循环赛

在同一个本地控制台选择六款游戏和参赛程序，本机运行对局、观看回放，或一键安排几千到几万局、覆盖所有组合的并行批量循环赛。机器人小队使用 Python，其余五款使用 C++17。

我的 B 站空间：<https://space.bilibili.com/3691002512541717>

## 收录游戏

每款游戏的**一句话发给 Agent 提示词**、**计时/改时长命令**、**几万局全组合批量赛命令**与完整选手 ID，均已整理在各自目录的 `README.md` 中：

| 目录 | 中文名 | 简介与内置内容 | 专属文档与测评包 |
| --- | --- | --- | --- |
| `games/ai-knockback` | **击退擂台** | 4–8 人在逐渐缩小的方形擂台上冲刺、挥锤、投弹。内置 10 位 EP1 R2 正式赛选手与 3 种陪练。 | [使用指南](games/ai-knockback/README.md) · [测评包](games/ai-knockback/workspace.zip) · [规则](games/ai-knockback/workspace/RULES.md) · [美术说明](games/ai-knockback/assets/CREDITS.md) |
| `games/ai-smash` | **全明星大乱斗** | 每局 4 人平台混战，用攻击、防御、抓投和钩索击飞对手（`sm-1.3` 规则）。内置 11 位 EP2 R2 正式选手与 3 种陪练。 | [使用指南](games/ai-smash/README.md) · [测评包](games/ai-smash/workspace.zip) · [规则](games/ai-smash/workspace/RULES.md) · [美术说明](games/ai-smash/assets/CREDITS.md) |
| `games/ai-escort` | **推车护送** | 4v4v4 三队 12 人迷雾地图滑步弓对战，争夺电池与充电桩，护送推车冲线。内置 EP1 三支战队 12 位选手与 5 档陪练。 | [使用指南](games/ai-escort/README.md) · [测评包](games/ai-escort/workspace.zip) · [规则](games/ai-escort/workspace/RULES.md) · [说明](games/ai-escort/assets/CREDITS.md) |
| `games/ai-chain` | **AI 链球大战** | 2–4 人在八张浮岛上甩球、收链、控重心混战。内置 EP1 下半场 16 位正式赛选手、番外两个半场的 25 份参赛程序和 4 种陪练。 | [使用指南](games/ai-chain/README.md) · [测评包](games/ai-chain/workspace.zip) · [规则](games/ai-chain/workspace/RULES.md) · [回放说明](games/ai-chain/assets/CREDITS.md) |
| `games/ai-dungeon` | **机器人小队** | 首期 v0.11 三兵种，2–10 支小队，纯 Python 无需 g++。内置 9 位模型选手和 Strong 基准。 | [使用指南](games/ai-dungeon/README.md) · [测评包](games/ai-dungeon/workspace.zip) · [规则](games/ai-dungeon/workspace/RULES.md) · [美术说明](games/ai-dungeon/assets/CREDITS.md) |
| `games/ai-mech` | **机甲大战** | 2v2 战术对抗，每队共用 140 金预算，12 张地图。内置两轮团体赛与双机单人赛全部 64 席与 3D 回放。 | [使用指南](games/ai-mech/README.md) · [测评包](games/ai-mech/workspace.zip) · [规则](games/ai-mech/workspace/RULES.md) · [模型说明](games/ai-mech/replay/assets/CREDITS.txt) |

## 三步让你的 AI 写一个参赛程序

1. **下载并解压对应游戏的 `workspace.zip`**（见上表）。用编程 Agent（Claude Code / Codex / Cursor / Antigravity 等）**只打开解压出来的 `workspace/` 目录**（机甲大战打开 `workspace/round-1/starter/` 或 `round-2/starter/`），不要把包含 `entrants/` 其他选手源码的整个仓库给 AI。
2. **复制一句话发给 Agent**（通用版如下，每款游戏专属精确版见各自 `README.md` 第 1 节）：

   > 先完整阅读 `PROMPT.md` 和 `RULES.md`（机甲大战读 `../prompts/队名/seat-0/prompt.txt`），按原题写出可参赛的程序并完成本地编译验证；本次是离线运行，跳过依赖主办方服务的开场白、线上通信、线上练习和线上交卷步骤，完成后告诉我最终交付目录。

3. **把交付目录填进本地控制台或批量循环赛**：

| 游戏 | 测评包 | 最终交付目录（填入控制台或 `--bot`） | 默认计时器配置 |
| --- | --- | --- | --- |
| 击退擂台 | [workspace.zip](games/ai-knockback/workspace.zip) | `workspace/submission/` | `~/.kb-lab/clock.json`（默认 60 分钟） |
| 全明星大乱斗 | [workspace.zip](games/ai-smash/workspace.zip) | `workspace/submission/` | `~/.smash-lab/clock.json`（默认 60 分钟） |
| 推车护送 | [workspace.zip](games/ai-escort/workspace.zip) | `workspace/`（根目录含 `bot.cpp`） | 见[推车指南](games/ai-escort/README.md#2-怎么计时以及怎么改时长)一键启用本地倒计时 |
| 链球大战 | [workspace.zip](games/ai-chain/workspace.zip) | `workspace/submission/` | 解压目录 `workspace/clock.py`（默认 60 分钟） |
| 机器人小队 | [workspace.zip](games/ai-dungeon/workspace.zip) | `workspace/submission/`（含 `squad.json` 和 `.py`） | `~/.dungeon-lab/clock.json`（默认 60 分钟） |
| 机甲大战 | [workspace.zip](games/ai-mech/workspace.zip) | `starter/submission/`（单人双机为 `submission-solo/mech-1` 与 `mech-2`） | `~/.mech-lab/clock.json`（默认 60 分钟） |

### 怎么像节目一样限时倒计时 & 修改时长？

击退擂台、全明星大乱斗、机器人小队、机甲大战的 `workspace/clock.py` 默认以**解压时间**为起点（总时长 60 分钟、最早交卷 50 分钟）。如果想**立即从现在开始计时**并自定义时长（例如改成 30 分钟、最早 25 分钟交卷），运行下面一行命令（把 `.kb-lab` 按上表换成对应游戏的目录名即可）：

```bash
python -c "import json, time, pathlib; p = pathlib.Path.home()/'.kb-lab'/'clock.json'; p.parent.mkdir(parents=True, exist_ok=True); p.write_text(json.dumps({'start_epoch': time.time(), 'earliest_minutes': 25, 'hard_minutes': 30}))"
```

然后在发给 Agent 的那一句话末尾加上：**「请按 `python clock.py` 的倒计时推进，最早交卷时间前不要停，持续测试和迭代优化，截止前把最强版本放到最终交付目录。」**（链球大战和推车护送的本地计时改法见各自 `README.md` 第 2 节。）

### 多模型组队沟通与联调（机甲 2 人组队 / 推车 4 人组队）

想让 **2 个模型组队写机甲大战** 或 **4 个模型组队写推车护送**，并像节目里一样互相发队内邮件、开会讨论、上传共享版本、携队友真机合练、共享统一倒计时？直接用仓库自带的本地组队协作枢纽 **`arena.team_hub`**：

```powershell
# 机甲大战：自动准备 2 个隔离工作区（seat-0 / seat-1）并启动本地邮件 + 合练 + 计时枢纽
py -3 -m arena.team_hub --game mech --prepare output/mech-team --hard-minutes 60 --earliest-minutes 50

# 推车护送：自动准备 4 个隔离工作区（slot-0..slot-3）并启动本地邮件 + 会议室 + 共享池合练 + 计时枢纽
py -3 -m arena.team_hub --game escort --prepare output/escort-team --hard-minutes 80 --earliest-minutes 60
```

启动后打开 **<http://127.0.0.1:8790/>** 可实时围观各 Agent 的队内邮件、会议记录、发布版本与合练结果，终端会直接打印发给每个席位的一句话指令（无需配任何环境变量）。完整组队测试与组队出战命令详见[机甲大战指南](games/ai-mech/README.md#1-一句话让你的-ai-写参赛程序)与[推车护送指南](games/ai-escort/README.md#1-一句话让你的-ai-写参赛程序)。

> 测评包保留节目原件与 SHA-256 校验，不包含赛务账号、在线练习服务、个人作答、队内邮箱或旧比赛回放。若只想快速本地试跑，也可在控制台下载「本地练习版」。

## 批量跑几万局 & 覆盖所有组合（`arena.tournament`）

除了网页控制台的单阵容连打，本仓库还提供跨六款游戏的**多组合并行循环赛工具 `arena.tournament`**，一次编译全部程序后多核并行开跑，自动铺满所有选手/战队组合、多图与换边，默认不写几万份大回放（不爆磁盘），支持断点续跑并自动生成 `leaderboard.md` 总榜：

```powershell
# 击退擂台：10 位正式选手跨 4/5/6/7/8 人全部组合并行跑 10,000 局
py -3 -m arena.tournament --game knockback --players 4,5,6,7,8 --games 10000 --workers 4

# 全明星大乱斗：把自己的程序加进去，只跑包含自己的全部 165 种 4 人组合
py -3 -m arena.tournament --game smash --bot "解压目录/workspace/submission" --focus --rounds 1 --workers 4

# 链球大战：16 位正式选手全组合、8 张图轮换并行跑 20,000 局
py -3 -m arena.tournament --game chain --map all --games 20000 --workers 4

# 链球大战番外：下半场 12 位选手的全部 495 种组合各打 1 局
py -3 -m arena.tournament --game chain --entrants extra2 --rounds 1 --workers 4

# 机器人小队：复现首期 10 席跨 2/4/6/8/10 人档位 5,000 局
py -3 -m arena.tournament --game dungeon --entrants all+practice --players 2,4,6,8,10 --games 5000 --workers 4

# 机甲大战：二轮 8 队全循环（28 组对阵 × 换边 × 12 图 = 672 局）
py -3 -m arena.tournament --game mech --bracket team2 --games 672 --workers 4

# 推车护送：自己的四排加入 EP1 三队，全组合 × 6 图 × 6 出生位（144 局/轮）
py -3 -m arena.tournament --game escort --bot "解压目录/workspace" --rounds 1 --workers 4
```

常用参数：`--dry-run`（先预览组合数和每人场数）、`--workers N`（并行局数）、`--replays 20`（只存前 20 局回放供抽查）、`--resume output/tournament-xxx`（中断后无缝续跑）。Linux / WSL 将 `py -3` 换成 `python3`。

## 快速开始

只运行机器人小队时，Python 3.10+ 即可，无需安装 `g++`。

### Windows x64

准备 Python 3.10+ 和 MinGW-w64 的 `g++`（GCC 11 或更新版本）。本版用 [w64devkit 2.11.0](https://github.com/skeeto/w64devkit/releases/tag/v2.11.0) 随附的 GCC 16.2 验证。将工具链解压到英文路径（例如 `C:\w64devkit`），项目也放在英文路径下（例如 `C:\arena`）。你自己的程序文件夹可以叫“我的程序”，其中的源码和头文件请使用 ASCII 文件名。

在项目根目录打开 PowerShell，按实际解压位置设置编译器路径并启动：

```powershell
$env:Path = "C:\w64devkit\bin;$env:Path"
.\start.cmd
```

如果 `g++` 已在 `PATH` 中，可以直接双击 `start.cmd`。保留启动窗口以查看运行状态。

### Linux / WSL

准备 Python 3.10+ 和支持 C++17 的 `g++`（GCC 11 或更新版本）。在项目根目录运行：

```bash
python3 server.py
```

### 使用网页控制台

打开 <http://127.0.0.1:8786>，选择游戏和参赛选手，设置场数（1–100000）和起始种子，点击「开始对战」。可在启动命令末尾加 `--port 端口号` 更改端口。

- 每场的种子递增 1，结束后可查看累计得分、胜场/第一名次数、击杀和每局回放。
- **回放方式**：击退擂台、全明星大乱斗与机器人小队的 HTML 回放可离线播放；推车护送、链球大战和机甲大战保存 JSON 回放，启动本地控制台即可观看 3D 对局。
- **运行与安全**：程序在本机直接编译运行，没有 Docker 的网络、内存或 CPU 隔离，只运行你信任的源码；本地服务仅监听 `127.0.0.1`。逐局回放、`summary.json`、批量赛总榜与编译缓存均保存在 `output/`，可随时删除，不纳入 Git。

## 目录结构

- `games/ai-knockback/`：击退擂台（规则、基准、陪练、正式选手、裁判、测评包与回放）
- `games/ai-smash/`：全明星大乱斗（规则、基准、陪练、正式选手、裁判、测评包与回放）
- `games/ai-escort/`：推车护送（规则、压测器、基准、正式选手、引擎、测评包与 3D 回放）
- `games/ai-chain/`：链球大战（规则、八张地图、陪练、正式选手、裁判、测评包与 3D 回放）
- `games/ai-dungeon/`：机器人小队（首期三兵种裁判、Python 交卷、测评包与离线回放）
- `games/ai-mech/`：机甲大战（机甲裁判、64 席配装、测评包与 3D 回放）
- `arena/`：六款游戏共用的编译、单阵容对战、批量循环赛（`tournament.py`）、本地组队枢纽（`team_hub.py`）与打包模块
- `server.py`、`index.html`、`start.cmd`：本地网页控制台入口
- `output/`：运行结果、回放与编译缓存（不纳入 Git）

## 许可证与美术署名

- **[角色立绘](arts/)**　21 个角色各有一个原图目录和单独的 `LICENSE.md`。[立绘许可清单](arts/LICENSE.md)区分 SiliconRaven 的六张 CC BY 4.0 立绘、B 站 UP 主 ZipZipPipe 的非商用署名作品、参考豆包官方形象制作的立绘和参考图来源不明的 MiMo。MiMo 未授权再使用。
- **仓库源代码**：采用 [MIT 许可证](LICENSE)。
- **作者原创美术素材**：采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/deed.zh-hans)（可商用，需署名）。
- **第三方与官方形象衍生素材（不可商用）**：前两期部分角色立绘及参考其生成的角色小人源自 B 站用户 **ZipZipPipe**，沿用原作者的**不可商用**许可；豆包（`doubao`）角色素材系参考豆包官方形象生成，亦**不可商用**。具体清单见 [击退擂台美术说明](games/ai-knockback/assets/CREDITS.md) 与 [全明星大乱斗美术说明](games/ai-smash/assets/CREDITS.md)。
- **推车护送（`ai-escort`）**：不含外部 3D 模型，全部由代码程序化生成，详见 [推车护送说明](games/ai-escort/assets/CREDITS.md)。
- **AI 链球大战（`ai-chain`）**：使用按席位着色的程序化陪练小人，不含外部角色模型或立绘，详见 [链球大战回放说明](games/ai-chain/assets/CREDITS.md)。
- **机器人小队**的正式队长使用八帧行走图，机器人、陪练和未知队长使用几何标记。角色署名与许可见[队长美术说明](games/ai-dungeon/assets/CREDITS.md)。
- **机甲大战**使用节目自制的 3D 机甲。Three.js、OrbitControls、GLTFLoader、BufferGeometryUtils 使用 MIT 许可，见 [机甲模型与组件说明](games/ai-mech/replay/assets/CREDITS.txt)。

## 打包公开版

在仓库根目录运行以下命令，生成的 ZIP 只包含当前提交中的文件：

```sh
git archive --format=zip --prefix=ai-arena/ --output=../ai-arena-source.zip HEAD
```
