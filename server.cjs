const http = require('http');
const fs = require('fs');
const path = require('path');

const root = process.cwd();
const misc = path.resolve(root, 'misc');
const okName = (n) =>
  n === path.basename(n) &&
  /^(dx-eternity-v[\w.-]+\.exe|[\w.-]+-proof\.zip|dx-eternity-source-[\w.-]+\.tar\.gz)$/.test(n);
const cmp = (a, b) => b.localeCompare(a, 'en', { numeric: true });

function pick(re) {
  if (!fs.existsSync(misc)) return null;
  const list = fs
    .readdirSync(misc)
    .filter((n) => re.test(n) && okName(n))
    .sort(cmp);
  if (!list.length) return null;
  const n = list[0];
  const st = fs.statSync(path.join(misc, n));
  return { name: n, size: st.size, url: '/api/download/' + encodeURIComponent(n) };
}

function readRelease() {
  const p = [
    path.join(root, 'docs', 'DEVLOG-client.md'),
    path.join(root, 'DEVLOG-client.md'),
  ].find((f) => fs.existsSync(f));
  if (!p) return null;
  const txt = fs.readFileSync(p, 'utf8').slice(0, 12000);
  const hm = txt.match(/^>\s*\*\*\[[^\]]+\]\s*\[([^\]]+)\]/m);
  const am = txt.match(/ALLOWLIST HASH[\s\S]{0,240}?`([0-9a-f]{64})`/i);
  return {
    header: hm ? hm[1].replace(/`/g, '').trim() : null,
    allowlistHash: am ? am[1] : null,
  };
}

function streamFile(fp, res) {
  const rs = fs.createReadStream(fp);
  rs.on('error', () => {
    if (!res.headersSent) {
      res.writeHead(500, { 'Content-Type': 'text/plain; charset=utf-8' });
    }
    res.end();
  });
  rs.pipe(res);
}

const server = http.createServer((req, res) => {
  const u = (req.url || '/').split('?')[0];

  if (u === '/api/latest') {
    const payload = JSON.stringify({
      binary: pick(/^dx-eternity-v[\w.-]+\.exe$/),
      proof: pick(/^[\w.-]+-proof\.zip$/),
      source: pick(/^dx-eternity-source-[\w.-]+\.tar\.gz$/),
      release: readRelease(),
    });
    res.writeHead(200, {
      'Content-Type': 'application/json; charset=utf-8',
      'Cache-Control': 'no-store',
    });
    res.end(req.method === 'HEAD' ? '' : payload);
    return;
  }

  if (u.startsWith('/api/download/')) {
    let n = '';
    try {
      n = decodeURIComponent(u.slice('/api/download/'.length));
    } catch {
      res.writeHead(400, { 'Content-Type': 'application/json; charset=utf-8' });
      res.end(JSON.stringify({ error: 'Bad request' }));
      return;
    }
    const fp = path.resolve(misc, n);
    if (
      !okName(n) ||
      !fp.startsWith(misc + path.sep) ||
      !fs.existsSync(fp) ||
      !fs.statSync(fp).isFile()
    ) {
      res.writeHead(404, {
        'Content-Type': 'application/json; charset=utf-8',
        'Cache-Control': 'no-store',
      });
      res.end(JSON.stringify({ error: 'Not found' }));
      return;
    }
    const st = fs.statSync(fp);
    res.writeHead(200, {
      'Content-Type': 'application/octet-stream',
      'Content-Disposition': 'attachment; filename="' + n + '"',
      'Content-Length': st.size,
      'Cache-Control': 'no-store',
      'X-Content-Type-Options': 'nosniff',
    });
    if (req.method === 'HEAD') {
      res.end();
      return;
    }
    streamFile(fp, res);
    return;
  }

  if (u === '/' || u === '/index.html') {
    const f = path.join(root, 'index.html');
    if (!fs.existsSync(f)) {
      res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
      res.end('Not found');
      return;
    }
    res.writeHead(200, {
      'Content-Type': 'text/html; charset=utf-8',
      'Cache-Control': 'no-store',
    });
    if (req.method === 'HEAD') {
      res.end();
      return;
    }
    streamFile(f, res);
    return;
  }

  res.writeHead(404, { 'Content-Type': 'text/plain; charset=utf-8' });
  res.end('Not found');
});

const port = Number(process.env.PORT) || 3000;
server.listen(port, '0.0.0.0', () => {
  console.log(`Dev server ready at http://localhost:${port}/`);
});
