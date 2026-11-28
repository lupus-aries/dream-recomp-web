// --pre-js: runs on the page and in every worker. The disc is read by WasmFS's fetch backend, which
// sizes the file from a HEAD's Content-Length. Next.js (the Recompendium hub) strips that header
// from route responses and sends the size as X-Content-Length instead, so put it back.
if (typeof fetch === 'function' && !globalThis.__dcwebFetchLength) {
  globalThis.__dcwebFetchLength = true;
  const original = fetch;
  globalThis.fetch = async (...args) => {
    const r = await original(...args);
    const size = r.headers.get('x-content-length');
    if (!size || r.headers.get('content-length')) return r;
    const h = new Headers(r.headers);
    const range = h.get('content-range');
    const m = range && range.match(/bytes (\d+)-(\d+)\//);
    h.set('content-length', m ? String(+m[2] - +m[1] + 1) : size);
    return new Response(r.body, { status: r.status, statusText: r.statusText, headers: h });
  };
}
