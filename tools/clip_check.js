// Finds dashboard text that is cut off at the top or bottom by a box with overflow hidden.
//
// "Checking sync" lost its descenders on Windows. The page asks for Segoe UI and SF, which
// this machine does not have, and its own fonts are lower, so a screenshot here never shows the cut. The check is run
// with a font that has Segoe UI's vertical metrics (ascent 1.079 em, descent 0.251 em, set with ascent-override on
// DejaVu Sans), which is the tallest of the fonts the page asks for.
//
// Usage: python3 tools/mock_server.py 8980 &   then   node tools/clip_check.js [port]
// Prints every clipped text with the view and the pixels it sticks out, or "no clipped text". Needs Playwright.
const {chromium} = require('playwright');
const port = process.argv[2] || 8980;
const TALL = '@font-face{font-family:SegoeM;src:local("DejaVu Sans");ascent-override:107.9%;descent-override:25.1%;line-gap-override:0%}' +
  '@font-face{font-family:SegoeM;font-weight:600 900;src:local("DejaVu Sans Bold");ascent-override:107.9%;descent-override:25.1%;line-gap-override:0%}' +
  ':root,:root[data-theme]{--sans:"SegoeM",sans-serif !important}';
const VIEWS = [['now', "show('now','now')"], ['files', "show('files','files')"],
  ['file', "(async()=>{show('files','files');await new Promise(r=>setTimeout(r,800));document.querySelector('.fr[data-s]').click()})()"], ['settings', "show('settings','settings')"],
  ['advanced', "show('adv','settings');$('rv1').open=true"], ['style', "show('sLook','settings')"], ['timing', "show('now','now');$('clkBtn').click()"],
  ['subtitles', "show('now','now');sheetOpen('srcSheet')"], ['playback', "show('sPlay','settings')"],
  ['remote setup', "show('sRem','settings')"], ['network', "show('sNet','settings')"],
  ['record', "show('files','files');sheetOpen('recSheet')"], ['tv', "show('now','now');sheetOpen('tvSheet')"]];
(async () => {
  const b = await chromium.launch(); const out = [];
  for (const tall of [false, true]) for (const vp of [{width: 390, height: 844}, {width: 1280, height: 900}]) {
    const ctx = await b.newContext({viewport: vp}); const p = await ctx.newPage();
    await p.goto('http://127.0.0.1:' + port + '/'); await p.waitForTimeout(1500);
    if (tall) {
      await p.addStyleTag({content: TALL});
      // without DejaVu Sans the stand-in falls back to a lower font and nothing would be tested: stop then
      const h = await p.evaluate(() => { const e = document.createElement('span'); e.style.cssText = 'font:100px SegoeM;line-height:normal';
        e.textContent = 'Hg'; document.body.appendChild(e); const r = document.createRange(); r.selectNodeContents(e);
        const v = r.getBoundingClientRect().height; e.remove(); return v });
      if (Math.abs(h - 133) > 3) { console.log('the Segoe UI stand-in did not load (text height ' + h + ' px, not 133): DejaVu Sans missing?'); process.exit(2) }
    }
    for (const [name, js] of VIEWS) {
      try { await p.evaluate(js) } catch (e) { out.push(name + ': could not be opened (' + e.message.split('\n')[0] + ')'); continue }
      await p.waitForTimeout(600);
      const found = await p.evaluate(() => {
        const res = [];
        for (const e of document.querySelectorAll('body *')) {
          const cs = getComputedStyle(e);
          if (cs.overflowY != 'hidden' && cs.overflowY != 'clip') continue;
          if (!e.offsetParent && cs.position != 'fixed') continue;
          const box = e.getBoundingClientRect(); if (box.height < 4) continue;
          const w = document.createTreeWalker(e, NodeFilter.SHOW_TEXT); let t;
          while ((t = w.nextNode())) {
            if (!t.textContent.trim()) continue;
            const r = document.createRange(); r.selectNodeContents(t);
            for (const q of r.getClientRects()) {        // the text's own height from the font, whatever the line-height
              if (q.width < 1) continue;
              const over = Math.max(box.top - q.top, q.bottom - box.bottom);
              if (over > 0.5 && q.bottom > box.top && q.top < box.bottom)
                res.push((e.id || e.tagName + '.' + e.className) + ' "' + t.textContent.trim().slice(0, 30) + '" ' + over.toFixed(1) + ' px');
            }
          }
        }
        return [...new Set(res)];
      });
      found.forEach(x => out.push((tall ? 'Segoe UI height' : 'own fonts') + ', ' + vp.width + ' px, ' + name + ': ' + x));
    }
    await ctx.close();
  }
  console.log(out.length ? out.join('\n') : 'no clipped text'); await b.close();
})();
