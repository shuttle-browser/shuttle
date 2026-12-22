// Smoke for WebMCP (forks 89/90): document.modelContext is on by default, webmcp-tools lists a page's tools and
// webmcp-call runs them. Local pages only. Usage: node scripts/smoke-webmcp.mjs <port>   (run by scripts/smoke-all.sh)
import http from 'node:http';
import { cdp, check, cleanup, evaluate, finish, gone, mcp, rpc, sleep } from './lib/smoke.mjs';

// The page's tools; ?tag= tells two tabs with the same tools apart. "leave" navigates and never answers.
const PAGE = `<!doctype html><title>webmcp</title><script>
const tag = new URL(location).searchParams.get('tag');
const add = (name, execute, more = {}) => document.modelContext.registerTool({ name, description: name + ' tool', execute, ...more });
add('echo', async (input) => ({ tag, input }), { annotations: { readOnlyHint: true },
  inputSchema: { type: 'object', properties: { text: { type: 'string' } }, required: ['text'] } });
add('boom', async () => { throw new Error('boom message'); });
add('hang', (input, { signal }) => new Promise(() => signal.addEventListener('abort', () => { window.aborted = true; })));
add('leave', () => new Promise(() => { location.href = '/plain'; }));
add('huge', async () => 'x'.repeat(2 * 1024 * 1024));
</script>`;
const FRAME = '<!doctype html><title>frame</title><iframe src="/tools?tag=frame"></iframe>';
const site = http.createServer((req, res) => {
  const { pathname } = new URL(req.url, 'http://x');
  res.setHeader('Content-Type', 'text/html');
  res.end(pathname === '/tools' ? PAGE : pathname === '/frame' ? FRAME : '<!doctype html><title>plain</title>');
});
await new Promise((r) => site.listen(0, '127.0.0.1', r));
cleanup(() => { site.closeAllConnections(); site.close(); });
const origin = `http://127.0.0.1:${site.address().port}`;

// Result of a tool that may fail: {isError, text, data}.
async function call(name, args) {
  const { body } = await rpc('tools/call', { name, arguments: args });
  const r = body?.result;
  if (!r) throw new Error(`${name}: ${JSON.stringify(body?.error ?? body).slice(0, 200)}`);
  return { isError: !!r.isError, text: r.content?.[0]?.text ?? '', data: r.structuredContent };
}
const agent = (await mcp('create-agent', { throwaway: true, name: 'WebMCP smoke' })).id;
cleanup(() => mcp('delete-agent', { id: agent }).catch(gone));
const { sessionId } = await mcp('open-session', { agent });
const open = (path) => mcp('allocate-tab', { sessionId, url: origin + path });
// Polls until the page registered `count` tools (at most 10 s).
async function list(targetId, count) {
  let r;
  for (const end = Date.now() + 10_000; Date.now() < end; await sleep(200)) {
    r = await call('webmcp-tools', { targetId });
    if (!r.isError && r.data.tools.length === count) break;
  }
  return r;
}
const idOf = (r, name) => r.data?.tools?.find((t) => t.name === name)?.toolId;

const a = await open('/tools?tag=a'), b = await open('/tools?tag=b');
const la = await list(a.targetId, 5), lb = await list(b.targetId, 5);
const page = await cdp(a.cdpUrl);
check('document.modelContext on by default', await evaluate(page, undefined, 'typeof document.modelContext') === 'object');
check('webmcp-tools lists the page\'s tools', la.data?.tools?.length === 5, la.isError ? la.text : la.data.tools.map((t) => t.name).join(' '));
const echo = la.data?.tools?.find((t) => t.name === 'echo');
check('tool has description, schema, annotations', echo?.description === 'echo tool' && echo.inputSchema?.required?.[0] === 'text'
  && echo.annotations?.readOnly === true && !('stackTrace' in echo), JSON.stringify(echo));
check('envelope: origin, url, untrusted', la.data?.origin === origin && la.data.url === `${origin}/tools?tag=a` && la.data.untrusted === true && !!la.data.notice);

const ra = await call('webmcp-call', { targetId: a.targetId, toolId: idOf(la, 'echo'), arguments: { text: 'hé "1"' } });
check('webmcp-call passes arguments, returns output', !ra.isError && ra.data.status === 'completed' && ra.data.output?.tag === 'a'
  && ra.data.output.input?.text === 'hé "1"' && ra.data.untrusted === true && ra.data.origin === origin, ra.text.slice(0, 300));
const rb = await call('webmcp-call', { targetId: b.targetId, toolId: idOf(lb, 'echo'), arguments: { text: '2' } });
check('same tool in a second tab runs there', rb.data?.output?.tag === 'b', rb.text.slice(0, 200));
const many = await Promise.all([1, 2, 3, 4, 5].map((n) => call('webmcp-call', { targetId: a.targetId, toolId: idOf(la, 'echo'), arguments: { text: `${n}` } })));
check('parallel calls get their own results', many.every((r, i) => r.data?.output?.input?.text === `${i + 1}`));
const cross = await call('webmcp-call', { targetId: b.targetId, toolId: idOf(la, 'echo'), arguments: { text: 'x' } });
check('another tab\'s toolId refused', cross.isError && /outdated toolId/.test(cross.text), cross.text);
const boom = await call('webmcp-call', { targetId: a.targetId, toolId: idOf(la, 'boom') });
check('a throwing tool is an error in the envelope', boom.isError && boom.data?.status === 'error' && /boom message/.test(boom.data.error) && boom.data.untrusted === true, boom.text.slice(0, 300));
const huge = await call('webmcp-call', { targetId: a.targetId, toolId: idOf(la, 'huge') });
check('a result over 1 MB is dropped', huge.isError && huge.text.length < 2000 && /larger than 1 MB/.test(huge.text), huge.text.slice(0, 200));

const t0 = Date.now();
const hang = await call('webmcp-call', { targetId: a.targetId, toolId: idOf(la, 'hang'), timeoutSeconds: 1 });
check('timeout answers', hang.isError && /cancelled/.test(hang.text) && Date.now() - t0 < 5000, `${Date.now() - t0} ms: ${hang.text}`);
await sleep(300);
check('timeout cancels the tool in the page', await evaluate(page, undefined, 'window.aborted === true') === true);

for (const [label, args, want] of [
  ['missing toolId', { targetId: a.targetId }, /toolId/],
  ['malformed toolId', { targetId: a.targetId, toolId: 'nope' }, /outdated toolId/],
  ['non-object arguments', { targetId: a.targetId, toolId: idOf(la, 'echo'), arguments: 'x' }, /must be an object/],
  ['timeoutSeconds 0', { targetId: a.targetId, toolId: idOf(la, 'echo'), timeoutSeconds: 0 }, /timeoutSeconds/],
  ['unknown tab', { targetId: 'nope', toolId: idOf(la, 'echo') }, /Unknown or unleased tab/],
]) {
  const r = await call('webmcp-call', args);
  check(`refused: ${label}`, r.isError && want.test(r.text), r.text);
}

await page.send('Page.reload');
await sleep(500);
const la2 = await list(a.targetId, 5);
check('a reload gives new ids', !!idOf(la2, 'echo') && idOf(la2, 'echo') !== idOf(la, 'echo') && la2.data.tools.length === 5);
const stale = await call('webmcp-call', { targetId: a.targetId, toolId: idOf(la, 'echo'), arguments: { text: 'x' } });
check('the old id is refused after a reload', stale.isError && /outdated toolId/.test(stale.text), stale.text);

const leave = await call('webmcp-call', { targetId: a.targetId, toolId: idOf(la2, 'leave') });
// Chromium reports the new document as the tool's (empty) result.
check('a tool that navigates away answers', leave.isError || leave.data?.status === 'completed', leave.text.slice(0, 200));
const plain = await list(a.targetId, 0);
check('a page without tools lists none', plain.data?.tools?.length === 0 && plain.data.url === `${origin}/plain`, plain.text.slice(0, 200));

const f = await open('/frame');
await sleep(1500);
const lf = await call('webmcp-tools', { targetId: f.targetId });
check('iframe tools are not listed', !lf.isError && lf.data.tools.length === 0, lf.text.slice(0, 200));

const hanging = call('webmcp-call', { targetId: b.targetId, toolId: idOf(lb, 'hang'), timeoutSeconds: 15 });
await sleep(500);
await mcp('release-tab', { targetId: b.targetId });
const closed = await hanging;
check('closing the tab ends a running call', closed.isError && /closed/.test(closed.text), closed.text);
page.close();
await finish();
