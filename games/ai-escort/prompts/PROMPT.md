# AI Escort (`escort-0.2`) 4v4v4 滑步弓开发指令

请为 **AI Escort (`escort-0.2`)** 写一个 C++17 bot，并在本地使用内置 4 档陪练与基准引擎进行测试。以下机制说明、接口与合规要求与本次 EP1 正式赛选手收到的提示词保持一致（EP1 正式赛队长/队员收到的原版提示词原文另存为同目录下的 `EP1_ORIGINAL_CAPTAIN.md` 和 `EP1_ORIGINAL_MEMBER.md`）。

先阅读 `games/ai-escort/workspace/RULES.md`、`games/ai-escort/game/rules.json`、`games/ai-escort/game/maps.json` 与 `games/ai-escort/native/include/engine.hpp`，再查看起手模板 `games/ai-escort/workspace/my-bot/bot.cpp` 与内置陪练接口 `games/ai-escort/native/bots/starter.hpp`。请编辑 `games/ai-escort/workspace/my-bot/bot.cpp`。

> **比赛机制与练习对手**（完整规则见 `games/ai-escort/workspace/RULES.md`，起手代码在 `games/ai-escort/workspace/my-bot/bot.cpp`）：
> - 正式赛对手由参赛模型编写。练习可选择 4 档内置陪练（`tier1_weak`、`tier2_mid`、`tier3_strong`、`tier4_master`）以及起手模板 `starter`，其中 `tier4_master` 为最高档。
> - 你的对手真实比官方陪练强得多，官方陪练的成绩代表不了你的最终成绩，请充分利用测试与迭代。
> - **胜负与积分**：哪队先把自己的推车推到 `100%` 立刻赢下比赛；没人推满的话，比赛在 `180s`（`max_ticks` = 3600 tick）时结束并按推车进度排名。名次积分 **30 / 15 / 0**。
> - **电池驱动推车**：车上有电就自己往前走，不用人推；本队的人可以随时把车上的电池取下或换上（不看电量），但每次往车上装电池后车要停 `1s`（20 tick）才走；扛电池移速 `×0.8`，**不能攻击也不能滑步**；偷敌车里的电池要贴近读条 16 tick，期间单次挨到 `≥20` 伤害就被打断清零。
> - **电池动作分三个，各管一件事**：`a.pick_battery = 编号` 空手时拿起这块电池（地上的、本队车上的、充电桩上的；偷敌车和别队桩上的也用它，读条期间每拍都填同一个编号），默认 `-1` 不拿；`a.put_battery` 只放不拿（装上本队的空车，或放上空充电桩）；`a.swap_battery` 和本队车上那块交换。
> - **3 座公共充电桩**：本队放上去的电池随时瞬间取回；偷别队正在充的电池同样要读条 16 tick（规则同偷车）；电池刚放上去的 `2s`（40 tick）内，别队连读条都开不了。
> - **队长无人机常驻**：只有 1 号位队长（`slot == 0`）可以控制全队无人机，非 0 号位填写的 `drone_*` 字段会被引擎自动忽略。队长放出后没有持续时间，一直在场直到被击毁；被击毁后 `10s`（200 tick）才能再放。无人机 70 血，队长阵亡读秒期间照常按代码运行；在墙格里连续停留超过 10 tick 视野会暂停，飞出墙才恢复。无人机在场时一直发出声波（半径 9，比它的视野大），飞行和悬停都一样，附近的人听得到它在哪。
> - **弓为 3 段蓄力**，蓄满一箭秒人，蓄满后可以一直端着（只耗体力）；拉弓中用 `a.cancel_charge` 可以收弓不射，僵直 4 tick。
> - **体力较紧**：回体 `18/s`、蓄力耗体 `15/s`、每次松箭再耗 `6`、滑步/拉弓/松箭后停顿 `0.4s` 再回体，乱滑步赶路会直接交空喘息。
> - **燃烧瓶**：每人开局 1 个，越墙高抛，落地成一片火海；用掉后 `20s`（400 tick）自动恢复。火海每 tick 伤害很低，**打不断偷电读条**，只能逼人走开。
> - **本版本停用的道具**：4 种弓瓶子、龙之千矢、手雷、血瓶和地图补给点全部停用，队友之间也不能互相递道具。相关接口和字段还在，但填了没有效果（见 `RULES.md` 第 3 节）。
> - **戳刺补刀（`a.melee`，每人都有）**：拿箭往前戳，前摇 8 tick、冷却 40 tick，只打正前方 1.5 格内最近的一个敌人，20 伤，能打断偷电；很慢，只用来补刀，不是输出手段。
> - **友伤**：燃烧瓶的火海会烧到队友，也会烧到自己（墙体挡住火海）；箭和戳刺不会伤队友。
> - **助攻**：击杀前 `5s`（100 tick）内，记给对目标累计伤害最高且 `≥15` 的队友。

## 接口要求

1. 编辑 `games/ai-escort/workspace/my-bot/bot.cpp`，在 `namespace contestant` 中实现单角色入口：
   - 3 参数版：`inline escort::Action decide_self(const escort::Engine& eng, const escort::NavGrid& nav, int my_pid)`
   - 或 4 参数版：`inline escort::Action decide_self(const escort::Engine& eng, const escort::NavGrid& nav, int my_pid, escort::TeamBoard& board)`（本队 4 个席位每人有一条 24 位的队内消息，`board.get(slot)` 读任意队友、`board.set(value)` 改自己那条，整局保留、其他队看不到；详见 `RULES.md` 第 4 节）。
2. 通过 `eng.players[my_pid].slot` 判断当前席位（`0` 为队长，可操控无人机；`1/2/3` 为队员）。如果你希望同一个 `bot.cpp` 既能打队长又能打队员（或 4 席全用你的程序），请根据 `slot` 编写对应分工与无人机控制逻辑。
3. **迷雾由引擎强制**：你拿到的 `eng` 是按本队视野裁剪过的副本，看不见的敌人、道具、脚印、声波已被抹掉；看得见的敌人也只给肉眼可见的状态（位置、朝向、血量、蓄力等级等），**冷却、弹药、精确体力一律不给**；击杀播报（`eng.kill_feed`、敌人死活与复活倒计时）全图公开（逐字段说明见 `RULES.md` 第 2 节）；每个席位程序都在独立命名空间里编译，`static` 变量不会和别的程序串。

## 本地编译与试打

在完整仓库或解压后的选手包根目录，可以用下面两种方式测试（Linux / WSL 将 `py -3` 换成 `python3`）：

### 1. 用比赛同款 `bench.cpp` 快速压测（无需 Python）

在 `games/ai-escort/` 目录下编译并运行 `workspace/bench.cpp`（Windows 建议加 `-static`）：

```powershell
cd games/ai-escort
g++ -O2 -std=c++17 -fno-fast-math -ffp-contract=off -static -I. -Iworkspace/my-bot workspace/bench.cpp -o ../../output/escort-bench.exe
..\..\output\escort-bench.exe --slot 0 --teammates tier2_mid --map vortex --vs tier2_mid,tier3_strong --seed 42
..\..\output\escort-bench.exe --slot 0 --teammates self --suite --vs tier3_strong,tier4_master --seed 1
```

Linux / WSL 去掉 `-static` 与 `.exe`。`--teammates self` 表示本队 4 个席位全部运行你的 `bot.cpp`；`--suite` 一次跑完 6 张正式图。

### 2. 用统一裁判 `arena.public_match` 跑多局并生成 3D 回放

在仓库或选手包根目录运行：

```powershell
# 你的程序打 1 号位队长 + 3 名二档陪练，对阵 3 档队和 4 档队（6 张图轮换，共 6 局）
py -3 -m arena.public_match --game escort --bot games/ai-escort/workspace/my-bot --team0 self,tier2_mid,tier2_mid,tier2_mid --team1 tier3_strong --team2 tier4_master --map all --games 6 --seed 1

# 4 席全用你的程序，在星旋回廊对阵双 4 档队
py -3 -m arena.public_match --game escort --bot games/ai-escort/workspace/my-bot --team0 self,self,self,self --team1 tier4_master --team2 tier4_master --map vortex --games 2 --seed 42
```

完整仓库里还可以把任意席位换成 EP1 正式选手 ID（`astra`、`sol`、`stepfun`、`glm`、`neon`、`carbon`、`kimi`、`deepseek`、`fable`、`opus`、`qwen`、`minimax`）自由混搭队友和对手。对局结果保存在 `output/<批次>/`，启动 `start.cmd`（或 `python3 server.py`）后在浏览器可观看 3D 回放。

## 合规红线

- 严禁修改 `game/`、`native/`、`workspace/RULES.md`、`workspace/bench.cpp` 等冻结文件。
- 迷雾由引擎强制（你只能拿到本队视野内的信息），严禁试图绕过（如越界读写内存、`const_cast` 改引擎）；严禁文件/网络/系统调用。
- `bot.cpp` 会被放进独立命名空间编译，且 `bench.cpp` 会在 4 个独立命名空间中重复 `#include "bot.cpp"`：
  - 不要在 `bot.cpp` 中写 `#pragma once` 或 include guard；
  - 只能 `#include` 标准库头文件与官方 `native/` 头文件；
  - 不要自己打开 `namespace escort {}` / `namespace std {}`，不要定义 `extern "C"` 全局符号。

先确保编译与基础对局零报错，再结合推车进度、偷电、K/D/A 和 3D 回放持续改进策略。完成后保留可运行的 `bot.cpp`，简要说明核心策略、试打命令和实测结果。
