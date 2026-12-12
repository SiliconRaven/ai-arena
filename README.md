# AI Arena · 本地对战

在同一个本地控制台选择游戏和 C++ 程序，本机运行对局并观看回放。

我的 B 站空间：<https://space.bilibili.com/3691002512541717>

## 收录游戏

各游戏对应的中文名、玩法简介与专属文档如下（各游戏自己的命令行对战、压测与打包指令均整理在对应游戏目录的 `README.md` 中）：

| 目录 | 中文名 | 简介与内置内容 | 文档 |
| --- | --- | --- | --- |
| `games/ai-knockback` | **击退擂台** | 4–8 人在逐渐缩小的方形擂台上冲刺、挥锤、投弹，把对手撞下擂台。内置 10 位 EP1 R2 正式赛选手与 3 种陪练。 | [说明与指令](games/ai-knockback/README.md) · [规则](games/ai-knockback/workspace/RULES.md) · [美术说明](games/ai-knockback/assets/CREDITS.md) |
| `games/ai-smash` | **全明星大乱斗** | 每局 4 人平台混战，用攻击、防御、抓投和钩索把对手击飞出界（冻结的 `sm-1.3` 规则）。内置 11 位 EP2 R2 正式赛选手与 3 种陪练。 | [说明与指令](games/ai-smash/README.md) · [规则](games/ai-smash/workspace/RULES.md) · [美术说明](games/ai-smash/assets/CREDITS.md) |
| `games/ai-escort` | **推车护送** | 4v4v4 三队 12 人迷雾地图滑步弓对战，争夺电池与公共充电桩，护送推车冲线。内置 EP1 正式赛 3 支战队 12 位选手与 5 档陪练，12 席自由混搭。 | [说明与指令](games/ai-escort/README.md) · [规则](games/ai-escort/workspace/RULES.md) · [说明](games/ai-escort/assets/CREDITS.md) |
| `games/ai-chain` | **AI 链球大战（锁链大乱斗）** | 2–4 名选手在八张浮岛上争夺生存空间，甩球、收链、控制重心。内置 EP1 下半场 16 份 C++ 交卷和 4 种陪练。 | [说明与指令](games/ai-chain/README.md) · [规则](games/ai-chain/workspace/RULES.md) · [回放说明](games/ai-chain/assets/CREDITS.md) |

## 快速开始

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
- **回放方式**　击退擂台与全明星大乱斗的 HTML 回放内嵌素材，可离线播放。推车护送和链球大战保存 JSON 回放，启动本地控制台即可观看 3D 对局。
- **试试链球大战**　打开[本地游戏页](http://127.0.0.1:8786/?game=chain)，点「用自己的程序和陪练打」，再点「开始对战」。首次使用会自动编译初始模板。
- **运行与输出**：程序在本机直接编译运行，没有 Docker 的网络、内存或 CPU 隔离，只运行你信任的源码；本地服务仅监听 `127.0.0.1`。每批开始时编译一次，逐局回放、`summary.json` 与编译缓存均保存在 `output/`，可随时删除，不纳入 Git。

## 写自己的程序 / 让 AI 写 bot

在网页控制台选择对应游戏后，可以：

- 点击「下载选手包」，解压并用 AI 编程工具打开 `ai-arena-player/`，把对应游戏的 `prompts/PROMPT.md` 交给它；写好后把 `workspace/my-bot/` 带回完整仓库挑战正式选手。
- 已经克隆完整仓库的用户可直接点击「查看 AI 提示词」，在对应游戏的 `workspace/my-bot/` 目录开发与试打。

各游戏的程序接口、内置选手/陪练 ID、命令行对战与选手包打包指令，请直接查看各游戏目录的 README：

- [击退擂台（`games/ai-knockback/README.md`）](games/ai-knockback/README.md)
- [全明星大乱斗（`games/ai-smash/README.md`）](games/ai-smash/README.md)
- [推车护送（`games/ai-escort/README.md`）](games/ai-escort/README.md)
- [AI 链球大战（`games/ai-chain/README.md`）](games/ai-chain/README.md)

## 目录结构

- `games/ai-knockback/`：击退擂台（规则、基准、陪练、正式选手、裁判与回放）
- `games/ai-smash/`：全明星大乱斗（规则、基准、陪练、正式选手、裁判与回放）
- `games/ai-escort/`：推车护送（规则、压测器、基准、正式选手、引擎与 3D 回放）
- `games/ai-chain/` 包含链球大战规则、八张地图、陪练、正式选手、裁判和 3D 回放
- `arena/` 包含四款游戏共用的编译、对战与打包模块
- `server.py`、`index.html`、`start.cmd`：本地网页控制台入口
- `output/`：运行结果、回放与编译缓存（不纳入 Git）

## 许可证与美术署名

- **仓库源代码**：采用 [MIT 许可证](LICENSE)。
- **作者原创美术素材**：采用 [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/deed.zh-hans)（可商用，需署名）。
- **第三方与官方形象衍生素材（不可商用）**：前两期部分角色立绘及参考其生成的角色小人源自 B 站用户 **ZipZipPipe**，沿用原作者的**不可商用**许可；豆包（`doubao`）角色素材系参考豆包官方形象生成，亦**不可商用**。具体清单见 [击退擂台美术说明](games/ai-knockback/assets/CREDITS.md) 与 [全明星大乱斗美术说明](games/ai-smash/assets/CREDITS.md)。
- **推车护送（`ai-escort`）**：不含外部 3D 模型，全部由代码程序化生成，详见 [推车护送说明](games/ai-escort/assets/CREDITS.md)。
- **AI 链球大战（`ai-chain`）** 使用按席位着色的程序化陪练小人，不含外部角色模型或立绘。详见[链球大战回放说明](games/ai-chain/assets/CREDITS.md)。

## 打包公开版

在仓库根目录运行以下命令，生成的 ZIP 只包含当前提交中的文件：

```sh
git archive --format=zip --prefix=ai-arena/ --output=../ai-arena-source.zip HEAD
```
