# 宣传片

动画都在 `promo.html` 里（画布 1920×1080，`render(t)` 画第 t 秒）。浏览器打开 `promo.html#play` 可以直接看。

生成视频（需要 node 的 playwright、ffmpeg、python3 + numpy）：

```bash
python3 tools/promo/music.py /tmp/music.wav 78.5
node tools/promo/render.js $PWD/tools/promo/promo.html /tmp/music.wav /tmp/techki-promo.mp4
```

## 用游戏录屏剪的版本

录屏放在一个文件夹里（`r1.mp4`…`r7.mp4`，平板录的 2036×1440），`spec.json` 写每段用哪个文件、从几秒到几秒、加速多少、字幕写什么。

```bash
node tools/promo/overlays.js $PWD/tools/promo/promo.html <工作目录>/spec.json <工作目录>   # 生成字幕卡 PNG
python3 tools/promo/cut.py <工作目录> <录屏目录>                                           # 裁成 16:9、遮住调试文字、叠字幕
python3 tools/promo/join.py <工作目录> <输出.mp4> tools/promo/music.py                     # 转场 + 配乐
```
