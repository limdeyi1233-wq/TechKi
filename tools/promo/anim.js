// Renders scene k of promo.html from local time a to b into a silent mp4 (no wipes / nav)
const { chromium } = require('playwright'); const { spawn } = require('child_process');
(async () => {
  const [html, k, a, b, out] = process.argv.slice(2); const FPS = 30;
  const br = await chromium.launch(); const p = await br.newPage({ viewport: { width: 1920, height: 1080 } });
  await p.goto('file://' + html); await p.evaluate(() => document.fonts.ready);
  const t0 = await p.evaluate(k => { window.CLEAN = true; return STARTS[k]; }, +k);
  const N = Math.round((b - a) * FPS);
  const ff = spawn('ffmpeg', ['-loglevel', 'error', '-y', '-f', 'image2pipe', '-framerate', String(FPS), '-c:v', 'mjpeg', '-i', '-',
    '-c:v', 'libx264', '-preset', 'fast', '-crf', '16', '-pix_fmt', 'yuv420p', '-r', String(FPS), out], { stdio: ['pipe', 'inherit', 'inherit'] });
  for (let i = 0; i < N; i++) {
    await p.evaluate(t => render(t), t0 + (+a) + i / FPS);
    const buf = await p.screenshot({ type: 'jpeg', quality: 93 });
    if (!ff.stdin.write(buf)) await new Promise(r => ff.stdin.once('drain', r));
  }
  ff.stdin.end(); await new Promise(r => ff.on('close', r)); await br.close();
})();
