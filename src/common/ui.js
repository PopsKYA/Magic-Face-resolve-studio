// Shared helpers for the three companion apps.
const KEY = document.documentElement.dataset.key;
const $ = (s) => document.querySelector(s);
async function api(name, args) {
  const r = await fetch('/api/' + name, { method: 'POST', headers: { 'X-Key': KEY, 'Content-Type': 'application/json' }, body: JSON.stringify(args || {}) });
  const ct = r.headers.get('Content-Type') || '';
  const d = ct.includes('json') ? await r.json() : await r.blob();
  if (!r.ok) throw new Error(d.error || 'Something went wrong');
  return d;
}
function showErr(e) { const b = $('#err'); b.textContent = (e && e.message) || e; b.classList.remove('hide'); }
function clearErr() { $('#err').classList.add('hide'); }
function busy(on) { document.querySelectorAll('[data-lock]').forEach((b) => (b.disabled = on)); $('#cancel') && $('#cancel').classList.toggle('hide', !on); }
// Watch the running job until it ends. Returns its result.
async function watchJob() {
  busy(true); clearErr();
  try {
    for (;;) {
      const j = await api('job');
      $('#bar').style.width = j.pct + '%';
      $('#msg').textContent = j.state === 'running' ? j.msg + '  ' + Math.round(j.pct) + '%' : j.state === 'done' ? 'Done' : j.msg || '';
      if (j.state === 'done') return j.result;
      if (j.state === 'error') throw new Error(j.error);
      if (j.state === 'idle') return null;
      await new Promise((r) => setTimeout(r, 400));
    }
  } finally { busy(false); }
}
function outFile(o) {
  const d = document.createElement('div'); d.className = 'outfile';
  const p = document.createElement('div'); p.className = 'p';
  const s = document.createElement('small'); s.textContent = o.label; p.append(s, document.createTextNode(o.path));
  const b = document.createElement('button'); b.textContent = 'Show in folder'; b.onclick = () => api('reveal', { path: o.path }).catch(showErr);
  d.append(p, b); return d;
}
async function choose(kind) { const r = await api('pick', { kind }); return r.path; }
setInterval(() => api('ping').catch(() => {}), 2000); api('ping').catch(() => {});
window.addEventListener('pagehide', () => navigator.sendBeacon('/api/bye?k=' + KEY));
