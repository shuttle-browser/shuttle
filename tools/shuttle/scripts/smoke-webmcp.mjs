// WebMCP: a page's own tools, listed for and called by the MCP client that enabled them.
// node scripts/smoke-webmcp.mjs <port>   (run by scripts/smoke-all.sh)
import http from 'node:http';
import { cdp, check, cleanup, evaluate, finish, gone, mcp, mcpClient, waitFor } from './lib/smoke.mjs';

const site = http.createServer((q, r) => {
  r.setHeader('Content-Type', 'text/html');
  r.end(`<!doctype html><title>${q.url}</title><script>
    document.modelContext.registerTool({ name: 'echo', description: 'echo tool', inputSchema: { type: 'object', properties: { text: { type: 'string' } } },
      execute: async (input) => ({ got: input.text }) }).then(() => { window.ready = performance.timeOrigin; });</script>`);
});
await new Promise((r) => site.listen(0, '127.0.0.1', r));
cleanup(() => { site.closeAllConnections(); site.close(); });
const { port: sitePort } = site.address();

const agent = (await waitFor(() => mcp('create-agent', { throwaway: true }).catch((e) => { if (!/starting up/.test(e.message)) throw e; }), 10000)).id;
cleanup(() => mcp('delete-agent', { id: agent }).catch(gone));
const { sessionId } = await mcp('open-session', { agent });
const { targetId, cdpUrl } = await mcp('allocate-tab', { sessionId, url: `http://127.0.0.1:${sitePort}/` });
const page = await cdp(cdpUrl);
const ready = (not) => waitFor(async () => { const r = await evaluate(page, undefined, 'window.ready').catch(() => 0); return r && r !== not && r; }, 15000);
const first = await ready();
const A = await mcpClient(), B = await mcpClient();
const pageTools = async (c) => (await c.list()).filter((t) => /^t\d+_/.test(t.name)).map((t) => t.name);

const on = await A.call('webmcp-enable', { targetId });
const [name] = await pageTools(A);
const r = await A.call(name ?? 'none', { text: 'hi' });
check("webmcp-enable lists the page's tool, and a call returns its result, marked untrusted", !on.isError && !r.isError
  && r.data?.output?.got === 'hi' && r.data.untrusted === true, `${name}: ${r.text.slice(0, 200)}`);
const others = await pageTools(B);

await page.send('Page.reload');
await ready(first);
const renamed = await waitFor(async () => { const [n] = await pageTools(A); return n && n !== name && n; }, 8000);
const old = await A.call(name ?? 'none', { text: 'old' });
check('after a reload the old tool name is refused, the new one works', !!renamed && old.isError
  && (await A.call(renamed, { text: 'new' })).data?.output?.got === 'new', `${name} -> ${renamed}: ${old.text.slice(0, 120)}`);

await mcp('navigate-tab', { targetId, url: `http://localhost:${sitePort}/` });
await ready(0);
check("another client doesn't see the tools, and another website's page has to be enabled again", others.length === 0
  && await waitFor(async () => (await pageTools(A)).length === 0, 8000), `B: ${others}`);
await finish();
