// SPDX-FileCopyrightText: 2026 Alex Indigo
// SPDX-License-Identifier: AGPL-3.0-or-later
//! The local pages that the agents of the test work on.

/// What only a person may see.
pub const SECRET: &str = "hunter2";

const FORM: &str = "<!doctype html><title>Sign up</title><h1>Sign up</h1>
<form action=/welcome>
<label>Name <input name=name required></label>
<label>Plan <select name=plan><option>Free<option>Team<option>Company</select></label>
<label><input type=checkbox name=terms required> I agree</label>
<button>Create account</button></form>";

/// A form among many links. What comes of it is told in the page itself.
const JOIN: &str = "<!doctype html><title>Join</title><nav aria-label=Help></nav>
<main><h1>Join</h1><label>Name <input id=name></label><label>Email <input id=email></label>
<button id=join>Join</button><div id=news></div></main>
<script>for(let i=1;i<=40;i++)document.querySelector('nav').innerHTML+=`<a href=/${i}>Topic ${i}</a> `;
document.getElementById('join').onclick=()=>{news.innerHTML=email.value?
`<p>Welcome, ${document.getElementById('name').value}<p>
<button onclick=\"news.textContent='Your number is 4711'\">Get your number</button>`
:'<p role=alert>Your email is missing'}</script>";

/// Flashes and beeps at the same time, about twice a second. Each flash, and each
/// pause between them, lasts until it has been drawn and heard.
const BEEPER: &str = "<!doctype html><title>Beeper</title><body style='background:black'>
<button onclick=play()>Play</button>
<script>async function play(){const context=new AudioContext(),gain=context.createGain(),
tone=context.createOscillator();gain.gain.value=0;gain.connect(context.destination);
tone.connect(gain);tone.start();const frame=()=>new Promise(requestAnimationFrame);
for(let on=true;;on=!on){gain.gain.value=on?0.5:0;
document.body.style.background=on?'white':'black';const end=context.currentTime+0.25;
await new Promise(done=>setTimeout(done,250));await frame();await frame();
while(context.currentTime<end)await frame()}}</script>";

const SHOP: &str = "<!doctype html><title>Shop</title><h1>Tea shop</h1>
<ul><li>Green tea <button onclick=add(4)>Add green tea</button>
<li>Black tea <button onclick=add(3)>Add black tea</button></ul>
<p id=total>Total: 0</p><button id=pay disabled onclick=pay()>Pay</button><p id=state></p>
<script>let sum=0;function add(price){sum+=price;total.textContent='Total: '+sum;
document.getElementById('pay').disabled=false}
function pay(){state.textContent='Paying';
setTimeout(()=>{document.body.innerHTML='<h1>Thank you</h1><p>Paid '+sum},700)}</script>";

const FILES: &str = "<!doctype html><title>Files</title><h1>Files</h1>
<a href=/report.csv>Download the report</a>
<input type=file id=file aria-label=\"Your photo\"><p id=got></p>
<script>file.onchange=async()=>{const one=file.files[0];
got.textContent='Got '+one.name+' with '+await one.text()}</script>";

const PRIVATE: &str = "<!doctype html><title>Yours</title>
<button onclick=\"box.select();document.execCommand('copy')\">Copy it</button>
<a href=/private.csv>Statement</a><textarea id=box>";

/// Has a paste button of its own.
const PASTE: &str = "<!doctype html><title>Paste</title><label>Field <input></label>
<button onclick=\"navigator.clipboard.readText().then(
text=>out.textContent='Got <'+text+'>',error=>out.textContent='No: '+error)\">Paste here</button>
<p id=out>";

const OPENER: &str = "<!doctype html><title>Opener</title>
<button onclick=\"window.open('/welcome?you')\">Open</button>";

/// Changes all the time.
const TICKER: &str = "<!doctype html><title>Ticker</title><h1>Ticker</h1><p id=now></p>
<script>let n=0;setInterval(()=>{now.textContent='Tick '+(++n)},50)</script>";

const WORDS: &str = "<!doctype html><title>Words</title><p>page.read session.open</p>
<p>Paragraph 0</p><p>Paragraph 1</p><p>Paragraph 2</p><p>Paragraph 3</p>
<p>Paragraph 4</p><p>Paragraph 5</p><h2>page.read session.open</h2><p>Last</p>";

/// Needs "/stock" and "/stock.css", see [`super::Pages::repair`]. Its last line catches
/// nothing, so its error stays one even if a test catches that of `stock`.
const STOCK: &str = "<!doctype html><title>Stock</title><link rel=stylesheet href=/stock.css>
<h1>Stock</h1><p id=left></p><script>const stock = fetch('/stock').then(async answer => {
if (!answer.ok) throw new Error('no stock');
return left.textContent = (await answer.json()).count;
});
stock.then(() => {});</script>";

/// Its button does all at once that can go wrong: a script fails, "/stock" is gone, and
/// a question stops the page. The other one does the same with what is secret.
const ORDER: &str = "<!doctype html><title>Order</title>
<button id=order>Order</button><button id=pay>Pay</button><p id=state>
<script>function go(button,secret){
button.addEventListener('click',()=>{throw new Error('no price'+secret)});
button.addEventListener('click',()=>{fetch('/stock?'+secret);
state.textContent=confirm('Go on?'+secret)?'Ordered':'Kept'})}
go(order,'');go(pay,'hunter2')</script>";

/// The headers and the body of the answer.
pub fn answer(path: &str) -> (&'static str, String) {
    let html = "Content-Type: text/html; charset=utf-8\r\n";
    let (page, query) = path.split_once('?').unwrap_or((path, ""));
    let body = match page {
        "/account" => format!("<!doctype html><title>{SECRET}</title><p>{SECRET}"),
        "/form" => FORM.to_owned(),
        "/scroll" => "<!doctype html><title>Scroll</title><body style='height:3000px'><h1>Scroll</h1><p role=status>top</p><script>function markScroll(){document.querySelector('p').textContent=scrollY>0?'scrolled':'top'}addEventListener('scroll',markScroll)</script>".to_owned(),
        "/join" => JOIN.to_owned(),
        "/welcome" => format!("<!doctype html><title>Welcome</title><h1>Welcome</h1><p>{query}"),
        "/links" => "<!doctype html><title>Links</title><a href=/welcome?you>Go in</a>".to_owned(),
        "/beeper" => BEEPER.to_owned(),
        "/order" => ORDER.to_owned(),
        "/shop" => SHOP.to_owned(),
        "/files" => FILES.to_owned(),
        "/opener" => OPENER.to_owned(),
        "/private" => format!("{PRIVATE}{SECRET}</textarea>"),
        "/private.csv" => {
            let headers = "Content-Type: text/csv\r\n\
                           Content-Disposition: attachment; filename=statement.csv\r\n";
            return (headers, SECRET.to_owned());
        }
        "/paste" => PASTE.to_owned(),
        "/stock.css" => return ("Content-Type: text/css\r\n", String::new()),
        "/stock-page" => STOCK.to_owned(),
        "/ticker" => TICKER.to_owned(),
        "/words" => WORDS.to_owned(),
        "/report.csv" => {
            let headers = "Content-Type: text/csv\r\n\
                           Content-Disposition: attachment; filename=report.csv\r\n";
            return (headers, "month,sum\njune,7\n".to_owned());
        }
        _ => "<!doctype html><title>A page</title><p>Hello".to_owned(),
    };
    (html, body)
}
