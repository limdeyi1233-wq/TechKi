# 宣传片

动画都在 `promo.html` 里（画布 1920×1080，`render(t)` 画第 t 秒）。浏览器打开 `promo.html#play` 可以直接看。

生成视频（需要 node 的 playwright、ffmpeg、python3 + numpy）：

```bash
python3 tools/promo/music.py /tmp/music.wav 78.5
node tools/promo/render.js $PWD/tools/promo/promo.html /tmp/music.wav /tmp/techki-promo.mp4
```
