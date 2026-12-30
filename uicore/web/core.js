// The view of a running core's web page (T377). It names no core and keeps nothing it treats as true: every tab, row, value, dialog and the place of the cursor is the state the core's UI service
// publishes from the core's description (coreapp/src/uiapp.cc), and every click is an intent of the board's own menu. So board and page always show the same (T360 D13).
import { net, on, useHere, call, get, signIn, keyView, probe, starting, expectChange, openWs } from './client.js'

const $ = s => document.querySelector(s)
const esc = v => String(v ?? '').replace(/[&<>"']/g, c => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' })[c])
const btn = (a, label, n = '', cls = '', off = false) => `<button data-a="${a}" data-n="${esc(n)}" class="${cls}" ${off ? 'disabled' : ''}>${label}</button>`
const dialog = $('dialog')
const pause = ms => new Promise(f => setTimeout(f, ms))
const until = async (f, ms = 3000) => { for (const t0 = Date.now(); Date.now() - t0 < ms; await pause(60)) if (f()) return true; return false }
const TONE = { muted: 'meta', cyan: 'ok', violet: 't6', amber: 't4', coral: 'warn' }
const name = () => net.hello?.name || net.snap?.topbar?.core || 'Core'

let toastT, leaving = false
function toast(text) { clearTimeout(toastT); $('#toast').textContent = text || ''; toastT = setTimeout(() => { $('#toast').textContent = '' }, 4200) }
async function send(b) {                                             // an intent of the board's menu; false when it was not taken (the reason is shown, the board's state is drawn again)
  try { await call('POST', '/v1/ui/intent', b); return true } catch (e) { toast(e.why || 'Failed'); draw(true); return false }
}
const key = k => send({ do: 'key', key: k })
const focused = id => (net.snap?.items || []).find(i => i.id === id)?.focused
async function rowKey(id, k) {                                       // a key of the board for one row: the cursor goes there first, and the key only when it is there
  if (!focused(id) && !(await send({ do: 'select', item: id }) && await until(() => focused(id)))) return
  return k && key(k)
}
async function openArea(place) {
  if (!await send({ do: 'open', menu: true, target: place })) return false
  return until(() => net.snap?.screen === place || (!place.includes('/') && net.snap?.screen?.startsWith(place + '/')))
}
async function fixed(title, place) {                                 // Reset, Restart Core, Return to host menu: the board opens the place of the row and runs it as RETURN does, its question included
  if (!await openArea(place)) return
  const row = () => (net.snap?.items || []).find(i => i.kind === 'fixed' && i.title === title)
  if (!await until(row)) return toast('The board does not offer this now.')
  if (/host/i.test(title) || /restart/i.test(title)) { leaving = title; expectChange() }
  if (!await send({ do: 'activate', item: row().id }) && net.conn === 'online') leaving = false       // no answer because the board has gone already is no refusal
}

// ---- one row of a list ---------------------------------------------------------------------------------------------------------------------
const text = i => `<span class="nm">${i.marked ? '<span class="mk" aria-hidden="true">✓</span><span class="sr">Marked: </span>' : ''}${esc(i.title)}${i.chip ? ` <span class="tag">${esc(i.chip)}</span>` : ''}${i.sub ? `<small class="under">${esc(i.sub)}</small>` : ''}${i.kind === 'setting' && i.live === false ? `<small class="under">${i.dirty ? 'Changed · ' : ''}After reset</small>` : ''}</span>`
function value(i) {
  const v = i.value ? `<span class="ov-v ${TONE[i.tone] || ''}">${esc(i.value)}</span>` : '', off = i.enabled === false
  if (i.toggle) return `<span class="tools">${btn('go', i.on ? 'On' : 'Off', i.id, i.on ? 'primary' : 'start', off)}</span>`
  if (i.kind === 'setting') {
    if (i.typed) return `<span class="tools">${v}${btn('go', 'Change', i.id, 'start', off)}</span>`
    if (i.choices?.includes(i.value) && !off) return `<select data-set="${esc(i.key)}" aria-label="${esc(i.title)}">${i.choices.map(c => `<option ${c === i.value ? 'selected' : ''}>${esc(c)}</option>`).join('')}</select>`
    return off ? v : `<span class="tools">${btn('step', '◂', i.id + '\nleft', 'stp')}${v}${btn('step', '▸', i.id + '\nright', 'stp')}</span>`
  }
  if (i.kind === 'dir') return btn('go', 'Open', i.id, 'start')
  if (i.kind === 'file') return `<span class="tools">${i.badge ? `<span class="tag">${esc(i.badge)}</span>` : ''}${i.primary ? btn('step', esc(i.primary), i.id + '\nright', 'start') : ''}${i.more || !i.primary ? btn('go', 'Actions', i.id, 'start') : ''}</span>`
  if (i.kind === 'media') return `<span class="tools">${v}${btn('go', i.chip === 'empty' ? 'Insert' : 'Change or eject', i.id, 'start', off)}</span>`
  if (i.kind === 'info' || i.kind === 'value') return v
  return `<span class="tools">${v}${btn('go', i.kind === 'pick' ? 'Choose' : i.kind === 'action' ? 'Run' : 'Go', i.id, i.primary === true ? 'primary' : 'start', off)}</span>`
}
const row = i => `<div class="row ovr ${i.focused ? 'selected' : ''} ${i.marked ? 'marked' : ''} ${i.enabled === false ? 'off' : ''}" data-row="${esc(i.id)}">${text(i)}${value(i)}</div>`
function groups(items) {                                             // a heading of the board starts a panel of its own
  const out = []
  for (const i of items) {
    if (i.kind === 'heading') out.push({ t: i.title, r: [] })
    else { if (!out.length) out.push({ t: '', r: [] }); out[out.length - 1].r.push(i) }
  }
  return out.filter(g => g.r.length).map(g => `<section class="panel">${g.t ? `<div class="label">${esc(g.t)}</div>` : ''}<div class="ovlist">${g.r.map(row).join('')}</div></section>`).join('')
}

// ---- the screens ---------------------------------------------------------------------------------------------------------------------------
const actions = s => (s.actions || []).map((a, i) => btn('fixed', esc(a.title), a.title + '\n' + a.place, i ? '' : 'primary')).join('')
function facts(s) {
  const t = s.topbar || {}, chips = (t.chips || []).filter(c => ![t.core, t.media, t.net].includes(c)), r = (l, v) => v ? `<div class="row"><span>${l}</span><span>${esc(v)}</span></div>` : ''
  return `<aside class="expanded after"><section class="facts"><div class="label">Machine</div>${r('Core', name())}${r('Version', net.hello?.version)}${r('State', t.state)}${r('Media', t.media)}${r('Network', t.net)}</section>${chips.length ? `<section><div class="tools">${chips.map(c => `<span class="tag">${esc(c)}</span>`).join('')}</div></section>` : ''}</aside>`
}
function screen(s) {
  if (s.screen === 'closed') return `<section class="panel"><h2>${esc(name())} runs.</h2><p>The menu on the board is closed. A tab opens it there and here; the machine waits while it is open.</p><p>${btn('menu', 'Open the menu', '', 'primary')}</p></section>`
  const home = s.screen === (s.areas || [])[0]?.id + '/' + ((s.tabs || [])[0]?.id || '')
  // Home: Reset and Restart Core are the buttons above; their rows would be the same action a second time. A row that says more than its name stays.
  const same = i => home && i.kind === 'fixed' && !i.sub && !i.value && (s.actions || []).some(a => a.title === i.title && a.place === s.screen)
  const list = (s.items || []).filter(i => !same(i)), file = list.some(i => i.kind === 'dir' || i.kind === 'file') || s.path !== undefined
  const more = s.rows && s.rows.total > list.length && file ? `<div class="tools pager">${btn('key', '▲', 'pgup', 'start')}<span class="meta">${s.rows.first + 1}-${s.rows.first + list.length} of ${s.rows.total}</span>${btn('key', '▼', 'pgdn', 'start')}</div>` : ''
  const tabs = (s.tabs || []).length > 1 ? `<div class="systabs">${s.tabs.map(t => btn('place', esc(t.title), s.screen.split('/')[0] + '/' + t.id, t.active ? 'active' : '')).join('')}</div>` : ''
  const back = s.items && !(s.tabs || []).some(t => t.active) ? btn('back', '← Back', '', 'plain') : ''                    // a page a row opened (a drive's, an application's): no tab of the strip is lit
  const m = s.medium ? `<section class="panel"><div class="label path">${esc(s.medium.name)}</div><div class="ovlist">${[['Size', s.medium.size], ['Contents', s.medium.contents], ['Access', s.medium.access]].filter(x => x[1]).map(x => `<div class="row"><span>${x[0]}</span><span>${esc(x[1])}</span></div>`).join('')}</div></section>` : ''
  const only = ['terminal', 'timeline'].includes(s.layout) || (!list.length && ['app', 'grid'].includes(s.layout))         // drawn by the board as a picture or a text screen: no rows to send
  const board = `<section class="panel"><div class="label">${esc(s.title)}</div><p>This screen works at the board only.</p></section>`
  const space = file && !s.media_level && (s.path || '/') !== '/' ? '<p class="meta">Mark files at the board (SPACE).</p>' : ''
  const body = file ? `<section class="panel"><div class="label path">${esc(s.path || '/')}</div>${s.path && s.path !== '/' && !list.some(i => i.title === '..') ? btn('back', '← Up', '', 'plain') : ''}<div class="ovlist">${list.map(row).join('') || '<p>No files here.</p>'}</div>${more}</section>${m}` : s.sheet || s.modal || s.dialog ? groups(list) : (only ? board : '') + (list.length ? groups(list) : only || home ? '' : '<section class="panel"><p>Nothing to show on this tab.</p></section>')
  const main = `${tabs}${back}<div class="stack">${body}</div>${space}${s.more ? '<p class="meta">This tab has more rows than fit here. The board shows them all.</p>' : ''}${s.hint ? `<p class="meta">${esc(s.hint)}</p>` : ''}${s.status?.text ? `<p class="${s.status.bad ? 'warn' : 'meta'}" role="status">${esc(s.status.text)}</p>` : ''}`
  return home ? `<div class="layout"><div>${main}</div>${facts(s)}</div>` : main
}
function banner(s) {
  let h = ''
  const d = s.dialog                                                        // a question of another kind, and an application's dialog, is answered in its own panel (over)
  if (d && (d.kind || 'choice') === 'choice' && !s.appdlg) h += `<section class="panel q" role="alert"><b>${esc(d.text)}</b><div class="tools">${d.choices.map(c => btn('answer', c.label, d.q + '\n' + c.id, c.id === 'yes' ? d.destructive ? 'warn' : 'primary' : '')).join('')}</div></section>`
  for (const j of s.jobs || []) if (['queued', 'running', 'asking'].includes(j.phase)) h += `<section class="panel q"><span>${esc(j.title || j.kind)} · ${esc(j.step || '')}</span> <progress ${j.total ? `value="${j.done}" max="${j.total}"` : ''}></progress>${j.cancelable ? btn('cancel', 'Cancel', j.id, 'start') : ''}</section>`
  return h
}
function stateView() {
  const box = h => `<section class="panel taken">${h}</section>`
  if (net.taken) return box(`<h2>The page is open on another device.</h2><p>The board takes one page at a time. Nothing is lost; the other page keeps working.</p><p>${btn('usehere', 'Use it here', '', 'primary')}</p>`)
  if (net.conn === 'connecting') return box('<h2>Connecting…</h2>')
  if (net.conn !== 'online') return leaving ? box(`<h2>${/host/i.test(leaving) ? 'Going back to the host menu.' : 'The core starts again.'}</h2><p>This page comes back by itself.</p>`) : box(`<h2>The core does not answer.</h2><p>It may be starting, or the board is off. This page comes back by itself.</p><p>${btn('retry', 'Retry', '', 'start')}</p>`)
  if (net.token) return net.snap ? '' : box('<h2>Loading…</h2>')
  return box(keyView(esc, btn))
}

// ---- what stands over a screen of the board: its search, a file's actions, a picker, a text field, a viewer, an application's dialog --------------------------------------
function over(s) {
  const list = r => '<div class="ovlist">' + r + '</div>', foot = (...b) => `<div class="tools">${b.join('')}</div>`, cancel = btn('back', 'Cancel', '', 'start')
  const field = (label, v) => `<input id="bdtext" aria-label="${esc(label)}" autocomplete="off" value="${esc(v)}">`
  if (s.find) return { id: 'find', typed: s.find.text, h: `<h2>Search</h2>${field('Search', s.find.text)}${list(s.find.rows.map((r, i) => `<div class="row ovr ${r.focused ? 'selected' : ''} ${r.why ? 'off' : ''}"><span class="nm">${esc(r.title)}<small class="under">${esc(r.why || r.sub)}</small></span><span class="tools"><span class="ov-v">${esc(r.value || '')}</span>${btn('found', 'Go', i, 'start')}</span></div>`).join('') || '<p>Nothing found.</p>')}${s.find.total > s.find.rows.length ? `<p class="meta">${s.find.first + 1}-${s.find.first + s.find.rows.length} of ${s.find.total}</p>` : ''}${foot(btn('key', 'Close', 'esc', 'start'))}` }
  if (s.sheet !== undefined) return { id: 'sheet', h: `<h2>${esc(s.sheet)}</h2>${list(s.items.map(row).join(''))}${foot(cancel)}` }
  if (s.appdlg) {
    const d = s.appdlg, B = [[1, 'OK', 'ret'], [2, 'Yes', 'y'], [4, 'No', 'n'], [8, 'All', 'a'], [16, 'Cancel', 'esc']]
    return { id: 'app' + d.kind + d.title, typed: d.input, h: `<h2>${esc(d.title)}</h2>${d.text ? `<p>${esc(d.text)}</p>` : ''}${d.input !== undefined ? `<p class="ok">${esc(d.input)}</p>` : ''}${list(d.rows.map(r => `<div class="row ovr ${r.selected ? 'selected' : ''}"><span class="nm">${esc(r.text)}</span><span class="ov-v">${esc(r.value || '')}</span></div>`).join(''))}${foot(...d.rows.length ? [btn('key', '▲', 'up', 'start'), btn('key', '▼', 'down', 'start')] : [], ...d.kind === 'buttons' ? B.filter(b => d.buttons & b[0]).map(b => btn('key', b[1], b[2], 'start')) : [btn('key', 'OK', 'ret', 'primary'), btn('key', 'Cancel', 'esc', 'start')])}` }
  }
  if (s.items?.some(i => i.kind === 'pick')) return { id: 'pick', h: `<h2>${esc(s.title)}</h2>${s.status?.text ? `<p class="${s.status.bad ? 'warn' : 'meta'}">${esc(s.status.text)}</p>` : ''}${list(s.items.map(i => row(s.items.length > 1 && s.items.every(x => x.sub === i.sub) ? { ...i, sub: '' } : i)).join(''))}${s.rows.total > s.items.length ? foot(btn('key', '▲', 'pgup', 'start'), `<span class="meta">${s.rows.first + 1}-${s.rows.first + s.items.length} of ${s.rows.total}</span>`, btn('key', '▼', 'pgdn', 'start')) : ''}${foot(cancel)}` }
  const m = s.modal
  if (!m) return null
  if (m.kind === 'viewer') return { id: 'viewer', h: `<h2>${esc(m.path)}</h2><pre class="view">${esc((m.lines || []).join('\n'))}</pre><p class="meta">${esc(m.status)}</p>${foot(btn('key', '▲', 'pgup', 'start'), btn('key', '▼', 'pgdn', 'start'), btn('back', 'Close', '', 'primary'))}` }
  const entry = m.kind === 'text' || m.kind === 'address'
  return { id: m.kind, typed: entry ? m.value || '' : undefined, h: `<h2>${esc(m.label || m.text)}</h2>${m.sub ? `<p>${esc(m.sub)}</p>` : ''}${s.status?.text ? `<p class="${s.status.bad ? 'warn' : 'meta'}">${esc(s.status.text)}</p>` : ''}${entry ? field(m.label || m.text, m.value || '') : m.value ? `<p class="ok">${esc(m.value)}</p>` : ''}${foot(cancel, btn('submit', 'OK', '', 'primary'))}` }
}
let overKey = '', typedAt = 0, textT
function drawOver() {
  const s = net.snap, o = s && net.conn === 'online' && net.token && !net.taken && !s.dialog && !(s.jobs || []).some(j => j.phase === 'running') ? over(s) : null
  if (!o) { overKey = ''; if (dialog.open) dialog.close(); return }
  const k = o.id + o.h
  if (k === overKey) return
  const f = dialog.querySelector('input'), same = dialog.open && f && overKey.startsWith(o.id), mine = same && Date.now() - typedAt < 1500 ? f.value : undefined       // what the person types is newer than the board's echo of it
  const caret = mine !== undefined && [f.selectionStart, f.selectionEnd]
  overKey = k
  dialog.className = 'manager'
  dialog.innerHTML = o.h
  if (!dialog.open) dialog.showModal()
  const n = dialog.querySelector('input')
  if (n) { if (mine !== undefined) n.value = mine; n.focus(); n.setSelectionRange(...caret || [n.value.length, n.value.length]) }
  dialog.querySelector('.selected')?.scrollIntoView({ block: 'nearest' })
}

let last = ''
function draw(force) {
  const s = net.snap || {}, st = stateView(), open = !st && s.screen !== 'closed'
  $('#host').textContent = net.hello ? [name(), net.hello.version].filter(Boolean).join(' · ') : ''
  $('#conn').textContent = net.taken ? 'Other device' : net.conn === 'online' ? net.token ? 'Connected' : 'No access' : net.conn === 'connecting' ? 'Connecting' : 'Away'
  document.title = name() + ' · TRX64 MultiCore'
  const nav = st ? '' : (s.areas || []).map(a => btn('place', `<kbd>${esc(a.id)}</kbd>${esc(a.title)}`, a.id, a.active ? 'active' : '')).join('')
  const main = st || banner(s) + `<div class="heading"><div><h1>${esc(open ? s.title || name() : name())}</h1><small class="ready">${open ? 'Menu open' : 'Running'}${s.unsaved ? ' · Unsaved settings' : ''}</small></div><div class="tools">${open ? btn('key', 'Search', 'find', 'start') + btn('close', 'Close menu', '', 'start') : ''}${actions(s)}</div></div>` + screen(s)
  if ((!force || st) && nav + main === last) return drawOver()
  if (document.activeElement?.matches('main select') && !force && main !== last) { clearTimeout(draw.t); draw.t = setTimeout(draw, 700); return drawOver() }        // an open list of choices is not taken away under the finger
  last = nav + main
  const at = document.activeElement?.dataset, a = at?.a, n = at?.n, set = at?.set
  $('nav').innerHTML = nav; $('main').innerHTML = main
  if (a || set) [...document.querySelectorAll('button[data-a],select[data-set]')].find(x => set ? x.dataset.set === set : x.dataset.a === a && x.dataset.n === n)?.focus()        // the keyboard's place stays
  drawOver()
}

// ---- what a person does --------------------------------------------------------------------------------------------------------------------
async function act(a, n) {
  const [x, y] = n.split('\n')
  switch (a) {
    case 'place': return openArea(n)
    case 'menu': return send({ do: 'open', menu: true })
    case 'close': return key('runstop')
    case 'fixed': return fixed(x, y)
    case 'go': return send({ do: 'activate', item: n })
    case 'step': return rowKey(x, y)
    case 'key': return key(n)
    case 'back': return send({ do: 'back' })
    case 'answer': if (y === 'no') leaving = false; else if (leaving) expectChange(); return send({ do: 'answer', q: x, choice: y })
    case 'cancel': return send({ do: 'cancel', job: n })
    case 'submit': { const f = $('#bdtext'); clearTimeout(textT); return f ? send({ do: 'text', value: f.value, submit: true }) : key('ret') }
    case 'found': { const f = net.snap?.find?.rows.findIndex(r => r.focused); for (let i = f; i !== +n && i >= 0; i += +n > i ? 1 : -1) if (!await key(+n > i ? 'down' : 'up')) return; return key('ret') }
    case 'usehere': return useHere()
    case 'retry': return probe()
  }
}
document.onclick = e => {
  const b = e.target.closest('button[data-a]'), r = e.target.closest('[data-row]')
  if (b) return act(b.dataset.a, b.dataset.n)
  if (r && !e.target.closest('select') && !focused(r.dataset.row)) send({ do: 'select', item: r.dataset.row })
}
document.onchange = async e => {
  const k = e.target.dataset?.set
  if (!k) return
  const v = e.target.value
  e.target.blur()
  if (!await send({ do: 'set', key: k, value: v })) draw(true)
}
document.oninput = e => {
  if (e.target.id !== 'bdtext') return
  typedAt = Date.now(); clearTimeout(textT)
  textT = setTimeout(() => send({ do: 'text', value: e.target.value }), 150)
}
document.onkeydown = e => {
  if (e.target.id === 'bdtext') { if (e.key === 'Enter') { e.preventDefault(); act('submit', '') } return }
  if (e.ctrlKey || e.metaKey || e.altKey || !net.token || net.conn !== 'online') return
  if ((net.snap?.areas || []).some(a => a.id === e.key)) { e.preventDefault(); return openArea(e.key) }
  if (e.target.closest('select,button')) return
  const k = { ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right', Enter: 'ret', PageUp: 'pgup', PageDown: 'pgdn', Home: 'home' }[e.key]
  if (k && net.snap?.screen !== 'closed') { e.preventDefault(); key(k) }
}
dialog.addEventListener('cancel', e => { e.preventDefault(); net.snap?.find ? key('esc') : send({ do: 'back' }) })

on('conn', ({ now }) => { if (now === 'online') leaving = false; draw(true) })
on('hello', () => draw())
on('taken', () => draw(true))
on('auth', () => { net.snap = null; draw(true) })
on('key', () => draw(true))
document.addEventListener('submit', e => { if (e.target.id === 'keyform') { e.preventDefault(); signIn(e.target) } })
on('snap', () => draw())
on('toast', m => toast(m.text))
document.addEventListener('visibilitychange', () => { if (!document.hidden) probe() })

await probe()
if (net.token) openWs()
draw(true)
