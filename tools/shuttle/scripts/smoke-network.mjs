// Network mode (opt-in: scripts/smoke-all.sh --with network launches with --shuttle-listen=0.0.0.0): the LAN address
// needs the access token. Usage: node scripts/smoke-network.mjs <port> <userDataDir> [lanIp]
import { execSync } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import { INIT, args, check, fail, finish, http, port, rpc, waitFor } from './lib/smoke.mjs';

const [udd, lanArg] = args;
if (!udd) { console.error('usage: smoke-network.mjs <port> <userDataDir> [lanIp]'); process.exit(2); }
let lan = lanArg;
try { lan ||= execSync("ipconfig getifaddr en0 2>/dev/null || hostname -I | awk '{print $1}'").toString().trim(); } catch {}
if (!lan) await fail('no LAN address (pass lanIp)');
const file = path.join(udd, 'ShuttleAccessToken');
await waitFor(() => fs.existsSync(file), 15000);
const token = fs.readFileSync(file, 'utf8').trim(), url = `http://${lan}:${port}`;
const status = async (headers) => [(await http('GET', { url, path: '/json/version', headers })).status, (await rpc('initialize', INIT, headers, url)).status].join(' ');
const none = await status({}), wrong = await status({ Authorization: `Bearer ${'x'.repeat(token.length)}` }), right = await status({ Authorization: `Bearer ${token}` });
check('LAN without the token: 401 (CDP and MCP)', none === '401 401', none);
check('LAN with a wrong token: 401', wrong === '401 401', wrong);
check('LAN with the token: works', token.length > 0 && right === '200 200', right);
await finish();
