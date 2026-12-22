// Local rendering smoke test. Scripts are removed and all network requests are blocked.
import { chromium } from '@playwright/test';
import { readFile } from 'node:fs/promises';
import assert from 'node:assert/strict';
import path from 'node:path';

const root = path.resolve('public');
const pages = ['index.html', 'admin.html', 'enseignant.html', 'parent.html'];
const browser = await chromium.launch({ headless: true });
try {
  const page = await browser.newPage();
  await page.route('**/*', route => route.abort());
  const css = await Promise.all(['styles.css', 'admin.css', 'admin-extra.css']
    .map(file => readFile(path.join(root, file), 'utf8')));
  for (const file of pages) {
    const html = (await readFile(path.join(root, file), 'utf8'))
      .replace(/<script\b[^>]*>[\s\S]*?<\/script>/gi, '')
      .replace(/<link\b[^>]*>/gi, '');
    for (const width of [390, 1365]) {
      await page.setViewportSize({ width, height: 900 });
      await page.setContent(html.replace('</head>', `<style>${css.join('\n')}</style></head>`));
      assert.ok(await page.locator('body').innerText(), `${file} has no visible content`);
      const pageWidth = await page.evaluate(() => document.documentElement.scrollWidth);
      assert.ok(pageWidth <= width + 1, `${file} overflows at ${width}px (${pageWidth}px)`);
      console.log(`PASS ${file} at ${width}px`);
    }
  }
} finally {
  await browser.close();
}
