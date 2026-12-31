// The page's client of the board, the host's and a core's alike (T360 C, T377; APP is written in by build.py: 'host' or 'core'): hello, the way in with the board's PIN (T360 D21), requests, uploads with progress and the WebSocket
// of the UI service with its reconnect. No DOM here but the text of the page that asks for the key, which both views show; app.js and core.js are the views. States of `net.conn`: connecting, online, offline (nothing answers), away (a core runs: the host
// is not there, hello is answered by the core's own application or not at all after a start was ordered).
const KEY = 'trx64-web-token'
const store = {
  get: k => { try { return localStorage.getItem(k) || '' } catch (e) { return '' } },
  set: (k, v) => { try { localStorage.setItem(k, v) } catch (e) {} },
  del: k => { try { localStorage.removeItem(k) } catch (e) {} }
}
const subs = {}
export const on = (t, f) => (subs[t] ??= []).push(f)
const emit = (t, d) => (subs[t] || []).forEach(f => f(d))
export const net = { taken: false, conn: 'connecting', token: store.get(KEY), hello: null, starting: '', snap: null, keyErr: '', checking: false }
window.__snap = () => net.snap                                       // the proof script (tests/hostweb) reads the board's state from the page's own WebSocket, not from a request of its own

function setConn(c) {
  if (net.conn === c) return
  const was = net.conn
  net.conn = c
  if (c === 'offline' || c === 'away') { closeWs(); inflight.forEach(x => x.abort()) }                      // a board that was switched off never closed its socket: the page opens a new one when it is back
  emit('conn', { was, now: c })
}

// The page never has more than ONE request on the way beside its WebSocket (the board has few connections, and one page is the rule): data, icons, downloads and uploads share this one queue. A connection the board
// refuses (its slots are taken for a moment: an empty 503, sent before the request is looked at) is tried again once after a short wait. A request that got no answer at all is repeated only
// when doing it twice is the same as doing it once: a read, or an intent of ONCE_MORE; a key, a step or a toggle may have been done, so it is not sent again.
const ONCE_MORE = ['select', 'open', 'set', 'text', 'answer']
// A request the board took and never answered (it changed its program in the middle) would hold the queue for minutes: hello does not wait behind one older than 3 s, and what still waits is given up with the board.
let running = 0, since = 0
const inflight = new Set()
const waiting = []
const slot = () => new Promise(go => { const run = () => { running++; since = Date.now(); go() }; running < 1 ? run() : waiting.push(run) })
export async function queued(fn) {
  await slot()
  try { return await fn() } finally { running--; const next = waiting.shift(); if (next) next() }
}
const sleep = ms => new Promise(f => setTimeout(f, ms))

export async function call(method, path, body) {
  const tag = body?.do
  if (net.taken) throw { status: -2, why: 'The page is open on another device.' }
  const h = {}
  if (net.token) h['X-Trx-Token'] = net.token
  if (body !== undefined && typeof body !== 'string' && !(body instanceof Blob)) { h['Content-Type'] = 'application/json'; body = JSON.stringify(body) }
  const again = method === 'GET' || ONCE_MORE.includes(tag)
  let r, t
  for (let i = 0; ; i++) {
    try {
      ;[r, t] = await queued(async () => { const c = new AbortController(); inflight.add(c); try { const x = await fetch(path, { method, headers: h, body, signal: c.signal }); return [x, await x.text()] } finally { inflight.delete(c) } })
      if (r.status !== 503 || t || i) break
      await sleep(400)
    } catch (e) {
      if (i || !again) { probeSoon(); throw { status: 0, why: `The ${APP} does not answer.` } }
      await sleep(400)
    }
  }
  if (net.conn !== 'online') setConn('online')
  if (r.status === 401) { forget(); throw { status: 401, why: 'The PIN is needed again.' } }
  let j = {}
  try { j = t ? JSON.parse(t) : {} } catch (e) { j = { why: t.slice(0, 200) } }
  if (!r.ok) throw { status: r.status, ...j, why: plain(j.why || j.reason || j.error || j.msg || (r.status === 503 ? 'The board is busy; try again in a moment.' : 'Error ' + r.status)) }
  return j
}
// The service names who has the keys; a person is told what that means and what to do.
const OWNER = { download: 'The board is reading the registries. Wait until it has ended, or cancel it on F5.', job: 'The board is busy with a job. Wait until it has ended.', dialog: 'A dialog is open on the board. Answer it first.',
  picture: 'The board asks whether the picture is good. Answer it first.', overlay: 'A window is open on the board. Close it first.', search: 'The search is open on the board. Close it first.' }
function plain(w) {
  w = String(w)
  const m = w.match(/^the keys belong to (\w+) now/)
  return m && OWNER[m[1]] || (w.startsWith('F5 is reading') ? OWNER.download : w)
}
export const get = p => call('GET', p)
export const op = (item, args) => call('POST', '/v1/ui/intent', { do: 'op', item, args: args || {} })
export const answer = (q, choice) => call('POST', '/v1/ui/intent', { do: 'answer', q, choice })

const uploading = new Set()

// ONE page at a time (T360 D14, enforced by the host's WebSocket): when another browser opens the page the host says {"t":"taken"} and closes this socket. This page then stops: no
// reconnect, no probe, no request, a running upload is cancelled (the board removes the unfinished file as for any cancel) and the view shows "The page is open on another device" with
// one button, "Use it here", which claims the page again (the other one is then told the same). A page that only lost its network is not told anything and reconnects as before.
function takenOver() {
  if (net.taken) return
  net.taken = true
  clearTimeout(probeTimer); clearTimeout(wsTimer)
  closeWs()
  uploading.forEach(x => x.abort())
  waiting.length = 0
  emit('taken')
}
export function useHere() {
  if (!net.taken) return
  net.taken = false
  wsDelay = 1000
  probe().then(() => { openWs(); emit('taken') })
}

// A file to the board, with progress (fetch has none). Rejects with {status, why}.
// The host is asked first (GET /v1/web/fs/check: the same rules as the PUT), so a refusal comes as an answer and not as a cut connection while the body is still sent.
export async function upload(path, file, progress, abort, overwrite) {
  await call('GET', '/v1/web/fs/check?path=' + encodeURIComponent(path) + '&size=' + file.size + (overwrite ? '&overwrite=1' : ''))
  return queued(() => new Promise((ok, fail) => {
    const x = new XMLHttpRequest()
    x.open('PUT', '/v1/web/fs/file?path=' + encodeURIComponent(path) + (overwrite ? '&overwrite=1' : ''))
    x.setRequestHeader('X-Trx-Token', net.token)
    x.upload.onprogress = e => progress && progress(e.loaded, e.total)
    uploading.add(x)
    x.onloadend = () => uploading.delete(x)
    x.onerror = () => fail({ status: 0, why: 'The connection was cut. The part of the file on the board is removed.' })
    x.onabort = () => fail({ status: -1, why: 'Cancelled.' })
    x.onload = () => {
      let j = {}
      try { j = JSON.parse(x.responseText) } catch (e) {}
      if (x.status >= 200 && x.status < 300) return ok(j)
      if (x.status === 401) forget()
      fail({ status: x.status, why: j.why || j.reason || j.msg || ('Error ' + x.status) })
    }
    if (abort) abort.cancel = () => x.abort()
    x.send(file)
  }))
}

export const hasToken = () => !!net.token
function forget() {                                                 // the board no longer takes the key this browser kept
  if (net.token) net.keyErr = KEY_OLD
  net.token = ''; store.del(KEY); closeWs(); emit('auth')
}

// ---- hello and the access key ----------------------------------------------------------------------------------------
async function hello() {
  const ask = async () => { const c = new AbortController(), t = setTimeout(() => c.abort(), Date.now() < changing ? 2500 : 6000); try { const r = await fetch('/v1/ui/hello', { cache: 'no-store', signal: c.signal }); return r.ok ? await r.json() : null } finally { clearTimeout(t) } }
  while (running && Date.now() - since < 3000) await sleep(100)
  return ask()        // a core that still starts refuses: as good as no answer
}
let probeTimer, misses = 0
export function probeSoon(ms = 1500) {
  clearTimeout(probeTimer)
  probeTimer = setTimeout(probe, ms)
}
let built = ''                                                             // the version that answered first: the page was loaded from it
export async function probe() {
  if (net.taken) return net.conn
  let h = null
  try { h = await hello() } catch (e) {}
  const was = net.conn
  if (!h) {
    misses++
    if (net.starting || net.conn === 'away') setConn('away')
    else if (misses >= 2) setConn('offline')
  } else {
    misses = 0
    net.hello = h
    built = built || h.version || ''
    if (h.app && h.app !== APP) { otherPage(h); setConn('away') }
    else if (h.version && h.version !== built) { otherPage(h); setConn('away') }      // the same program in another version: its page is another one
    else if (net.conn === 'away' && net.starting === 'sent') { net.starting = 'left' ; setConn('away') }
    else { net.starting = ''; setConn('online'); if (was === 'away' || was === 'offline') reopen() }
    if (was !== net.conn || !net.token) emit('hello', h)
  }
  if (net.conn !== 'online' || !h || (h.key_unread && !net.token)) probeSoon(h ? 2500 : 1500)       // one miss is asked again too: with the second the board counts as gone
  return net.conn
}
// The board has changed between the host and a core (T377): the page of the other one is at the same address, so this page loads itself again. A core built before it had a page says nothing of one
// (`page` is missing in its hello): then this page stays and says so. At most once in ten seconds, should the other page not be there after all.
function otherPage(h) {
  if (!h.page && h.app !== 'host') return
  let last = 0
  try { last = +sessionStorage.getItem('trx64-web-other') || 0; if (Date.now() - last > 10000) sessionStorage.setItem('trx64-web-other', Date.now()) } catch (e) {}
  if (Date.now() - last > 10000) location.reload()
}
export const starting = name => { net.starting = 'sent'; net.startName = name; probeSoon(2000) }

// The way in (T360 D21): a person types the PIN of the board, four digits, once in each browser; the board gives the access key for it, which this browser keeps and every request carries. The first
// visit sets the PIN. The key itself (F8, tab Network, row Access key; for scripts) is taken in the same field: trx_ and 36 letters and digits, or 32 hex digits.
const KEY_OLD = 'The board has a new access key. Enter the PIN again.'
const PIN_AT = 'The PIN is in the host menu, F8, tab Network, row Web PIN.'
async function ask1(path, opt) {
  const [r, t] = await queued(async () => { const x = await fetch(path, { cache: 'no-store', ...opt }); return [x, await x.text()] })
  let j = {}
  try { j = JSON.parse(t) } catch (e) {}
  return [r.status, j]
}
export async function signIn(form) {
  if (net.checking) return
  const f = n => (form.elements[n]?.value || '').trim(), first = !!form.elements.pin2, k = f('pin')
  const isKey = /^(trx_[A-Za-z0-9]{36}|[0-9a-f]{32})$/.test(k)
  net.keyErr = isKey ? '' : !/^[0-9]{4}$/.test(k) ? 'The PIN is four digits.' : first && f('pin2') !== k ? 'The two PINs are not the same.' : ''
  if (!net.keyErr) {
    net.checking = true
    emit('key')
    try {
      const [st, j] = await (isKey ? ask1('/v1/ui/state', { headers: { 'X-Trx-Token': k } })
        : ask1('/v1/ui/pin', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(first ? { new: k } : { pin: k }) }))
      if (st === 200) { net.token = isKey ? k : j.key; store.set(KEY, net.token) }
      else net.keyErr = st === 401 ? 'This is not the access key of this board.' : st === 403 && !isKey ? `This is not the PIN of this board. ${PIN_AT}` : j.why || j.error || j.msg || 'The board is busy; try again in a moment.'
      if (st === 409) net.hello = await hello() || net.hello                     // another browser set the PIN meanwhile, or it is gone: the other form
    } catch (e) { net.keyErr = `The ${APP} does not answer.` }
    net.checking = false
  }
  emit('key')
  if (net.token) { openWs(); emit('auth') }
}
// What a page without a key shows: the field for the PIN, or the two fields that set the first one.
export function keyView(esc) {
  const h = net.hello
  if (!h) return '<h2>Loading…</h2>'
  if (h.key_unread) return '<h2>The board cannot read its PIN now.</h2><p>Is the card or stick with the settings in? This page goes on by itself when it can be read.</p>'
  if (!h.pin && APP !== 'host') return '<h2>This board has no PIN yet.</h2><p>Go back to the host menu and open this page there: the first visit sets the PIN. A host older than 0.4.0 has none: update the host first.</p>'
  const field = (n, l) => `<label>${l}<input name="${n}" type="${n === 'pin' && h.pin ? 'password' : 'text'}" inputmode="numeric" autocomplete="off" autocapitalize="off" spellcheck="false" ${net.checking ? 'disabled' : ''}></label>`
  return `<h2>${h.pin ? 'Enter the PIN' : 'Choose a PIN'}</h2><p>${h.pin ? `Four digits. This browser asks only once. ${PIN_AT}` : 'Four digits for this web page. You can change them later: F8, tab Network, row Web PIN.'}</p>${net.keyErr ? `<p class="warn" role="alert">${esc(net.keyErr)}</p>` : ''}<form id="keyform" class="keyform">${h.pin ? field('pin', 'PIN') : field('pin', 'New PIN') + field('pin2', 'Again')}<button class="primary" ${net.checking ? 'disabled' : ''}>${net.checking ? 'Checking…' : h.pin ? 'Open' : 'Save and open'}</button></form>`
}

// ---- the socket of the UI service, with reconnect ---------------------------------------------------------------------
let ws, wsTimer, wsDelay = 1000, heard = 0
// A board that is switched off says nothing: every 10 s without a word the page asks on the socket it has (no connection of its own), and a socket that stays silent is given up.
setInterval(() => {
  const held = running && !uploading.size ? Date.now() - since : 0
  if (held > 10000 && Date.now() - looked > 5000) { looked = Date.now(); if (held > 60000) inflight.forEach(x => x.abort()); probe() }
  const quiet = Date.now() - heard, soon = Date.now() < changing
  if (!ws || ws.readyState !== 1 || quiet < (soon ? 2000 : 10000) || Date.now() - asked < (soon ? 1000 : 5000)) return
  if (quiet > (soon ? 6000 : 25000)) { closeWs(); probe().then(reopen) } else { asked = Date.now(); ws.send('{"t":"sub","push":"snap"}') }
}, 1000)
// The board is about to change its program (Return to host menu, Restart Core): for a while its silence is noticed after seconds.
let changing = 0, asked = 0, looked = 0
export const expectChange = () => { changing = Date.now() + 45000 }
function closeWs() { clearTimeout(wsTimer); if (ws) { const w = ws; ws = null; w.onclose = null; w.close() } }
// The socket again after a break. A read goes first: the board may have a new access key meanwhile, which a refused socket does not say and a refused read does (401).
let opening = false
async function reopen() {
  if (opening || ws || !net.token || net.taken || net.conn !== 'online') return
  opening = true
  try { await get(APP === 'host' ? '/v1/list/media' : '/v1/ui/state'); openWs() } catch (e) { if (e.status > 0) openWs() } finally { opening = false }
}
export function openWs() {
  if (ws || !net.token || net.taken || net.conn !== 'online') return  // not online: the probe goes on and opens it when the board is back
  const w = ws = new WebSocket('ws://' + location.host + '/v1/ui/ws?t=' + encodeURIComponent(net.token))
  w.onopen = () => { wsDelay = 1000; heard = Date.now() }
  w.onmessage = e => {
    heard = Date.now()
    let m
    try { m = JSON.parse(e.data) } catch (x) { return }
    if (m.t === 'snap') { net.snap = m; emit('snap', m) }
    else if (m.t === 'taken') takenOver()
    else if (m.t === 'ask' || m.t === 'closed' || m.t === 'job' || m.t === 'toast') emit(m.t, m)
    else if (m.t === 'resync') { w.close() }
  }
  w.onclose = () => {
    if (ws === w) ws = null
    probe().then(() => { clearTimeout(wsTimer); wsTimer = setTimeout(reopen, wsDelay); wsDelay = Math.min(wsDelay * 2, 8000) })
  }
}
