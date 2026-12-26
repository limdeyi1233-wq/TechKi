# TechKi 工作说明（给 Claude）

- 提交的作者用用户的 GitHub 账号：`git config user.name limdeyi1233-wq`、`git config user.email 364511341+limdeyi1233-wq@users.noreply.github.com`（新环境要重新设），Claude 写在 Co-Authored-By 里。
- 用中文回复。不要创建 PR；只推送到 `claude/dreamy-ritchie-jig1ds`（默认分支，仓库 `limdeyi1233-wq/TechKi`）。
- 不能用 gh 创建 GitHub Release（403），用户自己发。不要访问别的 GitHub 仓库。
- 三个模组：TechKi 本体（`src/`，入口 `src/LamiumMod.cpp`）、假人（`bot/BotMod.cpp`、`src/bot/`）、平躺掉落物（`itemflat/ItemFlatMod.cpp`）。
- **每个游戏版本单独一个安装包**（用户要求版本分离）。每个版本自己的地址、槽位在 `versions/<版本>/`（`TechKi.h`、`Bot.h`、`ItemFlat.h`），安装包只编进自己那份；适配过的版本列在 `versions/Games.h`（build-id → 版本名）。改一个版本只动它自己的文件夹；代码里不写「是某某版本就……」，要分版本的东西加成 `GameData` 的一项。装错安装包时不装钩子，屏幕上写着该下哪个。细节见 docs/开发.md「游戏版本」。
  现有 1.21.130、1.26.21、1.26.33、1.26.45、1.26.52、1.26.66、1.26.71，都是 arm64；主要测试版本 1.26.66（build-id e96ddd68…66c51232）。各功能支持哪些版本见 docs/功能详解.md「游戏版本」。

## 编译和测试

- NDK r27c（r30 不行）：没有的话下载 `https://dl.google.com/android/repository/android-ndk-r27c-linux.zip` 解压到草稿目录。
- `tools/build.sh <ndk>` → `dist/` 里每个模组每个游戏版本一个（`tools/build.sh <ndk> 1.21.130` 只编一个版本）：
  `techki-<版本>-mc<游戏版本>.levipack`、`techki-bot-<版本>-mc<游戏版本>.levipack`、`techki-itemflat-<版本>-mc<游戏版本>.levipack`；
  不带 `-mc` 的 `techki-<版本>.levipack` 是所有版本放在一起的，只给 LeviMC 收录用（`lip.toml` 只能写一个文件）
- 改了 `java/techki/*.java`（隐藏输入框，用系统输入法打字）要重新生成 `src/game/TextBoxDex.h`：`tools/build_dex.sh <android.jar> <r8.jar>`（android.jar 用 repo1.maven.org 的 com/google/android/android/4.1.1.4，r8 用 maven.google.com 的 com/android/tools/r8/8.5.35）
- 电脑上的测试：`cmake -S . -B build-host -G Ninja && cmake --build build-host && ./build-host/lamium_tests tests/data`
- 用户发来闪退记录（`tombstone_….xcrash`）：看法在 docs/开发.md「看闪退记录」；要用那个版本没去掉符号的库，所以每次发布后把 `build-android/packages/*/lib*.so` 留一份

## 发布流程

版本号：本体在 `src/LamiumMod.cpp` 的 `kVersion`、`manifest.json`、`lip.toml`（LeviMC 收录用，用户发 Release 时 tag 写 `v<版本>`）；假人在 `bot/BotMod.cpp` 的 kVersion、`bot/manifest.json`；平躺掉落物在 `itemflat/ItemFlatMod.cpp` 的 kVersion、`itemflat/manifest.json`。

1. 升版本号；改 README 的「## 功能（x）」和下载表（一个游戏版本一行；README 保持简短：只放下载、7 页功能表、放文件、编译；怎么用、带图的写在 `docs/使用说明.md`（给玩家看，菜单里的名字、默认开关变了要跟着改；图在 `docs/img/`，是电脑上模拟的画面，也可以换成真机截图），每个功能的详细说明写在 `docs/功能详解.md`，代码结构在 `docs/开发.md`）
2. 编译，测试；`git rm` `download/` 里换掉的旧文件，`mkdir -p download` 后把 `dist/` 里新的复制进去
3. 提交、推送；`sha256sum` 后用 Google Drive `create_file` 上传（先建一个文件夹，里面每个游戏版本一个文件夹；base64Content 写 `sha256:<sum>:<绝对路径>`，application/zip，不转换）
4. 回复下载链接：`https://github.com/limdeyi1233-wq/TechKi/raw/claude/dreamy-ritchie-jig1ds/download/<文件名>` 和 Drive 链接

只改了一个游戏版本时可以只发那一个：升版本号，`tools/build.sh <ndk> <版本>`，只换 `download/` 里那个版本的文件和 README 表里那一行，别的版本和 `lip.toml` 不动。

## 适配新版本

用户在新版本游戏里用 TechKi「设置 → 显示全部设置 → 调试 → 导出游戏文件」导出 `libminecraftpe.so`（在 `Android/media/org.levimc.launcher/TechKi/game/`），传到 Drive，共享改成「任何知道链接的人」（三百多 MB，连接器下不了，用 `drive.usercontent.google.com/download?id=<id>&export=download&confirm=t`）。下载后：

1. `versions/Games.h` 加一行（build-id、版本名）。
2. 假人：`tools/port_bot.py <so> --write <版本>`（需要 pyelftools capstone numpy；游戏类没有 RTTI 名的版本加 `--vt 类名=虚表地址`）写出 `versions/<版本>/Bot.h`，核对 check 行（尤其位置偏移，1.26.66 是 +0x228/+0x238）。
3. 平躺掉落物：`tools/port_itemflat.py <so> --write <版本>` 写出 `ItemFlat.h`。
4. 本体：从最接近的版本复制 `TechKi.h`，逐项核对；灵魂出窍那块（`.soul`）用 `tools/port_soul.py <so>` 打印的（没有 RTTI 类名的版本先填好 `.vtables` 和 `SystemAdapters.txt`，再加 `--known <版本>`）。`villagePoi`（村庄）、`observer`（侦测器）按 docs/开发.md 的「村庄」「侦测器」两节找。
5. `tools/check_game.sh <so>` 拿真实的游戏文件跑模组自己的检查，每一行都要对上；它看不出来的几项列在 docs/开发.md「在真实游戏文件上检查」，另外核对。改了和版本有关的代码也对七个版本都跑一遍。
6. README 的下载表、docs/功能详解.md、docs/开发.md 里的版本列表加上它，升版本号，按上面的流程发布。
