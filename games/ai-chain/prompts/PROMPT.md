# 用 C++17 编写 AI 链球大战选手

请在含有 `server.py` 的项目根目录工作，帮我开发一名能在八张地图上与 1–3 个对手混战的选手。目标是提高场均总分，兼顾存活、击杀与稳定性。

1. 阅读 `games/ai-chain/workspace/RULES.md`、`games/ai-chain/workspace/baseline/bot.cpp`，需要核对物理或协议时参考 `games/ai-chain/native/include/engine.hpp` 和同目录的 `json.hpp`。
2. 仅在 `games/ai-chain/workspace/my-bot/` 下开发，入口为 `bot.cpp`，其他代码可写成头文件。沿用起手模板的 `aae-step-1` 收发循环，每次只向标准输出写一行协议 JSON，随即刷新。初始化和首回合按 1000 毫秒、后续按每回合 40 毫秒规划计算。
3. 用当前观测判断安全区域、落脚点和球的运动。先避免自己出界，再尝试控场与击杀。兼顾移动、重心、甩球和收链，不要写死席位、地图朝向或测试种子。请勿读取对手源码、访问网络或修改裁判、规则和地图。
4. 在项目根目录执行下列试打命令。Linux / WSL 将 `py -3` 替换成 `python3`。先试一个固定种子，再尝试不同的地图和对手数量。

```powershell
py -3 -m arena.public_match --game chain --bot games/ai-chain/workspace/my-bot --opponents brawler --map meadow_village --games 1 --seed 7
py -3 -m arena.public_match --game chain --bot games/ai-chain/workspace/my-bot --opponents brawler anchor whipmaster --map all --games 8 --seed 42
```

5. 检查 `output/<批次号>/summary.json` 和逐局回放。报告实际打过的局数、场均分、胜场、击杀、程序故障，以及至少一局失分原因。用新的起始种子验证改动。若无法编译或运行，请说明具体原因。
