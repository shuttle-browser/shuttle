// macOS startup window (fork commit 92): node scripts/test-launch-window.mjs <Shuttle.app>
// A person's launch (`open`, a terminal) opens chrome://agents; a program's launch stays windowless.
// Opens visible windows for a few seconds. Every case has its own temporary profile; a running Shuttle is not touched.
import { spawn, spawnSync } from 'node:child_process';
import fs from 'node:fs';
import http from 'node:http';
import os from 'node:os';
import path from 'node:path';

const app = path.resolve(process.argv[2] ?? '');
const bin = path.join(app, 'Contents/MacOS', path.basename(app, '.app'));
if (process.platform !== 'darwin' || !fs.existsSync(bin)) { console.error('usage (macOS): test-launch-window.mjs <Shuttle.app>'); process.exit(2); }
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const site = http.createServer((_, res) => { res.setHeader('content-type', 'text/html'); res.end('<title>link</title>'); });
await new Promise((r) => site.listen(0, '127.0.0.1', r));
const link = `http://127.0.0.1:${site.address().port}/link`;

const open = (flags, extra = [], urls = []) => (args) => spawn('open', [...flags, '-n', '-a', app, ...urls, '--args', ...args, ...extra], { stdio: 'ignore' });
const direct = (...extra) => (args) => spawn(bin, [...args, ...extra], { stdio: 'ignore' });
const terminal = (args) => spawn('script', ['-q', '/dev/null', bin, ...args], { stdio: ['ignore', 'ignore', 'ignore'] });
const AGENTS = 'chrome://agents/';
const cases = [
  ['open', open([]), [AGENTS]],
  ['open in the background', open(['-g']), [AGENTS]],
  ['terminal', terminal, [AGENTS]],
  ['open with a link', open([], [], [link]), [AGENTS, link]],
  ['open --no-startup-window', open([], ['--no-startup-window']), []],
  ['open --headless', open([], ['--headless']), []],
  ['started by a program', direct(), []],
];

const pids = (prof) => spawnSync('ps', ['-axo', 'pid=,args=']).stdout.toString().split('\n')
  .filter((l) => l.includes(`user-data-dir=${prof}`)).map((l) => parseInt(l, 10));

async function run([name, launch, want]) {
  const prof = fs.mkdtempSync(path.join(os.tmpdir(), 'launch-window-'));
  let got = 'did not start';
  try {
    launch([`--user-data-dir=${prof}`, '--no-first-run', '--no-default-browser-check', '--use-mock-keychain',
      '--remote-debugging-port=0', '--shuttle-disable-update-check']);
    let port;
    for (let i = 0; i < 80 && !port; i++) {
      await sleep(250);
      try { port = parseInt(fs.readFileSync(path.join(prof, 'DevToolsActivePort'), 'utf8'), 10); } catch { /* not yet */ }
    }
    if (port) {
      await sleep(4000); // A window that must not open needs time to show up.
      const list = await (await fetch(`http://127.0.0.1:${port}/json/list`)).json();
      got = list.filter((t) => t.type === 'page').map((t) => t.url).sort();
    }
  } catch (e) { got = String(e); } finally {
    for (let i = 0; i < 20 && pids(prof).length; i++) {
      for (const pid of pids(prof)) { try { process.kill(pid, 'SIGKILL'); } catch { /* gone */ } }
      await sleep(100);
    }
    fs.rmSync(prof, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
  const ok = JSON.stringify(got) === JSON.stringify([...want].sort());
  console.log(`${ok ? 'PASS' : 'FAIL'} ${name}: ${JSON.stringify(got)}${ok ? '' : `, expected ${JSON.stringify(want)}`}`);
  return ok;
}

const results = [];
for (let i = 0; i < cases.length; i += 4) results.push(...await Promise.all(cases.slice(i, i + 4).map(run)));
site.closeAllConnections();
site.close();
const failed = results.filter((ok) => !ok).length;
console.log(failed ? `${failed} FAILED` : 'ALL OK');
process.exit(failed ? 1 : 0);
