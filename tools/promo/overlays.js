// Renders transparent overlay PNGs using the drawing helpers in promo.html
const { chromium } = require('playwright');
const fs = require('fs');
(async () => {
  const [html, specFile, outDir] = process.argv.slice(2);
  const spec = JSON.parse(fs.readFileSync(specFile, 'utf8'));
  const b = await chromium.launch(); const p = await b.newPage({ viewport: { width: 1920, height: 1080 } });
  await p.goto('file://' + html); await p.evaluate(() => document.fonts.ready);
  await p.evaluate(() => { document.documentElement.style.background = 'transparent'; document.body.style.background = 'transparent'; });
  for (const [i, o] of spec.entries()) {
    await p.evaluate(o => {
      g.setTransform(1, 0, 0, 1, 0, 0); g.clearRect(0, 0, W, H); g.globalAlpha = 1;
      if (o.kind === 'card') {
        // frosted card in the top-left (also hides the debug text there)
        const w = o.w || 900, h = 230;
        g.save(); g.shadowColor = 'rgba(0,0,0,.5)'; g.shadowBlur = 40;
        g.beginPath(); g.moveTo(0, 0); g.lineTo(w, 0); g.lineTo(w, h - 36); g.arcTo(w, h, w - 36, h, 36); g.lineTo(0, h); g.closePath();
        const bgr = g.createLinearGradient(0, 0, w, h); bgr.addColorStop(0, 'rgba(10,16,30,.93)'); bgr.addColorStop(1, 'rgba(18,28,52,.9)');
        g.fillStyle = bgr; g.fill(); g.restore();
        g.fillStyle = '#5ad17a'; g.fillRect(0, 0, 10, h);
        if (o.num) { rr(48, 44, 86, 56, 14); g.fillStyle = '#5ad17a'; g.fill(); text(o.num, 91, 73, 32, '#08170d', 'center', 'bold'); }
        gradText(o.title, o.num ? 156 : 48, 74, 64);
        text(o.sub, 50, 150, 34, '#cfdbee');
        if (o.sub2) text(o.sub2, 50, 198, 28, '#8fe0a6');
      } else if (o.kind === 'title') {
        const rg = g.createRadialGradient(W / 2, H / 2, 100, W / 2, H / 2, 1000);
        rg.addColorStop(0, 'rgba(6,10,20,.72)'); rg.addColorStop(1, 'rgba(6,10,20,.25)');
        g.fillStyle = rg; g.fillRect(0, 0, W, H);
        grassIcon(W / 2 - 300, 430, 90);
        gradText('TechKi', W / 2 + 50, 440, 200, 'center');
        text('Minecraft 基岩版 · 安卓  结构投影与技术辅助模组', W / 2, 600, 48, '#d9f1ff', 'center');
        text('LeviLauncher 加载 · 基岩版 1.26.66 · 安卓 64 位', W / 2, 670, 32, '#9fb3d1', 'center');
      } else if (o.kind === 'outro') {
        g.fillStyle = 'rgba(6,10,20,.8)'; g.fillRect(0, 0, W, H);
        grassIcon(W / 2 - 280, 250, 80);
        gradText('TechKi', W / 2 + 40, 258, 170, 'center');
        const rows = [['下载', 'github.com/limdeyi1233-wq/TechKi'], ['安装', '下载 .levipack，在 LeviLauncher 里导入'], ['支持', 'Minecraft 基岩版 1.26.66 · 安卓 64 位']];
        rows.forEach(([k, v], i) => { const y = 470 + i * 110; rr(W / 2 - 620, y - 44, 1240, 88, 24); g.fillStyle = 'rgba(255,255,255,.08)'; g.fill(); text(k, W / 2 - 575, y, 36, '#5ad17a', 'left', 'bold'); text(v, W / 2 - 410, y, 38, '#eef3fb'); });
        text('非官方社区项目，与 Mojang、Microsoft、LeviMC 无关', W / 2, 930, 26, '#8193b0', 'center');
      }
    }, o);
    await p.screenshot({ path: `${outDir}/ov${i}.png`, omitBackground: true });
  }
  await b.close();
})();
