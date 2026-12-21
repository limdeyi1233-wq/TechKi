# TechKi（安卓版）

Minecraft 基岩版（安卓）的结构投影和技术辅助模组，用 [LeviLauncher 安卓版](https://github.com/LiteLDev/LeviLauncher-Android) 加载。支持 **基岩版 1.21.130、1.26.21、1.26.33、1.26.45、1.26.52、1.26.66、1.26.71，安卓 64 位**（主要在 1.26.66 上测试；有几个功能只支持部分版本，见[功能详解 · 游戏版本](docs/功能详解.md#游戏版本)）。

## 下载安装

1. 装好 LeviLauncher，用它装基岩版（需要 Google Play 正版）。
2. 下载 **[techki-0.85.1.levipack](https://github.com/limdeyi1233-wq/TechKi/raw/claude/dreamy-ritchie-jig1ds/download/techki-0.85.1.levipack)**，在 LeviLauncher 里导入。
3. 进游戏，点屏幕左边的草方块悬浮球打开菜单。

可选的两个模组（和 TechKi 分开装）：
- 假人：[techki-bot-1.3.0.levipack](https://github.com/limdeyi1233-wq/TechKi/raw/claude/dreamy-ritchie-jig1ds/download/techki-bot-1.3.0.levipack)
- 平躺掉落物：[techki-itemflat-1.3.0.levipack](https://github.com/limdeyi1233-wq/TechKi/raw/claude/dreamy-ritchie-jig1ds/download/techki-itemflat-1.3.0.levipack)

## 功能（0.85.1）

菜单共 7 页：

| 页 | 有什么 |
| --- | --- |
| 投影 | 选结构文件、摆位置和方向、同时显示多个投影、报错与替换 |
| 分层 | 一层一层显示投影（只显示这一层 / 这层以下），上一层、下一层 |
| 放置 | 轻松放置（看着就放、自动换物品、方向放对）、打印机、一键粘贴 |
| 显示 | 缺的方块怎么画、材料清单、信息 HUD、夜视、区块边界、红石能量、村庄（绑定关系、刷铁机生成区）、容器预览 |
| 玩家 | 自动疾跑、防掉边、自动点击、自动换工具、补货、换鞘翅、灵魂出窍（/fc） |
| 工具 | 保存选区为结构文件、漏斗计数器、形状、路标 |
| 设置 | 菜单显示、方块名称语言、对齐调整、调试、界面 |

菜单默认只列常用的设置；要调速度、范围这些细项，到「设置」页打开「显示全部设置」。

- **假人**：聊天输入 `/bot` 打开面板，生成、移动、攻击、使用（只能单人或自己开的局域网）。
- **平躺掉落物**：掉在地上的物品平躺、不转不浮。

每个功能的详细说明见 [docs/功能详解.md](docs/功能详解.md)。

## 放结构文件

放到 `Android/media/org.levimc.launcher/TechKi/schematics/`，支持 `.mcstructure`、`.litematic`、`.schem`、`.schematic`、`.nbt`、`.sgpk`（Java 版的会自动换成基岩版方块）。

## 自己编译

```bash
tools/build.sh /path/to/android-ndk-r27c
```

更多见 [docs/开发.md](docs/开发.md)。

## 说明

作者：[limdeyi1233-wq](https://github.com/limdeyi1233-wq)（和 Claude 一起写的）。

非官方的社区项目，和 Mojang、Microsoft、LeviMC、Lamium、Litematica 都没有关系。思路来自 [Lamium](https://github.com/amatouhake/Lamium) 的“设计图”功能，本仓库是独立实现。
