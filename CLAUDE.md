# TechKi 工作说明（给 Claude）

- 提交的作者用用户的 GitHub 账号：`git config user.name limdeyi1233-wq`、`git config user.email 364511341+limdeyi1233-wq@users.noreply.github.com`（新环境要重新设），Claude 写在 Co-Authored-By 里。
- 用中文回复。不要创建 PR；只推送到 `claude/dreamy-ritchie-jig1ds`（默认分支，仓库 `limdeyi1233-wq/TechKi`）。
- 不能用 gh 创建 GitHub Release（403），用户自己发。不要访问别的 GitHub 仓库。
- 三个模组：TechKi 本体（`src/`，入口 `src/LamiumMod.cpp`）、假人（`bot/BotMod.cpp`、`src/bot/`）、平躺掉落物（`itemflat/`，文件名 techki-itemflat-<版本>.levipack，版本在 kVersion 和 itemflat/manifest.json；地址在 itemflat 的 kBuilds，移植脚本 `tools/port_itemflat.py <so>`）。
  主要测试版本 1.26.66 arm64（build-id e96ddd68…66c51232）；另外适配了 1.21.130、1.26.21/33/45/52/71（`src/game/LibFile.cpp` 的 kBuilds，各功能支持哪些版本见 docs/功能详解.md「游戏版本」）。按地址工作的代码（轻松放置、灵魂出窍、假人）按 build-id 选地址表，不对就不装钩子。

## 编译和测试

- NDK r27c（r30 不行）：没有的话下载 `https://dl.google.com/android/repository/android-ndk-r27c-linux.zip` 解压到草稿目录。
- `tools/build.sh <ndk>` → `dist/techki.levipack`、`dist/techki-bot.levipack`、`dist/techki-itemflat.levipack`
- 改了 `java/techki/*.java`（隐藏输入框，用系统输入法打字）要重新生成 `src/game/TextBoxDex.h`：`tools/build_dex.sh <android.jar> <r8.jar>`（android.jar 用 repo1.maven.org 的 com/google/android/android/4.1.1.4，r8 用 maven.google.com 的 com/android/tools/r8/8.5.35）
- 电脑上的测试：`cmake -S . -B build-host -G Ninja && cmake --build build-host && ./build-host/lamium_tests tests/data`

## 发布流程（本体；假人同理，文件名 techki-bot-<版本>.levipack，版本在 bot/BotMod.cpp 的 kVersion 和 bot/manifest.json）

1. 改 `src/LamiumMod.cpp` 的 `kVersion`、`manifest.json` 和 `lip.toml` 的 version（LeviMC 收录用，用户发 Release 时 tag 写 `v<版本>`）；README 的「## 功能（x）」和下载链接（README 保持简短：只放下载、7 页功能表、放文件、编译；每个功能的详细说明写在 `docs/功能详解.md`，代码结构在 `docs/开发.md`）
2. 编译，测试；`git rm` 旧的 `download/techki-<旧>.levipack`，`mkdir -p download` 后复制新的
3. 提交、推送；`sha256sum` 后用 Google Drive `create_file` 上传（base64Content 写 `sha256:<sum>:<绝对路径>`，application/zip，不转换）
4. 回复下载链接：`https://github.com/limdeyi1233-wq/TechKi/raw/claude/dreamy-ritchie-jig1ds/download/<文件名>` 和 Drive 链接

## 假人适配新版本

用户在新版本游戏里用 TechKi「设置 → 显示全部设置 → 调试 → 导出游戏文件」导出 `libminecraftpe.so`（在 `Android/media/org.levimc.launcher/TechKi/game/`），传到 Drive，共享改成「任何知道链接的人」（三百多 MB，连接器下不了，用 `drive.usercontent.google.com/download?id=<id>&export=download&confirm=t`）。下载后：
`tools/port_bot.py <so>`（需要 pyelftools capstone numpy；游戏类没有 RTTI 名的版本加 `--vt 类名=虚表地址`，见 docs/开发.md「游戏版本」）→ 打印一条 `kBuilds` 记录（有内联的版本还有一段 `kInlined`），核对 check 行（尤其位置偏移，1.26.66 是 +0x228/+0x238），
加进 `bot/BotMod.cpp` 的 `kBuilds`，填版本号，升假人版本，按上面的流程发布。
灵魂出窍同理：`tools/port_soul.py <so>`（没有 RTTI 类名的版本加 `--known kVtables<版本>`，虚表先补进 `src/game/KnownVtablesData.inc`）打印一条 `kSoulBuilds` 记录，加进 `src/game/SoulFreecam.cpp`，填 `GameBuild`，升本体版本。平躺掉落物：`tools/port_itemflat.py <so>` 打印一条 `kBuilds` 记录，加进 `itemflat/ItemFlatMod.cpp`，升平躺掉落物版本。
