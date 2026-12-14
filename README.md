# AI Arena · 本地对战

在同一个本地控制台选择六款游戏和参赛程序，本机运行对局并观看回放。机器人小队使用 Python，其余五款使用 C++17。

我的 B 站空间：<https://space.bilibili.com/3691002512541717>

## 收录游戏

各游戏对应的中文名、玩法简介与专属文档如下（各游戏自己的命令行对战、压测与打包指令均整理在对应游戏目录的 `README.md` 中）：

| 目录 | 中文名 | 简介与内置内容 | 文档 |
| --- | --- | --- | --- |
| `games/ai-knockback` | **击退擂台** | 4–8 人在逐渐缩小的方形擂台上冲刺、挥锤、投弹，把对手撞下擂台。内置 10 位 EP1 R2 正式赛选手与 3 种陪练。 | [说明与指令](games/ai-knockback/README.md) · [规则](games/ai-knockback/workspace/RULES.md) · [美术说明](games/ai-knockback/assets/CREDITS.md) |
| `games/ai-smash` | **全明星大乱斗** | 每局 4 人平台混战，用攻击、防御、抓投和钩索把对手击飞出界（冻结的 `sm-1.3` 规则）。内置 11 位 EP2 R2 正式赛选手与 3 种陪练。 | [说明与指令](games/ai-smash/README.md) · [规则](games/ai-smash/workspace/RULES.md) · [美术说明](games/ai-smash/assets/CREDITS.md) |
| `games/ai-escort` | **推车护送** | 4v4v4 三队 12 人迷雾地图滑步弓对战，争夺电池与公共充电桩，护送推车冲线。内置 EP1 正式赛 3 支战队 12 位选手与 5 档陪练，12 席自由混搭。 | [说明与指令](games/ai-escort/README.md) · [规则](games/ai-escort/workspace/RULES.md) · [说明](games/ai-escort/assets/CREDITS.md) |
| `games/ai-chain` | **AI 链球大战（锁链大乱斗）** | 2–4 名选手在八张浮岛上争夺生存空间，甩球、收链、控制重心。内置 EP1 下半场 16 份 C++ 交卷和 4 种陪练。 | [说明与指令](games/ai-chain/README.md) · [规则](games/ai-chain/workspace/RULES.md) · [回放说明](games/ai-chain/assets/CREDITS.md) |
| `games/ai-dungeon` | **机器人小队** | 首期 v0.11 三兵种，2–10 支小队。九位模型选手和 Strong 基准。 | [说明与指令](games/ai-dungeon/README.md) · [规则](games/ai-dungeon/workspace/RULES.md) |
| `games/ai-mech` | **机甲大战** | 2 对 2，共用 140 金预算。两轮团体赛及双机单人赛的 64 个席位，含 17 套涂装和原版 3D 回放。 | [说明与指令](games/ai-mech/README.md) · [规则](games/ai-mech/workspace/RULES.md) · [模型说明](games/ai-mech/replay/assets/CREDITS.txt) |

## 让你的 AI 写一个参赛程序

1. 在下表下载一个测评包。解压，先看最外面的 `README.md`，再用能读写文件的编程 AI 打开 `workspace/` 文件夹。机甲分轮次，打开所选轮次的 `starter/`。
2. 把这一段发给 AI。机甲将 `PROMPT.md` 换为对应席位的 `prompt.txt` 原文，推车可换成队员席的提示词。

   > 先完整读 PROMPT.md 和 RULES.md，按原题写出可参赛的程序。请完成实现和本地验证，保留完整交付目录。现在是离线练习，跳过需要主办方服务的开场白、计时、通信和交卷步骤，不要访问外部服务。告诉我最终应选择哪个文件夹。

3. 按下文启动完整仓库的控制台。选同一款游戏，加入自己的程序，在「你的程序文件夹」填入下表所列目录的绝对路径。先和陪练试打一局，打开回放检查表现。推车在任意席位选「我的程序」。机甲的四席分成青、橙两队，个人程序坐青方 1 号。

| 下载工作区 | 要交给 AI 的原题 | 控制台选择的目录 |
| --- | --- | --- |
| [击退擂台](games/ai-knockback/workspace.zip) | 第一轮 kb-0.12 原包和开题提示词 | `workspace/submission/` |
| [全明星大乱斗](games/ai-smash/workspace.zip) | sm-1.1 通用起始包、开题模板和设备验证轮的 15 分钟提示词。本站游戏使用 sm-1.3 裁判，正式轮展开原文未找回 | `workspace/submission/` |
| [推车护送](games/ai-escort/workspace.zip) | 正式开题材料和 12 个席位的提示词。默认是队长席 | `workspace/`，根目录有 bot.cpp |
| [链球大战](games/ai-chain/workspace.zip) | 上半场初始包和实际开题提示词，包内原版陪练面向 Linux | `workspace/submission/` |
| [机器人小队](games/ai-dungeon/workspace.zip) | 首期三兵种开题包与提示词，哈希与九位选手的记录一致 | `workspace/submission/`，含 squad.json 和 Python 文件 |
| [机甲大战](games/ai-mech/workspace.zip) | 两轮公共起始工作区与各席提示词，详见包内说明 | `starter/submission/`，含 bot.cpp、loadout.json 与头文件 |

测评包保留原题中的服务指令，不包含赛务账号、在线练习服务、个人作答、队内邮箱或旧比赛回放。公开的正式参赛程序在各游戏的 `entrants/`，与发给 AI 的起始包分开。若只想快速本地试跑，在控制台下载「本地练习版」，它另附控制台、模板、裁判、陪练和回放。网页实战上传的 JS 示例与这里的原生交卷接口分开使用。

## 快速开始

只运行机器人小队时，Python 3.10+ 即可，无需安装 g++。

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
- **回放方式**　击退擂台、全明星大乱斗与机器人小队的 HTML 回放可离线播放。推车护送、链球大战和机甲大战保存 JSON 回放，启动本地控制台即可观看 3D 对局。
- **试试链球大战**　打开[本地游戏页](http://127.0.0.1:8786/?game=chain)，点「用自己的程序和陪练打」，再点「开始对战」。首次使用会自动编译初始模板。
- **运行与输出**：程序在本机直接编译运行，没有 Docker 的网络、内存或 CPU 隔离，只运行你信任的源码；本地服务仅监听 `127.0.0.1`。每批开始时编译一次，逐局回放、`summary.json` 与编译缓存均保存在 `output/`，可随时删除，不纳入 Git。

## 各游戏的本机试打命令

各游戏的程序接口、内置选手/陪练 ID、命令行对战与选手包打包指令，请直接查看各游戏目录的 README：

- [击退擂台（`games/ai-knockback/README.md`）](games/ai-knockback/README.md)
- [全明星大乱斗（`games/ai-smash/README.md`）](games/ai-smash/README.md)
- [推车护送（`games/ai-escort/README.md`）](games/ai-escort/README.md)
- [AI 链球大战（`games/ai-chain/README.md`）](games/ai-chain/README.md)
- [机器人小队](games/ai-dungeon/README.md)
- [机甲大战](games/ai-mech/README.md)

## 目录结构

- `games/ai-knockback/`：击退擂台（规则、基准、陪练、正式选手、裁判与回放）
- `games/ai-smash/`：全明星大乱斗（规则、基准、陪练、正式选手、裁判与回放）
- `games/ai-escort/`：推车护送（规则、压测器、基准、正式选手、引擎与 3D 回放）
- `games/ai-chain/` 包含链球大战规则、八张地图、陪练、正式选手、裁判和 3D 回放
- `games/ai-dungeon/` 包含首期三兵种裁判、Python 交卷和离线回放
- `games/ai-mech/` 包含机甲裁判、历次配装和 3D 回放
- `arena/` 包含六款游戏共用的编译、对战与打包模块
- `server.py`、`index.html`、`start.cmd`：本地网页控制台入口
- `output/`：运行结果、回放与编译缓存（不纳入 Git）

## 许可证与美术署名

- **仓库源代码**：采用 [MIT 许可证](LICENSE)。
- **作者原创美术素材**：采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/deed.zh-hans)（可商用，需署名）。
- **第三方与官方形象衍生素材（不可商用）**：前两期部分角色立绘及参考其生成的角色小人源自 B 站用户 **ZipZipPipe**，沿用原作者的**不可商用**许可；豆包（`doubao`）角色素材系参考豆包官方形象生成，亦**不可商用**。具体清单见 [击退擂台美术说明](games/ai-knockback/assets/CREDITS.md) 与 [全明星大乱斗美术说明](games/ai-smash/assets/CREDITS.md)。
- **推车护送（`ai-escort`）**：不含外部 3D 模型，全部由代码程序化生成，详见 [推车护送说明](games/ai-escort/assets/CREDITS.md)。
- **AI 链球大战（`ai-chain`）** 使用按席位着色的程序化陪练小人，不含外部角色模型或立绘。详见[链球大战回放说明](games/ai-chain/assets/CREDITS.md)。
- **机器人小队和机甲大战** 分别使用代码绘制的 2D 图形和节目自制的 3D 机甲。Three.js、OrbitControls、GLTFLoader、BufferGeometryUtils 使用 MIT 许可，见[机甲模型与组件说明](games/ai-mech/replay/assets/CREDITS.txt)。

## 打包公开版

在仓库根目录运行以下命令，生成的 ZIP 只包含当前提交中的文件：

```sh
git archive --format=zip --prefix=ai-arena/ --output=../ai-arena-source.zip HEAD
```
