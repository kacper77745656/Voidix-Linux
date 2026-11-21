// Looks at a running Chromium through its debugging port (tests/chromium/run.sh). Prints one line per finding.
const { chromium } = require('playwright');
const port = process.argv[2] || '9222';
const page_url = process.argv[3];

async function deepText(page) {
  return page.evaluate(() => {
    const out = [];
    const walk = (n) => {
      if (n.nodeType === 3) { out.push(n.textContent); return; }
      if (n.shadowRoot) walk(n.shadowRoot);
      for (const c of n.childNodes) walk(c);
    };
    walk(document.documentElement);
    return out.join(' ').replace(/\s+/g, ' ');
  });
}

(async () => {
  const b = await chromium.connectOverCDP('http://127.0.0.1:' + port);
  const cdp = await b.newBrowserCDPSession();
  const { targetInfos } = await cdp.send('Target.getTargets');
  const sw = targetInfos.filter(t => t.type === 'service_worker' && t.url.startsWith('chrome-extension://'));
  console.log('extension-workers: ' + sw.map(t => t.url).join(' '));
  const ctx = b.contexts()[0];
  const p = await ctx.newPage();
  await p.goto('chrome://policy');
  await p.waitForTimeout(1500);
  const pol = await deepText(p);
  console.log('policy-page: ' + pol.slice(0, 30000));
  await p.goto('chrome://extensions');
  await p.waitForTimeout(1500);
  const ex = await deepText(p);
  console.log('extensions-page: ' + (ex.match(/uBlock Origin Lite[^]{0,200}/) || ['none'])[0]);
  await p.goto('chrome://settings/searchEngines');
  await p.waitForTimeout(1500);
  const se = await deepText(p);
  console.log('search-engines: ' + (se.match(/DuckDuckGo \(no JavaScript\)[^]{0,120}/) || ['none'])[0]);
  if (page_url) {
    await p.emulateMedia({ colorScheme: null });   // Playwright says "light" to pages unless told not to
    await p.goto(page_url);
    await p.waitForFunction(() => document.getElementById('out').textContent !== 'waiting', null, { timeout: 15000 }).catch(() => {});
    console.log('page: ' + await p.textContent('#out'));
    await p.goto(page_url + '?second');
    await p.waitForTimeout(500);
  }
  await p.goto('chrome://sandbox');
  await p.waitForTimeout(1000);
  console.log('sandbox-page: ' + (await deepText(p)).slice(0, 1500));
  await p.goto('chrome://history');
  await p.waitForTimeout(1500);
  console.log('history-page: ' + (await deepText(p)).slice(0, 400));
  await p.close();
  await b.close();
})().catch(e => { console.log('cdp-error: ' + e); process.exit(1); });
