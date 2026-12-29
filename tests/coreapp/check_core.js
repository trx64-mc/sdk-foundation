// The page of a running core against tests/coreapp/mock_core.py, run in the page as an async function body in a browser's script console: Home without a second Reset, marked files, the screens that work at
// the board only. Returns the failures, [] when all is well.
const bad = [], ok = (n, c) => { if (!c) bad.push(n) }, wait = async f => { for (let i = 0; i < 50 && !f(); i++) await new Promise(r => setTimeout(r, 100)); return f() }
const go = async (place, title) => { await fetch('/v1/ui/intent', { method: 'POST', headers: { 'X-Trx-Token': 'trx_MadeUpKeyForTheTestsNotARealOne01234', 'Content-Type': 'application/json' }, body: JSON.stringify({ do: 'open', target: place }) })
  ok(place + ' is shown', await wait(() => window.__snap()?.screen === place && document.querySelector('h1')?.textContent === title)) }
const main = () => document.querySelector('main').textContent, names = () => [...document.querySelectorAll('[data-row]')].map(r => r.dataset.row)
await go('F1/home', 'Home')
ok('Home has the row Reset or Restart Core', !names().includes('fixed:reset') && !names().includes('fixed:restart_core'))
ok('a row of Home is gone: ' + names(), ['media:a', 'media:b', 'node:pause', 'node:save', 'node:st'].every(i => names().includes(i)))
ok('the buttons', ['Reset', 'Restart Core', 'Return to host menu'].every(t => [...document.querySelectorAll('.heading button')].some(b => b.textContent === t)))
await go('F3/browse', 'Browse')
ok('the marked rows', [...document.querySelectorAll('.ovr.marked')].map(r => r.querySelector('.sr').textContent + r.dataset.row).join() === 'Marked: fs:1,Marked: fs:4')
ok('the line about marking', main().includes('Mark files at the board (SPACE).'))
for (const [p, t] of [['F7/timewarp', 'Timewarp'], ['F7/terminal', 'Terminal']]) { await go(p, t); ok(t + ' says so', main().includes(t + 'This screen works at the board only.')) }
await go('F8/system', 'System')
ok('System keeps its rows', names().includes('fixed:return_to_host_menu') && !main().includes('at the board only'))
ok('the page scrolls sideways', document.documentElement.scrollWidth <= innerWidth)
return bad
