# AI 链球大战 · 独立选手包

解压后进入含有 `server.py` 的 `ai-arena-player/` 目录。需要 Python 3.10+ 和支持 C++17 的 g++（建议 GCC 11 或更高）。Windows 使用 MinGW-w64，把编译器的 bin 目录加入 PATH，项目所在目录建议使用英文路径。

1. Windows 双击 `start.cmd` 或运行 `py -3 server.py`。Linux / WSL 运行 `python3 server.py`。
2. 打开 <http://127.0.0.1:8786/?game=chain>，点击「用自己的程序和陪练打」，再点「开始对战」。首次编译需要一点时间。完成后可点「观看 3D 回放」。
3. 阅读 `games/ai-chain/workspace/RULES.md`，修改 `games/ai-chain/workspace/my-bot/bot.cpp` 里的 `decide`。想让 AI 代写时，把 `games/ai-chain/prompts/PROMPT.md` 交给编程工具。原始模板保存在 `workspace/baseline/`。
4. 将整个 `my-bot/` 文件夹带回完整仓库，在网页的「你的程序文件夹」填入其路径即可挑战第一期正式选手。

也可以在解压根目录直接试打。Linux / WSL 将 `py -3` 换为 `python3`。

```powershell
py -3 -m arena.public_match --game chain --bot games/ai-chain/workspace/my-bot --opponents brawler anchor whipmaster --map all --games 8 --seed 42
```

可选 `starter`、`brawler`、`anchor`、`whipmaster`。包含自己的程序时再选 1–3 个不同的陪练。把 `all` 换为 `lake_isles` 可以专练湖心群岛，全部地图见规则第 3.1 节。回放和批次汇总保存在 `output/`。

选手包只带模板和陪练。计算和 3D 回放均在本地完成，不需要账号、密钥或联网。请只运行信任的源码，本地模式没有沙箱。软件许可见根目录 `LICENSE` 和游戏目录 `assets/CREDITS.md`。
