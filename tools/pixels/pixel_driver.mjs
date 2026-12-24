// SPDX-License-Identifier: LGPL-3.0-only
//
// Copyright (C) 2026 Corey Pennycuff
//
// This file is part of Ghoti.io Layout Paint.
//
// Ghoti.io Layout Paint is free software: you can redistribute it and/or modify it
// under the terms of the GNU Lesser General Public License version 3 as
// published by the Free Software Foundation.
//
// Ghoti.io Layout Paint is distributed in the hope that it will be useful, but
// WITHOUT ANY WARRANTY; without even the implied warranty of MERCHANTABILITY
// or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU Lesser General Public
// License for more details.
//
// You should have received a copy of the GNU Lesser General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.

// The screenshot driver of the pixel corpus (PROBES.md), run inside the pinned browser image by record.py.
//
//   pixel_driver.mjs chromium|firefox CASES_DIR FONTS_DIR IMAGES_DIR --config JSON FILE=FAMILY... =FAMILY...
//   pixel_driver.mjs selftest
//
// Case names (one JSON object a line: {"case": name, "viewport": [w, h], "dpr": d}) are read on standard input; one
// answer a line is written to standard output, after a header line that starts with `#`. A line with `"boxes": true` is also
// answered the client rectangles of every element that has an id, `[[id, [x, y, w, h]...]...]` in CSS px. A line with
// `"print": true` is printed on pages of the viewport's size, with the margins of half an inch that web-platform-tests give a print
// reftest, and its answer has the PDF (`pdf`, base64) in place of pictures. Its @page rules may change both.
// `"supports": [[property, value]...]` is answered with what CSS.supports() says of each.
//
// CASES_DIR is served at /cases/, exactly the files of FONTS_DIR named on the command line at /fonts/ (each a font
// with the family its faces must have, or a style sheet with none; `=FAMILY` allows a family that a page joins of such files), and the PNG, JPEG and SVG files of IMAGES_DIR at
// /images/, on a loopback port; anything else is a 404. The config is {"flags": [...], "prefs": {...}, "reps": N,
// "ratio": R}: the extra command-line arguments of the browser, the extra preferences of Firefox, how many times each
// case is photographed, and the device pixel ratio the browser runs at. The ratio is the browser's own, set the way
// a display sets it (`--force-device-scale-factor` for Chromium, `layout.css.devPixelsPerPx` for Firefox), never
// BiDi's `devicePixelRatio` override: Chromium's override leaves layout in CSS pixels and snaps there (a box at
// 10.3px lands on a different device pixel than on a display of that ratio), so a picture made with it is not what
// anyone sees. A session therefore serves the cases of one ratio, and a case that asks for another is an error.
//
// For each case the viewport is set through WebDriver BiDi
// (`browsingContext.setViewport`), the page is loaded afresh, every face the document declares is loaded (a face that is not
// loaded, or of a family that is not pinned, is an error: the picture would be of a fallback font), the declared
// scroll positions are applied, two animation frames pass, and `browsingContext.captureScreenshot` takes the viewport.
// The size of the PNG must be the viewport times the ratio, rounded as the browser rounds it, and is checked against
// both the IHDR and the driver's own arithmetic. Each answer carries the PNGs, base64, one per repetition; the
// caller compares them. The network is off; nothing but the browser's loopback connection to this server is used.

import { spawn } from 'node:child_process';
import { readFileSync, existsSync, statSync } from 'node:fs';
import { createServer } from 'node:http';
import { createRequire } from 'node:module';
import { createInterface } from 'node:readline';
import { join, normalize } from 'node:path';

const require = createRequire('/opt/browsers/package.json');
const WebSocket = require('ws');

const TIMEOUT_MS = 60000;
const NAME = /^[a-z0-9][a-z0-9-]*$/;

// Chromium opens its headless window in device px, which at a ratio of 3 or more is too few CSS px for the browser: it
// refuses the viewport that is then asked for. A size in CSS px is enough; the viewport is still the case's.
function windowFlags(ratio) {
  return ratio >= 3 ? ['--window-size=800,600'] : [];
}

export function engines(config) {
  const ratio = config.ratio === undefined ? 1 : config.ratio;
  return {
    chromium: {
      driver: ['/opt/chromedriver/chromedriver', ['--port=9515', '--allowed-ips=127.0.0.1']],
      port: 9515,
      capabilities: {
        browserName: 'chrome',
        webSocketUrl: true,
        'goog:chromeOptions': {
          binary: '/opt/chrome/chrome',
          args: ['--headless=new', '--no-sandbox', '--disable-gpu', '--disable-dev-shm-usage', '--no-first-run',
            '--disable-extensions', '--disable-background-networking', '--disable-component-update', '--disable-sync',
            '--enable-blink-features=CSSGridLanesLayout',
            '--no-proxy-server', '--host-resolver-rules=MAP * ~NOTFOUND, EXCLUDE 127.0.0.1', '--mute-audio']
            .concat([`--force-device-scale-factor=${ratio}`], windowFlags(ratio), config.flags),
        },
      },
    },
    firefox: {
      driver: ['/opt/geckodriver/geckodriver', ['--port=4444', '--host=127.0.0.1', '--binary=/opt/firefox/firefox']],
      port: 4444,
      capabilities: {
        browserName: 'firefox',
        webSocketUrl: true,
        'moz:firefoxOptions': {
          binary: '/opt/firefox/firefox',
          args: ['-headless'].concat(config.flags),
          prefs: Object.assign({
            'app.update.auto': false,
            'app.update.enabled': false,
            'datareporting.policy.dataSubmissionEnabled': false,
            'browser.shell.checkDefaultBrowser': false,
            'network.proxy.type': 1,
            'network.proxy.http': '127.0.0.1',
            'network.proxy.http_port': 9,
            'network.proxy.ssl': '127.0.0.1',
            'network.proxy.ssl_port': 9,
            'remote.log.level': 'Fatal',
            'layout.css.devPixelsPerPx': String(ratio),
            'layout.css.display-grid-lanes.enabled': true,
          }, config.prefs),
        },
      },
    },
  };
}

function fail(message) {
  process.stderr.write(`pixel-driver: ${message}\n`);
  process.exit(2);
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

const FONT_TYPES = { css: 'text/css', ttf: 'font/ttf', otf: 'font/otf', woff2: 'font/woff2' };
const IMAGE_TYPES = { png: 'image/png', jpg: 'image/jpeg', svg: 'image/svg+xml' };
const IMAGE_NAME = /^[a-z0-9][a-z0-9-]*\.(png|jpg|svg)$/;

export function serve(cases, fonts, images, files) {
  const FONT_FILES = {};
  for (const name of Object.keys(files)) {
    FONT_FILES['/fonts/' + name] = FONT_TYPES[name.split('.').pop()];
  }
  const server = createServer((req, res) => {
    const path = decodeURIComponent((req.url || '/').split('?')[0].split('#')[0]);
    let file = null;
    let type = null;
    if (FONT_FILES[path]) {
      file = join(fonts, path.slice('/fonts/'.length));
      type = FONT_FILES[path];
    } else if (path.startsWith('/images/') && IMAGE_NAME.test(path.slice(8))) {
      file = join(images, path.slice(8));
      type = IMAGE_TYPES[path.split('.').pop()];
    } else if (path.startsWith('/cases/') && path.endsWith('.html') && NAME.test(path.slice(7, -5))) {
      file = normalize(join(cases, path.slice(7)));
      type = 'text/html; charset=utf-8';
    }
    if (!file || !existsSync(file) || !statSync(file).isFile()) {
      res.writeHead(404, { 'content-type': 'text/plain' });
      res.end('not found');
      return;
    }
    res.writeHead(200, { 'content-type': type });
    res.end(readFileSync(file));
  });
  return new Promise((resolve) => server.listen(0, '127.0.0.1', () => resolve(server)));
}

async function http(port, method, path, body) {
  const response = await fetch(`http://127.0.0.1:${port}${path}`, {
    method,
    headers: { 'content-type': 'application/json' },
    body: body === undefined ? undefined : JSON.stringify(body),
    signal: AbortSignal.timeout(TIMEOUT_MS),
  });
  const text = await response.text();
  let json;
  try {
    json = JSON.parse(text);
  } catch {
    throw new Error(`${method} ${path}: ${response.status} ${text.slice(0, 200)}`);
  }
  if (!response.ok) {
    throw new Error(`${method} ${path}: ${response.status} ${JSON.stringify(json).slice(0, 300)}`);
  }
  return json.value;
}

export class Session {
  constructor(spec) {
    this.spec = spec;
    this.child = null;
    this.ws = null;
    this.id = null;
    this.next = 1;
    this.pending = new Map();
    this.context = null;
  }

  async start() {
    const [binary, args] = this.spec.driver;
    this.child = spawn(binary, args, { stdio: ['ignore', 'ignore', 'ignore'] });
    this.child.on('error', (e) => fail(`${binary}: ${e.message}`));
    let ready = false;
    for (let i = 0; i < 100 && !ready; i++) {
      try {
        await http(this.spec.port, 'GET', '/status');
        ready = true;
      } catch {
        await sleep(100);
      }
    }
    if (!ready) {
      fail(`${binary} did not answer on port ${this.spec.port}`);
    }
    const value = await http(this.spec.port, 'POST', '/session', { capabilities: { alwaysMatch: this.spec.capabilities } });
    this.id = value.sessionId;
    this.browserVersion = value.capabilities.browserVersion;
    const url = value.capabilities.webSocketUrl;
    if (!url) {
      fail('the session has no BiDi socket (webSocketUrl)');
    }
    this.ws = new WebSocket(url);
    await new Promise((resolve, reject) => {
      this.ws.once('open', resolve);
      this.ws.once('error', reject);
    });
    this.ws.on('message', (data) => {
      let message;
      try {
        message = JSON.parse(data.toString());
      } catch {
        return;
      }
      const waiter = this.pending.get(message.id);
      if (waiter) {
        this.pending.delete(message.id);
        waiter(message);
      }
    });
    const tree = await this.send('browsingContext.getTree', {});
    this.context = tree.contexts[0].context;
  }

  send(method, params) {
    const id = this.next++;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`${method}: no answer in ${TIMEOUT_MS} ms`));
      }, TIMEOUT_MS);
      this.pending.set(id, (message) => {
        clearTimeout(timer);
        if (message.type === 'error') {
          reject(new Error(`${method}: ${message.error}: ${message.message}`));
        } else {
          resolve(message.result);
        }
      });
      this.ws.send(JSON.stringify({ id, method, params }));
    });
  }

  async call(declaration) {
    const result = await this.send('script.callFunction', {
      functionDeclaration: declaration,
      arguments: [],
      awaitPromise: true,
      target: { context: this.context },
      resultOwnership: 'none',
    });
    if (result.type === 'exception') {
      throw new Error(`script: ${JSON.stringify(result.exceptionDetails).slice(0, 300)}`);
    }
    return result.result.value;
  }

  // Chromium only: a Chrome DevTools Protocol command through chromedriver's passthrough (probes use it to emulate media).
  async cdp(cmd, params) {
    return http(this.spec.port, 'POST', `/session/${this.id}/goog/cdp/execute`, { cmd, params });
  }

  async stop() {
    try {
      this.ws && this.ws.close();
    } catch { /* closing */ }
    try {
      this.id && await http(this.spec.port, 'DELETE', `/session/${this.id}`);
    } catch { /* the browser may already be gone */ }
    if (this.child) {
      this.child.kill('SIGKILL');
      await new Promise((resolve) => this.child.once('exit', resolve));
    }
  }
}

// Runs in the page once it has loaded: every declared face is loaded and waited for, the declared scroll positions are
// applied, and two animation frames pass. Answers the faces as [family, status] pairs, so that the caller can refuse
// a recording set in a fallback font.
const SETUP = `async function () {
  void document.documentElement.offsetWidth;
  const loads = [];
  document.fonts.forEach(function (f) { loads.push(f.load().catch(function () { return null; })); });
  await Promise.all(loads);
  await document.fonts.ready;
  const declared = function (name) {
    return Array.from(document.querySelectorAll('meta[name="' + name + '"]'), function (m) { return m.content; });
  };
  for (const content of declared('top-layer')) {
    const m = /^(modal|popover) (\\S+)$/.exec(content);
    const shown = m ? document.getElementById(m[2]) : null;
    if (!shown) {
      throw new Error('not a top-layer declaration: ' + content);
    }
    if (m[1] === 'modal') {
      shown.showModal();
    } else {
      shown.showPopover();
    }
  }
  // Highlights: a selection is the document's selection; a custom highlight is registered with the CSS Custom Highlight API. The
  // ranges are of the first text child of the element the declaration names, in UTF-16 code units. Other kinds are not shown.
  const named = new Map();
  for (const content of declared('highlight')) {
    const parts = content.split(' ');
    const custom = parts[0] === 'custom';
    const id = custom ? parts[3] : parts[1];
    const from = Number(custom ? parts[4] : parts[2]);
    const to = Number(custom ? parts[5] : parts[3]);
    const owner = document.getElementById(id);
    const text = owner && owner.firstChild;
    // A replaced element has no text: the range is around the element itself, and the offsets are 0 and 1.
    const whole = owner && owner.localName === 'img';
    if (!whole && (!text || text.nodeType !== 3)) {
      throw new Error('not a highlight declaration: ' + content);
    }
    const range = new Range();
    if (whole) {
      range.selectNode(owner);
    } else {
      range.setStart(text, from);
      range.setEnd(text, to);
    }
    if (custom) {
      let h = named.get(parts[1]);
      if (!h) {
        h = new Highlight();
        h.priority = Number(parts[2]);
        named.set(parts[1], h);
        CSS.highlights.set(parts[1], h);
      }
      h.add(range);
    } else if (parts[0] === 'selection') {
      const selection = window.getSelection();
      selection.removeAllRanges();
      selection.addRange(range);
    } else {
      throw new Error('a browser cannot be made to show: ' + content);
    }
  }
  for (const content of declared('scroll')) {
    const m = /^(\\S+) (-?[0-9]+) (-?[0-9]+)$/.exec(content);
    if (!m) {
      throw new Error('not a scroll declaration: ' + content);
    }
    const to = m[1] === '(viewport)' ? window : document.getElementById(m[1]);
    if (!to) {
      throw new Error('no element with the id ' + m[1]);
    }
    to.scrollTo({ left: Number(m[2]), top: Number(m[3]), behavior: 'instant' });
  }
  await new Promise(function (r) { requestAnimationFrame(function () { requestAnimationFrame(r); }); });
  const faces = [];
  document.fonts.forEach(function (f) { faces.push([String(f.family).replace(/["']/g, ''), f.status]); });
  return JSON.stringify({ faces: faces, fails: declared('font-fails'), dpr: window.devicePixelRatio, w: window.innerWidth, h: window.innerHeight });
}`;

// The width and height in a PNG's IHDR, or null when the bytes are not a PNG with one first.
export function pngSize(bytes) {
  const sig = [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];
  if (bytes.length < 24 || sig.some((b, i) => bytes[i] !== b) || bytes.toString('latin1', 12, 16) !== 'IHDR') {
    return null;
  }
  return [bytes.readUInt32BE(16), bytes.readUInt32BE(20)];
}

// Runs in the page: the client rectangles of every element that has an id, in the document's order.
const BOXES = `function () {
  return JSON.stringify(Array.from(document.querySelectorAll('[id]'), function (e) {
    return [e.id].concat(Array.from(e.getClientRects(), function (r) { return [r.x, r.y, r.width, r.height]; }));
  }));
}`;

const PRINT_MARGIN = 48;

async function print(session, view) {
  const cm = (px) => px * 2.54 / 96;
  const margin = cm(PRINT_MARGIN);
  const printed = await session.send('browsingContext.print', {
    context: session.context,
    background: true,
    shrinkToFit: false,
    page: { width: cm(view[0]), height: cm(view[1]) },
    margin: { top: margin, right: margin, bottom: margin, left: margin },
  });
  return printed.data;
}

async function open(session, url, view, dpr, families) {
  await session.send('browsingContext.setViewport', {
    context: session.context,
    viewport: { width: view[0], height: view[1] },
  });
  await session.send('browsingContext.navigate', { context: session.context, url, wait: 'complete' });
  const state = JSON.parse(await session.call(SETUP));
  for (const [family, status] of state.faces) {
    if (state.fails.includes(family)) {
      if (status !== 'error') {
        throw new Error(`the face ${family}, declared to fail, is ${status}`);
      }
      continue;
    }
    if (status !== 'loaded') {
      throw new Error(`the face ${family} is ${status}: the picture would be of a fallback font`);
    }
    if (!families.has(family)) {
      throw new Error(`the face ${family} is not a pinned family`);
    }
  }
  if (Math.abs(state.dpr - dpr) > 1e-9) {
    throw new Error(`the page reports a device pixel ratio of ${state.dpr}, not ${dpr}`);
  }
}

async function shoot(session, url, view, dpr, families) {
  await open(session, url, view, dpr, families);
  const shot = await session.send('browsingContext.captureScreenshot', {
    context: session.context,
    origin: 'viewport',
    format: { type: 'image/png' },
  });
  const bytes = Buffer.from(shot.data, 'base64');
  const size = pngSize(bytes);
  if (!size) {
    throw new Error('the screenshot is not a PNG');
  }
  // The pinned browsers round a half device pixel differently (101 px at 1.5 is 152 in one and 151 in the other), so a
  // case's viewport is whole device pixels at its ratio; pixcase.py refuses one that is not.
  const want = [Math.round(view[0] * dpr), Math.round(view[1] * dpr)];
  if (size[0] !== want[0] || size[1] !== want[1]) {
    throw new Error(`the screenshot is ${size[0]}x${size[1]}; ${view[0]}x${view[1]} at ${dpr} is ${want[0]}x${want[1]}`);
  }
  return shot.data;
}

function selftest() {
  const png = Buffer.alloc(33);
  Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]).copy(png);
  png.writeUInt32BE(13, 8);
  png.write('IHDR', 12, 'latin1');
  png.writeUInt32BE(200, 16);
  png.writeUInt32BE(100, 20);
  const good = pngSize(png);
  if (!good || good[0] !== 200 || good[1] !== 100) {
    fail('selftest: a PNG header is misread');
  }
  const bad = Buffer.from(png);
  bad[1] = 0x51;
  if (pngSize(bad) !== null || pngSize(Buffer.alloc(3)) !== null) {
    fail('selftest: a non-PNG is accepted');
  }
  const named = Buffer.from(png);
  named.write('IDAT', 12, 'latin1');
  if (pngSize(named) !== null) {
    fail('selftest: a PNG with another first chunk is accepted');
  }
  const window = (ratio) => engines({ flags: [], prefs: {}, reps: 1, ratio }).chromium.capabilities['goog:chromeOptions'].args
    .filter((a) => a.startsWith('--window-size=')).join();
  if (window(1) !== '' || window(2.25) !== '' || window(3) !== '--window-size=800,600') {
    fail('selftest: the window size is not given from a ratio of 3 on, and only there');
  }
  const e = engines({ flags: ['--x'], prefs: { a: 1 }, reps: 1, ratio: 1.25 });
  if (!e.chromium.capabilities['goog:chromeOptions'].args.includes('--x') ||
      !e.chromium.capabilities['goog:chromeOptions'].args.includes('--force-device-scale-factor=1.25') ||
      e.firefox.capabilities['moz:firefoxOptions'].prefs.a !== 1 ||
      e.firefox.capabilities['moz:firefoxOptions'].prefs['layout.css.devPixelsPerPx'] !== '1.25') {
    fail('selftest: the config does not reach the browsers');
  }
  process.stdout.write('pixel-driver selftest: ok\n');
}

async function main() {
  const argv = process.argv.slice(2);
  if (argv[0] === 'selftest') {
    selftest();
    return;
  }
  const [engine, casesDir, fontsDir, imagesDir, flag, configText, ...fileArgs] = argv;
  if (!['chromium', 'firefox'].includes(engine) || !casesDir || !fontsDir || !imagesDir || flag !== '--config') {
    fail('usage: pixel_driver.mjs chromium|firefox CASES FONTS IMAGES --config JSON FILE=FAMILY... | selftest');
  }
  const config = JSON.parse(configText);
  if (!Array.isArray(config.flags) || typeof config.prefs !== 'object' || !(config.reps >= 1) || !(config.ratio > 0) ||
      (config.media !== undefined && !Array.isArray(config.media))) {
    fail('the config needs flags, prefs, reps and a positive ratio');
  }
  const files = {};
  const families = new Set();
  for (const arg of fileArgs) {
    const at = arg.indexOf('=');
    if (at > 0) {
      files[arg.slice(0, at)] = arg.slice(at + 1);
    }
    if (arg.slice(at + 1)) {
      families.add(arg.slice(at + 1));
    }
  }
  const server = await serve(casesDir, fontsDir, imagesDir, files);
  const port = server.address().port;
  const session = new Session(engines(config)[engine]);
  await session.start();
  if (config.media && config.media.length) {
    // Chromium: the emulated media features of the mode (forced colors, the scheme preference), for every page of the session.
    await session.cdp('Emulation.setEmulatedMedia', { features: config.media });
  }
  process.stdout.write('#' + JSON.stringify({ engine, browser: session.browserVersion, reps: config.reps, ratio: config.ratio }) + '\n');
  const lines = createInterface({ input: process.stdin });
  for await (const line of lines) {
    if (!line.trim()) {
      continue;
    }
    const want = JSON.parse(line);
    const answer = { case: want.case };
    try {
      if (!NAME.test(want.case)) {
        throw new Error('not a case name');
      }
      if (want.dpr !== config.ratio) {
        throw new Error(`the case asks for a ratio of ${want.dpr}; this session runs at ${config.ratio}`);
      }
      const url = `http://127.0.0.1:${port}/cases/${want.case}.html`;
      if (want.print) {
        await open(session, url, want.viewport, want.dpr, families);
        answer.pdf = await print(session, want.viewport);
      } else {
        answer.png = [];
        for (let i = 0; i < config.reps; i++) {
          answer.png.push(await shoot(session, url, want.viewport, want.dpr, families));
        }
      }
      if (want.supports) {
        answer.supports = JSON.parse(await session.call(`function () {
          return JSON.stringify(${JSON.stringify(want.supports)}.map(function (d) { return CSS.supports(d[0], d[1]); }));
        }`));
      }
      if (want.boxes) {
        answer.boxes = JSON.parse(await session.call(BOXES));
      }
    } catch (e) {
      delete answer.png;
      delete answer.pdf;
      answer.error = String(e.message || e);
    }
    process.stdout.write(JSON.stringify(answer) + '\n');
  }
  await session.stop();
  server.close();
}

if (process.argv[1] && process.argv[1].endsWith('pixel_driver.mjs')) {
  main().catch((e) => fail(String(e.stack || e)));
}
