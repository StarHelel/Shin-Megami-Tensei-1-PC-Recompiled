// Pages of the fusion calculator. make_html.py puts engine.js, the data and this file into app.html.
"use strict";
const E = makeEngine(DATA), T = DATA.t, $ = (q, r = document) => r.querySelector(q), app = $("#app");
const BY = {}, SK = {};
DATA.demons.forEach(d => { BY[d.id] = d; });
DATA.skills.forEach(s => { SK[s.site] = s; });
BY[E.PASCAL] = { id: E.PASCAL, race: -1, lvl: 0, lc: 1, game: "Pascal", site: "Pascal", event: true };
// The Android app's page has <html class="touch">: cards instead of tables, a bar at the bottom, taps instead of hover.
const TOUCH = document.documentElement.classList.contains("touch");
const LIST = DATA.demons.filter(d => d.site), IDS = LIST.map(d => d.id);

let mode = "game";
try { mode = (window.SETTINGS && window.SETTINGS.names) || localStorage.getItem("names") || mode; } catch (e) { /* no storage */ }
const esc = s => String(s).replace(/[&<>"]/g, c => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;" }[c]));
const nm = d => d[mode] || d.game, N = id => esc(nm(BY[id])), rn = r => r < 0 ? "Story" : DATA.races[r][mode], RN = r => esc(rn(r));
const other = d => d[mode === "game" ? "site" : "game"];
const fold = s => s.toLowerCase().replace(/[^a-z0-9]/g, "");
const hit = (d, q) => !q || fold(d.game).includes(q) || fold(d.site || "").includes(q) ||
  (d.race >= 0 && (fold(DATA.races[d.race].game).includes(q) || fold(DATA.races[d.race].site).includes(q)));
const LC = ["law", "neu", "cha"], LCN = ["Law", "Neutral", "Chaos"];
const num = n => n.toLocaleString("en"), pct = p => (p * 100).toFixed(p < 0.1 ? 1 : 0) + "%";
const item = i => i ? (mode === "game" && DATA.items[i]) || i : "None";
const ABBR = "WG GS SF OG SE ME DG NW BG HB SP LO DF NF FA FL DK DW WB WO DO TS BM MS GA PG DT PD VW DB PO GO ES CO AP MC".split(" ");
const ab = r => mode === "game" ? ABBR[r] : DATA.races[r].site.slice(0, 4);
const POOL = E.randomPool();

/* ---------- story conditions: what each flag the game checks stands for ---------- */
const COND = {
  28: { t: "Cerberus regained his mind", h: "Finish the event at Tokyo Destiny Land where Cerberus comes back to his senses." },
  71: { t: "Take-Minakata defeated", h: "Defeat Take-Minakata in Ozawa's office." },
  119: { t: "Niou defeated", h: "Defeat Niou at Sugamo Prison. If you skip that fight, he stays locked." },
  197: { t: "Cathedral B7F event", h: "Finish the event on Cathedral B7F. <b>Law:</b> use the Angel Ring. <b>Neutral:</b> defeat Chaos Hero and Lilith. <b>Chaos:</b> talk to Chaos Hero." },
  201: { t: "Vishnu defeated", h: "Defeat Vishnu at the Tokyo Government Office. If he joins you instead (Law), he stays locked." },
  202: { t: "Ravana defeated", h: "Defeat Ravana at the Tokyo Government Office. If he joins you instead (Chaos), he stays locked." },
  208: { t: "Beelzebub defeated or recruited", h: "Face Beelzebub at the Western Manor. Defeating him or recruiting him both count." },
};
const C = f => { // the condition's text, with the demon's name as the user wants to read it
  const x = COND[f], r = s => s.replace(/Take-Minakata/g, nm(BY[27]));
  return { t: r(x.t), h: r(x.h) };
};
const needList = m => E.FLAGS.filter((f, i) => m >> i & 1);
const tags = m => needList(m).map(f => `<span class="tag w" title="${esc(C(f).h.replace(/<[^>]+>/g, ""))}">Needs: ${C(f).t}</span>`).join(" ");
const ul = x => `<ul>${x.map(y => `<li>${y}</li>`).join("")}</ul>`;
function general(d) {
  const L = [`Your hero must be at least <b>level ${d.lvl}</b>.`];
  if (d.lc === 0) L.push("Your hero cannot be <b>Chaos</b>, because this is a Law demon.");
  if (d.lc === 2) L.push("Your hero cannot be <b>Law</b>, because this is a Chaos demon.");
  L.push("You must not already have this demon.");
  return L;
}

/* ---------- recipes ---------- */
// Between two dark demons of equal level, the first one picked decides.
const tie = (a, b) => E.race[a] >= 25 && E.race[b] >= 25 && E.lvl[a] === E.lvl[b] && E.race[a] !== E.race[b];
const isEl = i => i >= 62 && i <= 69, usable = IDS.filter(i => E.lockIn[i] !== -1);
function pairs(target) { // every pair that can give `target`
  const R = [];
  for (let i = 0; i < usable.length; i++) for (let j = i + 1; j < usable.length; j++) {
    const a = usable[i], b = usable[j];
    if (E.isRandom2(a, b)) {
      const n = E.odds2(a, b)[target];
      if (n) R.push({ i: [a, b], m: E.lockOut[target] | lockBits(a) | lockBits(b), p: n / 32 });
      continue;
    }
    const t = tie(a, b);
    if (E.fast2(a, b) === target) R.push({ i: [a, b], m: E.needs(), o: t });
    if (t && E.fast2(b, a) === target) R.push({ i: [b, a], m: E.needs(), o: t });
  }
  return R;
}
const lockBits = id => Math.max(0, E.lockIn[id]);
/** Every triple whose result passes `test`; `fix`: one ingredient is given. Packed: a | b<<8 | c<<16, sign: pick order matters. */
function trios(test, fix) {
  const R = [], M = [], O = [], U = usable, n = U.length;
  const add = (a, b, c, o) => {
    const r = E.fast3(a, b, c);
    if (test(r)) { R.push(a | b << 8 | c << 16 | (o ? 1 << 31 : 0)); M.push(E.needs()); O.push(r); }
  };
  const one = (a, b, c) => {
    if (isEl(a) + isEl(b) + isEl(c) === 1) {
      const e = isEl(a) ? a : isEl(b) ? b : c, x = e === a ? b : a, y = e === c ? b : c;
      if (tie(x, y)) { add(x, y, e, 1); add(y, x, e, 1); return; }
    }
    add(a, b, c, 0);
  };
  if (fix !== undefined) {
    for (let i = 0; i < n; i++) for (let j = i + 1; j < n; j++) if (U[i] !== fix && U[j] !== fix) one(fix, U[i], U[j]);
  } else {
    for (let i = 0; i < n; i++) for (let j = i + 1; j < n; j++) for (let k = j + 1; k < n; k++) one(U[i], U[j], U[k]);
  }
  return { R, M, O };
}

/* ---------- navigation ---------- */
const PAGES = [["demons", "Demons"], ["calc", "Calculator"], ["skills", "Skills"], ["races", "Race Chart"], ["triple", "Triple Chart"], ["rules", "How Fusion Works"]];
const ICON = { // bottom bar of the touch version
  demons: "M4 6h16M4 12h16M4 18h10", calc: "M12 5v14M5 12h14", skills: "M13 3 5 14h6l-1 7 8-11h-6z",
  races: "M4 4h16v16H4zM4 10h16M10 4v16", rules: "M6 4h11a1 1 0 0 1 1 1v15H7a2 2 0 0 1-2-2V5a1 1 0 0 1 1-1zM9 8h6M9 12h6",
};
const BAR = [["demons", "Demons", ["demon"]], ["calc", "Calculator", []], ["skills", "Skills", []], ["races", "Charts", ["triple"]], ["rules", "Rules", []]];
const V = { page: "demons", demon: null, list: { q: "", sort: "race", race: "", lc: "", cond: false }, calc: [null, null, null], tab: "f2", sq: "", sel: "", ssort: "element" };
const back = [], main = $("#main");
function go(p, x = {}) {
  back.push({ page: V.page, demon: V.demon, tab: V.tab, y: main.scrollTop });
  if (back.length > 200) back.shift();
  Object.assign(V, { page: p }, x);
  draw(); main.scrollTop = 0;
}
function goBack() { // false: nothing to go back to
  if (TOUCH) {
    hideTip();
    if (sheet) { closeSheet(); return true; }
  }
  const b = back.pop();
  if (!b) return false;
  V.page = b.page; V.demon = b.demon; V.tab = b.tab;
  draw(); main.scrollTop = b.y;
  return true;
}
window.appBack = goBack; // Android's back button (MainActivity.java)
$("#back").onclick = goBack;
addEventListener("keydown", e => {
  if (e.altKey && e.key === "ArrowLeft") { e.preventDefault(); goBack(); }
  if (e.ctrlKey && e.key === "f" && $("input[type=search]")) { e.preventDefault(); $("input[type=search]").focus(); }
  if (e.key === "Enter" && e.target.matches("tr[data-d]")) e.target.click();
});
addEventListener("mouseup", e => { if (e.button === 3) { e.preventDefault(); goBack(); } });
if (TOUCH) [...$("#names").options].forEach((o, i) => { o.textContent = ["Game names", "Site names"][i]; });
$("#names").value = mode;
$("#names").onchange = e => {
  mode = e.target.value;
  try { localStorage.setItem("names", mode); } catch (x) { /* no storage */ }
  if (window.saveSettings) window.saveSettings(JSON.stringify({ names: mode }));
  draw();
};
document.addEventListener("click", e => {
  const b = e.target.closest("[data-d]");
  if (b) go("demon", { demon: +b.dataset.d, tab: "f2" });
});
const link = id => {
  const d = BY[id];
  return `<button class="lnk" ${d.site && !d.event ? `data-d="${id}"` : ""}><span class="nm ${LC[d.lc]}">${esc(nm(d))}</span><small>${RN(d.race)}${d.lvl ? " " + d.lvl : ""}</small></button>`;
};
function seg(el, cur, set) {
  el.querySelectorAll("button").forEach(b => {
    b.onclick = () => { el.querySelectorAll("button").forEach(x => x.classList.toggle("on", x === b)); set(b.dataset.s); };
    b.classList.toggle("on", b.dataset.s === cur);
  });
}
const segHtml = (id, L) => `<label>Sort by <span class="seg" id="${id}">${L.map(([k, t]) => `<button data-s="${k}">${t}</button>`).join("")}</span></label>`;
/* ---------- touch version: hints on tap, full-screen demon picker ---------- */
let tip = null, tipTm = 0, sheet = null;
function hideTip() { if (tip) { tip.remove(); tip = null; clearTimeout(tipTm); } }
function showTip(text) {
  hideTip();
  tip = document.createElement("div"); tip.className = "tip"; tip.setAttribute("role", "status"); tip.textContent = text;
  document.body.append(tip);
  tipTm = setTimeout(hideTip, 6000);
}
function closeSheet() { if (sheet) { sheet.remove(); sheet = null; } }
function pickSheet(title, list, done) {
  closeSheet();
  sheet = document.createElement("div"); sheet.className = "sheet";
  sheet.innerHTML = `<div class="shead"><button class="btn" aria-label="Close">&#8592;</button><input type="search" placeholder="${title}: name or race" aria-label="Search" autocomplete="off" autocapitalize="off" spellcheck="false"></div><div class="slist"></div>`;
  const inp = $("input", sheet), box = $(".slist", sheet);
  const fill = () => {
    const q = fold(inp.value);
    box.innerHTML = list.filter(d => hit(d, q)).map(d => `<button data-k="${d.id}"><span class="lv">${d.lvl || "–"}</span><span><b class="${LC[d.lc]}">${esc(nm(d))}</b><small>${d.event ? "story event" : RN(d.race)}</small></span></button>`).join("") || '<div class="empty">No demon found.</div>';
    box.scrollTop = 0;
  };
  inp.oninput = fill;
  $(".btn", sheet).onclick = closeSheet;
  box.onclick = e => { const b = e.target.closest("[data-k]"); if (b) { closeSheet(); done(+b.dataset.k); } };
  fill();
  document.body.append(sheet);
}
if (TOUCH) {
  document.addEventListener("click", e => {
    const t = e.target.closest("[title]");
    if (t && !e.target.closest("[data-d],select,input,header")) showTip(t.title); else hideTip();
  });
  main.addEventListener("scroll", hideTip, { passive: true });
}
function drawTouchNav() {
  $("#nav").innerHTML = BAR.map(([k, t, more]) => `<button data-p="${k}" class="${V.page === k || more.includes(V.page) ? "on" : ""}"><svg viewBox="0 0 24 24" aria-hidden="true"><path d="${ICON[k]}"/></svg>${t}</button>`).join("");
  $("#ttl").textContent = V.page === "demon" ? nm(BY[V.demon]) : V.page === "races" ? "Race Chart" : V.page === "triple" ? "Triple Chart" : PAGES.find(p => p[0] === V.page)[1];
}
const chartTabs = () => TOUCH ? `<div class="seg wide">${[["races", "Two demons"], ["triple", "Three demons"]].map(([k, t]) => `<button class="${V.page === k ? "on" : ""}" onclick="V.page='${k}';draw();main.scrollTop=0">${t}</button>`).join("")}</div>` : "";
function draw() {
  $("#nav").innerHTML = PAGES.map(([k, t]) => `<button data-p="${k}" class="${V.page === k || (k === "demons" && V.page === "demon") ? "on" : ""}">${t}</button>`).join("");
  if (TOUCH) drawTouchNav();
  $("#nav").querySelectorAll("button").forEach(b => { b.onclick = () => go(b.dataset.p); });
  $("#back").disabled = !back.length;
  ({ demons: pDemons, demon: pDemon, calc: pCalc, skills: pSkills, races: pRaces, triple: pTriple, rules: pRules })[V.page]();
}

/* ---------- demon list ---------- */
const SPECIAL = new Set([139, 12, 34, 236]);
const outNeed = id => E.lockOut[id] > 0 ? needList(E.lockOut[id]) : [];
const inNeed = id => E.lockIn[id] > 0 ? needList(E.lockIn[id]) : [];
const hasCond = d => E.lockOut[d.id] !== 0 || E.lockIn[d.id] !== 0 || SPECIAL.has(d.id);
function badge(d) {
  if (E.lockOut[d.id] === -1) return '<span class="tag w">Recruit only</span>';
  const f = outNeed(d.id);
  if (f.length) return `<span class="tag w">${C(f[0]).t}</span>`;
  return SPECIAL.has(d.id) ? '<span class="tag">Special recipe</span>' : "";
}
const RES = { d: "Drain", r: "Repel", R: "Repel", n: "Null", 1: "12%", 2: "25%", 3: "37%", s: "50%", 5: "62%", 6: "75%", 7: "87%", "-": "100%", w: "150%", W: "200%", x: "250%", X: "300%" };
const RS = { d: "Dr", r: "Rp", R: "Rp", n: "Nu", 1: "12", 2: "25", 3: "37", s: "50", 5: "62", 6: "75", 7: "87", "-": "·", w: "150", W: "200", x: "250", X: "300" };
const rc = c => "drRn123s".includes(c) ? "good" : "wWxX".includes(c) ? "bad" : "";
const RE = ["Sword", "Gun", "Fire", "Ice", "Elec", "Force", "Nerve", "Expel", "Death", "Curse", "Bind", "Rush", "Punch", "Flying"];
const ST = ["St", "In", "Ma", "Vi", "Ag", "Lu"];
function pDemons() {
  const o = V.list;
  app.innerHTML = `<div class="bar"><input type="search" id="q" placeholder="Search by name or race" value="${esc(o.q)}" class="q" style="width:210px" aria-label="Search demons">
  ${segHtml("sort", [["race", "Race"], ["lvl", "Level"], ["name", "Name"]])}
  <select id="race" aria-label="Race"><option value="">All races</option>${DATA.races.map((r, i) => `<option value="${i}" ${o.race === String(i) ? "selected" : ""}>${RN(i)}</option>`).join("")}</select>
  <select id="lc" aria-label="Alignment"><option value="">All alignments</option>${LCN.map((t, i) => `<option value="${i}" ${o.lc === String(i) ? "selected" : ""}>${t}</option>`).join("")}</select>
  <label><input type="checkbox" id="cond" ${o.cond ? "checked" : ""}> Only with special conditions</label><span class="count" id="cnt"></span></div>
  <table class="cards dl"><thead><tr><th>Race</th><th class="n">Lvl</th><th>Name</th><th>Condition</th><th class="n">HP</th><th class="n">MP</th>${ST.map(x => `<th class="n hide">${x}</th>`).join("")}${RE.map(x => `<th class="n res14" title="Damage taken: ${x}">${x.slice(0, 3)}</th>`).join("")}</tr></thead><tbody id="rows"></tbody></table>`;
  const fill = () => {
    const q = fold(o.q), byName = (a, b) => nm(a).localeCompare(nm(b));
    const L = LIST.filter(d => hit(d, q) && (o.race === "" || d.race === +o.race) && (o.lc === "" || d.lc === +o.lc) && (!o.cond || hasCond(d)));
    L.sort(o.sort === "race" ? (a, b) => a.race - b.race || b.lvl - a.lvl || byName(a, b) : o.sort === "lvl" ? (a, b) => a.lvl - b.lvl || a.race - b.race || byName(a, b) : byName);
    let last = -1, h = "";
    for (const d of L) {
      if (o.sort === "race" && d.race !== last) {
        last = d.race;
        const n = L.filter(x => x.race === last).length;
        h += `<tr class="race"><td colspan="26">${RN(last)}<small>${n} demon${n > 1 ? "s" : ""}</small></td></tr>`;
      }
      h += `<tr class="go" tabindex="0" data-d="${d.id}"><td class="c-race">${RN(d.race)}</td><td class="n c-lvl">${d.lvl}</td><td class="c-name"><b class="${LC[d.lc]}" title="${LCN[d.lc]}">${esc(nm(d))}</b></td><td class="c-cond">${badge(d)}</td><td class="n c-hp">${d.hp}</td><td class="n c-hp">${d.mp}</td>${d.stats.map(x => `<td class="n hide">${x}</td>`).join("")}${[...d.resists].map((c, i) => `<td class="n res14 ${rc(c)}" title="${RE[i]}: ${RES[c]}">${RS[c]}</td>`).join("")}</tr>`;
    }
    $("#rows").innerHTML = h || '<tr><td colspan="26" class="empty">No demon matches these filters.</td></tr>';
    $("#cnt").textContent = `${L.length} of ${LIST.length} demons`;
  };
  seg($("#sort"), o.sort, s => { o.sort = s; fill(); });
  $("#q").oninput = e => { o.q = e.target.value; fill(); };
  $("#race").onchange = e => { o.race = e.target.value; fill(); };
  $("#lc").onchange = e => { o.lc = e.target.value; fill(); };
  $("#cond").onchange = e => { o.cond = e.target.checked; fill(); };
  fill();
}

/* ---------- demon page ---------- */
function condCard(d) {
  if (E.lockOut[d.id] === -1) return `<div class="card cond"><h3>Cannot be made by fusion</h3>The game never gives a ${RN(d.race)} as a fusion result. You can only recruit ${esc(nm(d))} in battle.</div>`;
  const L = outNeed(d.id).map(f => `<b>${C(f).t}.</b> ${C(f).h}`);
  if (d.id === 139) L.push("<b>Story fusion:</b> Pascal fused with any demon becomes Cerberus. This fusion ignores the limits listed below.");
  if (d.id === 12) L.push(`<b>Special pair:</b> ${N(72)} + ${N(53)}.`);
  if (d.id === 34) L.push(`<b>Special triple:</b> ${[35, 36, 37].map(N).join(" + ")}.`);
  if (d.id === 236) L.push(`<b>Special triple:</b> three different ${RN(33)} demons, none of them ${esc(nm(d))}.`);
  if (E.lockIn[d.id] === -1) L.push(`${esc(nm(d))} can never be used as an ingredient.`);
  inNeed(d.id).forEach(f => L.push(`<b>As an ingredient:</b> ${C(f).h}`));
  return (L.length ? `<div class="card cond"><h3>Special conditions, besides the recipe</h3>${ul(L)}</div>` : "") +
    `<div class="card"><h3>Always required</h3>${ul(general(d))}</div>`;
}
const cost = s => s.cost > 1000 ? s.cost - 1000 + " MP" : "–";
const box = (k, v, c = "") => `<div class="st"><small>${k}</small><span class="${c}">${v}</span></div>`;
let cache = {};
function pDemon() {
  const d = BY[V.demon], o = other(d), ld = { l: "Light", n: "Neutral", d: "Dark" }[d.align[0].toLowerCase()];
  app.innerHTML = `<h2 class="${LC[d.lc]}">${esc(nm(d))}</h2><div class="sub">${RN(d.race)} · Level ${d.lvl} · ${ld === LCN[d.lc] ? ld : ld + "-" + LCN[d.lc]}${o !== nm(d) ? ` · also called ${esc(o)}` : ""}</div>
  ${TOUCH && E.lockOut[d.id] !== -1 ? `<button class="btn jump" onclick="$('#tabs').scrollIntoView({behavior:'smooth'})">See the recipes &#8595;</button>` : ""}<div class="grid"><div>${condCard(d)}</div>
  <div class="card"><h3>Stats</h3><div class="stats">${box("HP", d.hp)}${box("MP", d.mp)}${box("CP", d.cp)}${ST.map((k, i) => box(k, d.stats[i])).join("")}</div>
  <div class="stats" style="margin-top:8px">${["Attack", "Min hits", "Max hits", "Phys. atk", "Phys. hit", "Defense", "Evasion", "Mag. atk", "Mag. hit"].map((k, i) => box(k, d.atks[i])).join("")}</div><div class="sub" style="margin:10px 0 0">Drop: ${esc(item(d.drop))}</div></div>
  <div class="card"><h3>Damage taken</h3><div class="stats">${[...d.resists].map((c, i) => box(RE[i], RES[c], rc(c))).join("")}</div></div></div>
  <div class="card"><h3>Skills</h3>${d.skills.length ? `<table class="cards ds"><tbody>${d.skills.map(k => { const s = SK[k]; return `<tr><td><b>${esc(s[mode])}</b></td><td>${s.element}</td><td>${cost(s)}</td><td>${s.power ? "Power " + s.power : ""}</td><td>${esc(s.effect || "")}</td><td>${esc(s.target || "")}</td></tr>`; }).join("")}</tbody></table>` : '<span class="sub">No skills.</span>'}</div>
  <div class="tabs" id="tabs" role="tablist"></div><div id="rec"></div>`;
  const no = E.lockOut[d.id] === -1, nouse = E.lockIn[d.id] === -1;
  const TB = [["f2", "How to fuse: 2 demons", no], ["f3", "How to fuse: 3 demons", no], ["fr", "Random 3-demon", !POOL.includes(d.id)],
    ["u2", "Use with 1 demon", nouse], ["u3", "Use with 2 demons", nouse]].filter(x => !x[2]);
  if (!TB.length) return;
  if (!TB.some(t => t[0] === V.tab)) V.tab = TB[0][0];
  const show = () => {
    $("#tabs").innerHTML = TB.map(([k, t]) => `<button role="tab" data-t="${k}" class="${V.tab === k ? "on" : ""}">${t}</button>`).join("");
    $("#tabs").querySelectorAll("button").forEach(b => { b.onclick = () => { V.tab = b.dataset.t; show(); }; });
    if (TOUCH) { const on = $("#tabs .on"); $("#tabs").scrollLeft = on.offsetLeft - 16; }
    $("#rec").innerHTML = '<div class="empty">Working out the recipes…</div>';
    const t = V.tab;
    const work = () => { if (V.page === "demon" && V.demon === d.id && V.tab === t) table(d, t, recipes(d, t)); };
    if (TOUCH) requestAnimationFrame(() => setTimeout(work, 0)); else setTimeout(work, 0); // phones: paint the message first
  };
  show();
}
function recipes(d, tab) {
  const key = d.id + tab;
  if (cache[key]) return cache[key];
  if (Object.keys(cache).length > 12) cache = {};
  let rows, fails = 0;
  if (tab === "f2") rows = pairs(d.id);
  else if (tab === "f3") rows = trios(r => r === d.id);
  else if (tab === "fr") rows = trios(r => r === E.RANDOM);
  else if (tab === "u3") rows = trios(r => { if (r === E.FAIL) fails++; return r !== E.FAIL; }, d.id);
  else {
    rows = [];
    for (const b of usable) if (b !== d.id) {
      if (E.isRandom2(d.id, b)) {
        const odds = E.odds2(d.id, b);
        if (Object.keys(odds).every(r => +r === E.FAIL)) fails++;
        else rows.push({ i: [d.id, b], m: lockBits(d.id) | lockBits(b), odds, r: 0 });
        continue;
      }
      const t = tie(d.id, b);
      for (const p of t ? [[d.id, b], [b, d.id]] : [[d.id, b]]) {
        const r = E.fast2(p[0], p[1]);
        if (r === E.FAIL) fails++; else rows.push({ i: p, m: E.needs(), r, o: t });
      }
    }
  }
  rows.fails = fails;
  return (cache[key] = rows);
}
const unpack = (R, x) => { const v = R.R[x]; return { i: [v & 255, v >> 8 & 255, v >> 16 & 255], m: R.M[x], r: R.O[x], o: v < 0 }; };
const oddsHtml = odds => `<div class="chips">${Object.entries(odds).sort((a, b) => b[1] - a[1]).map(([k, c]) => `${+k === E.FAIL ? '<span class="tag">Cannot fuse</span>' : link(+k)}<span class="tag">${pct(c / 32)}</span>`).join("")}</div>`;
function table(d, tab, R) {
  const tri = !!R.R, use = tab[0] === "u", n = tri ? R.R.length : R.length, get = x => tri ? unpack(R, x) : R[x];
  const o = { q: "", max: "", sort: use ? "res" : "sum", cond: false }, PP = 100, lv = E.lvl;
  let page = 0, ix = [];
  const intro = {
    f2: "", f3: "The order of the three demons does not matter, unless a recipe says so.",
    fr: `These triples give a random demon. All ${POOL.length} possible demons are equally likely, so each try has a <b>1 in ${POOL.length}</b> chance of giving ${esc(nm(d))}.`,
    u2: "What you get by adding one more demon.", u3: "What you get by adding two more demons.",
  }[tab];
  $("#rec").innerHTML = `${intro ? `<div class="sub" style="margin-bottom:10px">${intro}${R.fails ? ` ${num(R.fails)} combination${R.fails > 1 ? "s" : ""} cannot be fused and ${R.fails > 1 ? "are" : "is"} not listed.` : ""}</div>` : ""}
  <div class="bar"><input type="search" id="rq" placeholder="Filter: ingredient${use ? " or result" : ""}" class="q" style="width:220px" aria-label="Filter recipes" title="Separate several demons with a comma">
  <label>Ingredients up to level <input id="rm" type="number" min="1" max="99" style="width:74px"></label>
  <label>Sort by <select id="rs">${use ? '<option value="res">Result level, high to low</option><option value="resl">Result level, low to high</option>' : ""}<option value="sum">Lowest total level</option><option value="max">Lowest top level</option><option value="race">Ingredient race</option></select></label>
  <label><input type="checkbox" id="rc"> Hide recipes with story conditions</label><span class="count" id="rn"></span></div>
  <table class="cards rec"><thead id="rh"></thead><tbody id="rb"></tbody></table><div class="pager" id="rp"></div>`;
  const top = r => r.odds ? Math.max(...Object.keys(r.odds).map(x => +x === E.FAIL ? 0 : lv[+x])) : r.r === E.RANDOM ? -1 : lv[r.r];
  const filter = () => {
    const S = o.q.split(/[,+]/).map(fold).filter(Boolean).map(t => {
      const s = new Uint8Array(512);
      LIST.forEach(x => { if (hit(x, t)) s[x.id] = 1; });
      return s;
    });
    const mx = +o.max || 999, K = new Float64Array(n);
    ix = [];
    for (let x = 0; x < n; x++) {
      const r = get(x), I = use ? r.i.filter(y => y !== d.id) : r.i;
      if ((o.cond && r.m) || I.some(y => lv[y] > mx)) continue;
      if (S.length && !S.every(s => I.some(y => s[y]) || (use && (r.odds ? Object.keys(r.odds).some(y => s[+y]) : s[r.r])))) continue;
      let sum = 0, m = 0, race = 0;
      for (const y of I) { sum += lv[y]; if (lv[y] > m) m = lv[y]; race = race * 256 + y; }
      const t = use ? top(r) : 0;
      K[x] = o.sort === "sum" ? sum * 1000 + m : o.sort === "max" ? m * 1000 + sum : o.sort === "race" ? race : (o.sort === "res" ? 200 - t : t < 0 ? 999 : t) * 1000 + sum;
      ix.push(x);
    }
    ix.sort((a, b) => K[a] - K[b] || a - b);
    page = 0; show();
  };
  const result = r => r.odds ? oddsHtml(r.odds) : r.r === E.RANDOM ? `<span class="tag">Random: 1 of ${POOL.length} demons</span>` : link(r.r);
  const show = () => {
    const chance = tab === "f2" && R.some(r => r.p), k = (tri ? 3 : 2) - (use ? 1 : 0);
    $("#rh").innerHTML = `<tr>${Array.from({ length: k }, (_, i) => `<th>${use ? "Add" : "Ingredient " + (i + 1)}</th>`).join("")}${use ? "<th>Result</th>" : ""}${chance ? "<th>Chance</th>" : ""}<th>Notes</th></tr>`;
    $("#rb").innerHTML = ix.slice(page * PP, page * PP + PP).map(x => {
      const r = get(x), L = use ? r.i.filter(y => y !== d.id) : r.i;
      return `<tr>${L.map(y => `<td class="c-ing">${link(y)}</td>`).join("")}${use ? `<td class="c-res">${result(r)}</td>` : ""}${chance ? `<td class="c-pct${r.p ? "" : " sure"}">${r.p ? pct(r.p) : "Always"}</td>` : ""}<td class="c-note">${tags(r.m)}${r.o ? ` <span class="tag" title="Two dark demons of equal level: the first one picked decides the result">Pick in this order: ${r.i.map(N).join(", ")}</span>` : ""}</td></tr>`;
    }).join("") || `<tr><td colspan="5" class="empty">${n ? "No recipe matches these filters." : "No recipe gives this demon."}</td></tr>`;
    $("#rn").textContent = ix.length === n ? `${num(n)} recipe${n === 1 ? "" : "s"}` : `${num(ix.length)} of ${num(n)} recipes`;
    const P = Math.ceil(ix.length / PP);
    $("#rp").innerHTML = P > 1 ? `<button class="btn" data-g="0">First</button><button class="btn" data-g="${page - 1}">Previous</button>Page ${num(page + 1)} of ${num(P)}<button class="btn" data-g="${page + 1}">Next</button><button class="btn" data-g="${P - 1}">Last</button>` : "";
    $("#rp").querySelectorAll("button").forEach((b, i) => {
      b.disabled = i < 2 ? page === 0 : page === P - 1;
      b.onclick = () => { page = +b.dataset.g; show(); $("#tabs").scrollIntoView(); };
    });
  };
  let tm;
  const later = () => { clearTimeout(tm); tm = setTimeout(filter, n > 2e5 ? 350 : 60); };
  $("#rq").oninput = e => { o.q = e.target.value; later(); };
  $("#rm").oninput = e => { o.max = e.target.value; later(); };
  $("#rs").value = o.sort;
  $("#rs").onchange = e => { o.sort = e.target.value; filter(); };
  $("#rc").onchange = e => { o.cond = e.target.checked; filter(); };
  filter();
}

/* ---------- calculator ---------- */
function pCalc() {
  app.innerHTML = `<h2>Calculator</h2><div class="sub">Pick two or three demons to see what they become.</div><div class="calc">${[0, 1, 2].map(i => `<div class="slot"><label for="s${i}">Demon ${i + 1}${i > 1 ? " (optional)" : ""}</label><div class="in"><div class="pickwrap"><input id="s${i}" autocomplete="off" placeholder="Type a name"></div><button class="btn" data-x="${i}" aria-label="Clear demon ${i + 1}">✕</button></div><div class="sub" id="i${i}" style="margin:5px 2px 0"></div></div>`).join("")}</div><div id="out"></div>`;
  const opts = LIST.concat(BY[E.PASCAL]).sort((a, b) => nm(a).localeCompare(nm(b)));
  [0, 1, 2].forEach(i => {
    const inp = $("#s" + i);
    let drop = null, cur = 0, L = [];
    const text = () => V.calc[i] === null ? "" : nm(BY[V.calc[i]]);
    const close = () => { if (drop) { drop.remove(); drop = null; } };
    const set = id => { V.calc[i] = id; inp.value = text(); close(); out(); };
    const open = all => {
      const q = all ? "" : fold(inp.value);
      L = opts.filter(d => hit(d, q) && !V.calc.some((x, j) => j !== i && x === d.id));
      cur = 0;
      if (!drop) { drop = document.createElement("div"); drop.className = "pick"; inp.parentNode.append(drop); }
      drop.innerHTML = L.map((d, k) => `<div data-k="${k}" class="${k ? "" : "on"}"><span class="${LC[d.lc]}">${esc(nm(d))}</span><small>${d.event ? "story event" : RN(d.race) + " " + d.lvl}</small></div>`).join("") || "<div>No demon found</div>";
      drop.onmousedown = e => { e.preventDefault(); const t = e.target.closest("[data-k]"); if (t) set(L[+t.dataset.k].id); };
    };
    inp.value = text();
    if (TOUCH) {
      inp.readOnly = true; inp.placeholder = "Tap to choose";
      inp.onclick = () => pickSheet("Demon " + (i + 1), opts.filter(d => !V.calc.some((x, j) => j !== i && x === d.id)), set);
      $(`[data-x="${i}"]`).onclick = () => set(null);
      return;
    }
    inp.onfocus = () => { inp.select(); open(true); };
    inp.oninput = () => open(false);
    inp.onblur = () => { close(); inp.value = text(); };
    inp.onkeydown = e => {
      if (!drop) return;
      if (e.key === "ArrowDown" || e.key === "ArrowUp") {
        e.preventDefault();
        cur = Math.max(0, Math.min(L.length - 1, cur + (e.key === "ArrowDown" ? 1 : -1)));
        [...drop.children].forEach((c, k) => c.classList.toggle("on", k === cur));
        drop.children[cur].scrollIntoView({ block: "nearest" });
      }
      if (e.key === "Enter" && L[cur]) { set(L[cur].id); if (i < 2) $("#s" + (i + 1)).focus(); }
      if (e.key === "Escape") close();
    };
    $(`[data-x="${i}"]`).onclick = () => set(null);
  });
  function out() {
    [0, 1, 2].forEach(i => {
      const d = V.calc[i] === null ? null : BY[V.calc[i]];
      $("#i" + i).textContent = d ? d.event ? "Story event demon" : `${rn(d.race)} · Level ${d.lvl} · ${LCN[d.lc]}` : "";
    });
    const P = V.calc.filter(x => x !== null);
    if (P.length < 2) { $("#out").innerHTML = '<div class="card empty">Choose at least two demons.</div>'; return; }
    const R = calc(P), fl = needList(R.m);
    $("#out").innerHTML = `<div class="card"><h3>Result</h3><div class="res">${R.html}</div><p class="sub" style="margin:8px 0 0">${R.why}</p></div>` +
      (fl.length ? `<div class="card cond"><h3>Special conditions, besides the recipe</h3>${ul(fl.map(f => `<b>${C(f).t}.</b> ${C(f).h}`))}</div>` : "") +
      (R.req ? `<div class="card"><h3>Always required</h3>${ul(R.req)}</div>` : "");
  }
  out();
}
function calc(P) {
  const two = P.length === 2, story = P.includes(E.PASCAL), dark = P.some(x => E.race[x] >= 25), el = P.filter(isEl).length;
  const fail = why => ({ m: 0, html: "Cannot be fused", why });
  const bad = P.find(x => E.lockIn[x] === -1);
  if (bad !== undefined && !story) return fail(`${N(bad)} can never be used as an ingredient.`);
  if (two && E.isRandom2(P[0], P[1])) {
    const o = E.odds2(P[0], P[1]);
    if (Object.keys(o).every(r => +r === E.FAIL)) return fail("No demon is strong enough for this fusion with a human.");
    return { m: lockBits(P[0]) | lockBits(P[1]), html: `<div class="odds">${oddsHtml(o)}</div>`, req: ["The usual limits apply to the demon you get: level, alignment and not having it already."], why: `Fusion with ${RN(E.race[P[0]] === 23 || E.race[P[0]] === 24 ? E.race[P[0]] : E.race[P[1]])}: the result is random. These are the exact chances.` };
  }
  const r = two ? E.two(P[0], P[1]) : E.three(P[0], P[1], P[2]), m = E.needs();
  if (r === E.FAIL) return fail(two ? "The game has no result for this pair." : "The game has no result for these three demons.");
  if (r === E.RANDOM) return { m, html: `Random: 1 of ${POOL.length} demons`, why: "These families give a random demon, all equally likely. A demon's page has a \"Random 3-demon\" tab when it can come out of these fusions." };
  const same = two && E.tribe[P[0]] === E.tribe[P[1]];
  let why;
  if (story) why = r === E.SLIME ? "Pascal cannot become a second Cerberus." : "Story fusion: Pascal always becomes Cerberus.";
  else if (two && P.includes(E.SLIME)) why = `${N(E.SLIME)} always gives the other demon back.`;
  else if (two && r === 12 && P.includes(72) && P.includes(53)) why = "Special pair.";
  else if (!two && r === 34 && P.every(x => x >= 35 && x <= 37)) why = "Special triple.";
  else if (!two && P.every(x => E.race[x] === 33)) why = `Three ${RN(33)} demons.`;
  else if (!two && P.some(x => E.tribe[x] >= 9)) why = `One of these demons belongs to a race that always turns a triple into ${N(E.SLIME)}.`;
  else if (r === E.SLIME) why = two && dark ? "The levels of these demons do not match, according to the dark fusion rule." : `The result would be one of the ingredients, so it becomes ${N(E.SLIME)}.`;
  else if (two && el === 2) why = "Two elements have a fixed result.";
  else if (two && el) why = `The element moved the demon ${E.lvl[r] > E.lvl[P.find(x => !isEl(x))] ? "up" : "down"} inside its race.`;
  else if (el) why = `Triple with ${["", "one element", "two elements", "three elements"][el]}.`;
  else if (two && dark) why = "Dark fusion rule.";
  else if (same) why = "Two demons of the same family: the result stays in the family.";
  else if (two) why = `${RN(E.race[r])} from the Race Chart, at level ${((E.lvl[P[0]] + E.lvl[P[1]]) >> 1) + 2} or above if there is one.`;
  else why = "Found from the families and the average level of the three demons.";
  if (two && tie(P[0], P[1])) why += ` Both have the same level, so the order matters: picking ${N(P[1])} first gives ${N(E.two(P[1], P[0]))}.`;
  const req = story && r === E.CERBERUS ? ["Nothing else. This story fusion ignores the usual limits."] : two && P.includes(E.SLIME) ? [`Nothing else. Fusions with ${N(E.SLIME)} ignore the usual limits.`] : general(BY[r]);
  return { m, html: link(r), why, req };
}

/* ---------- skills ---------- */
function pSkills() {
  const els = [...new Set(DATA.skills.map(s => s.element))].sort(), who = {};
  LIST.forEach(d => d.skills.forEach(k => (who[k] = who[k] || []).push(d)));
  app.innerHTML = `<div class="bar"><input type="search" id="q" placeholder="Search skills or demons" value="${esc(V.sq)}" class="q" style="width:210px" aria-label="Search skills"><select id="el" aria-label="Element"><option value="">All elements</option>${els.map(e => `<option ${V.sel === e ? "selected" : ""}>${e}</option>`).join("")}</select>
  ${segHtml("so", [["element", "Element"], ["name", "Name"], ["cost", "Cost"], ["power", "Power"]])}<span class="count" id="cnt"></span></div>
  <table class="cards sk"><thead><tr><th>Element</th><th>Name</th><th>Cost</th><th class="n">Power</th><th>Effect</th><th>Target</th><th>Known by</th></tr></thead><tbody id="rows"></tbody></table>`;
  const fill = () => {
    const q = fold(V.sq), byName = (a, b) => a[mode].localeCompare(b[mode]);
    const L = DATA.skills.filter(s => (!V.sel || s.element === V.sel) && (!q || fold(s.game).includes(q) || fold(s.site).includes(q) || (who[s.site] || []).some(d => fold(d.game).includes(q) || fold(d.site).includes(q))));
    L.sort({ name: byName, cost: (a, b) => (a.cost || 0) - (b.cost || 0) || byName(a, b), power: (a, b) => (b.power || 0) - (a.power || 0) || byName(a, b), element: (a, b) => a.element.localeCompare(b.element) || byName(a, b) }[V.ssort]);
    $("#rows").innerHTML = L.map(s => `<tr><td class="s-el">${s.element}</td><td class="s-nm"><b>${esc(s[mode])}</b></td><td class="s-co" style="white-space:nowrap">${cost(s)}</td><td class="n s-po">${s.power || "–"}</td><td class="s-ef">${esc(s.effect || "")}</td><td class="s-ta">${esc(s.target || "")}</td><td class="s-by">${s.enemy ? '<span class="tag">Enemies only</span> ' : ""}<div class="chips">${(who[s.site] || []).sort((a, b) => a.lvl - b.lvl).map(d => link(d.id)).join("")}</div></td></tr>`).join("") || '<tr><td colspan="7" class="empty">No skill matches.</td></tr>';
    $("#cnt").textContent = `${L.length} of ${DATA.skills.length} skills`;
  };
  $("#q").oninput = e => { V.sq = e.target.value; fill(); };
  $("#el").onchange = e => { V.sel = e.target.value; fill(); };
  seg($("#so"), V.ssort, s => { V.ssort = s; fill(); });
  fill();
}

/* ---------- charts ---------- */
const FAM = ["Deities", "Icons", "Nethers", "Aerials", "Dragons", "Avians", "Beasts", "Brutes"];
function hover(t) {
  t.onmouseover = e => {
    const c = e.target.closest("td");
    t.querySelectorAll(".hi").forEach(x => x.classList.remove("hi"));
    if (!c) return;
    [...c.parentNode.cells].forEach(x => x.classList.add("hi"));
    [...t.rows].forEach(r => r.cells[c.cellIndex] && r.cells[c.cellIndex].classList.add("hi"));
  };
}
function elemShift(e, r) {
  const b = T.elem[r * 4 + ((e - 62) >> 1)];
  return [0, 1, -1, -2][(e & 1 ? b : b >> 4) & 15] || 0;
}
function pRaces() {
  const cell = (a, b) => {
    const c = T.race2[a * 25 + b], t = `${rn(a)} + ${rn(b)}: `;
    if (c === 255) return ["no", "–", t + "cannot be fused"];
    if (c & 64) {
      return [["fam", "=", t + "same family, the result stays in the family"], ["sp", "↕", t + "the element moves the demon up or down in rank, see the table below"],
        ["sp", "★", t + "fixed results, see the table below"], ["rnd", "?", t + "random result"], ["rnd", "?", t + "random result"]][c & 15];
    }
    if (c & 128) return ["sp", nm(BY[62 + (c & 15)]).slice(0, 4), t + nm(BY[62 + (c & 15)])];
    return ["", ab(c), t + rn(c)];
  };
  const R = [...Array(25).keys()], els = [62, 63, 64, 65, 66, 67, 68, 69];
  const mv = { 0: ["no", "–"], 1: ["bad", "▼1"], "-1": ["good", "▲1"], "-2": ["good", "▲2"] };
  app.innerHTML = `${chartTabs()}<h2>Race Chart</h2><div class="sub">Result race of two demons. ${TOUCH ? "Tap" : "Point at"} a cell to read it in full. <span class="neu">=</span> same family, <span style="color:var(--warn)">yellow</span> elements, <span style="color:var(--rnd)">?</span> random. Dark races follow other rules, at the bottom of this page.</div>
  <div class="chart"><table id="rt"><thead><tr><th></th>${R.map(r => `<th title="${RN(r)}">${ab(r)}</th>`).join("")}</tr></thead><tbody>${R.map(a => `<tr><th>${RN(a)}</th>${R.map(b => { const [k, t, h] = cell(a, b); return `<td class="${k}" title="${esc(h)}">${t}</td>`; }).join("")}</tr>`).join("")}</tbody></table></div>
  <div class="grid" style="margin-top:16px;grid-template-columns:repeat(auto-fit,minmax(min(100%,520px),1fr))"><div class="card"><h3>Element + demon</h3><div class="sub">How many ranks the demon moves inside its own race.</div><div class="chart" style="max-height:none"><table id="et"><thead><tr><th></th>${els.map(e => `<th title="${N(e)}">${esc(nm(BY[e]).slice(0, 6))}</th>`).join("")}</tr></thead><tbody>${R.filter(r => r < 23 && r !== 10).map(r => `<tr><th>${RN(r)}</th>${els.map(e => { const [k, t] = mv[elemShift(e, r)]; return `<td class="${k}">${t}</td>`; }).join("")}</tr>`).join("")}</tbody></table></div></div>
  <div class="card"><h3>Element + element</h3><table><tbody>${els.flatMap((a, i) => els.slice(i + 1).map(b => `<tr><td>${N(a)} + ${N(b)}</td><td>${link(T.elemPair[(a - 62) * 8 + b - 62])}</td></tr>`)).join("")}</tbody></table></div></div>
  <div class="card"><h3>Dark races</h3><p class="sub">A dark demon with a light or neutral one, and two dark demons of different races, follow the rules in "How Fusion Works". Two dark demons of the same race give:</p><div class="chips">${T.darkSame.map((r, i) => `<span class="tag">${RN(25 + i)} × 2 → ${r === 255 ? "one rank down" : RN(r)}</span>`).join("")}</div></div>`;
  hover($("#rt")); hover($("#et"));
}
function pTriple() {
  let h = "";
  for (let a = 0; a < 8; a++) for (let b = a + 1; b < 8; b++) {
    const p = T.tribePair[a * 8 + b];
    h += `<tr><th>${FAM[a]} + ${FAM[b]}</th>${FAM.map((f, c) => { const q = T.triRace[c * 22 + p]; return `<td class="${q === 255 ? "rnd" : ""}"${TOUCH ? ` title="${FAM[a]} + ${FAM[b]}, then ${f}: ${q === 255 ? "random result" : RN(q)}"` : ""}>${q === 255 ? "Random" : RN(q)}</td>`; }).join("")}</tr>`;
  }
  app.innerHTML = `${chartTabs()}<h2>Triple Chart</h2><div class="sub">The two lowest-level demons choose the row. The highest-level demon chooses the column.</div><div class="chart"><table id="tt"><thead><tr><th>Two lowest levels</th>${FAM.map(f => `<th>${f}</th>`).join("")}</tr></thead><tbody>${h}</tbody></table></div>
  <div class="card" style="margin-top:16px"><h3>Families</h3><table><tbody>${FAM.map((f, t) => `<tr><td><b>${f}</b></td><td>${T.tribeRaces[t].map(RN).join(", ")}</td></tr>`).join("")}</tbody></table></div>`;
  hover($("#tt"));
}
function pRules() {
  const slime = N(E.SLIME);
  app.innerHTML = `<div class="rules"><h2>How Fusion Works</h2><div class="sub">These rules were read from the PlayStation game's own code.</div>
  <h3>Limits that always apply</h3>${ul(["Your hero's level must be equal to or above the result's level.", "A Law hero cannot make Chaos demons, and a Chaos hero cannot make Law demons.", "You cannot make a demon you already have.", `If the result equals one of the ingredients, you get ${slime} instead.`])}
  <h3>Two demons</h3><p>The Race Chart gives the race. The result is the lowest demon of that race at or above the average level + 2, or the top demon if none is high enough.</p>
  ${ul([`<b>Same family:</b> average level + 3. The lowest match among the family's races wins.`,
    `<b>Dark with light or neutral:</b> add the two levels. When the dark demon has the lower level, a total divisible by 7 moves the other demon one rank up. When it does not, a total divisible by 3 moves the dark demon one rank up. Any other total gives ${slime}.`,
    "<b>Two dark demons of different races:</b> the higher-level one moves one rank down. With equal levels, the first one picked decides.",
    `<b>${slime} with another demon:</b> gives the other demon back.`,
    `<b>${RN(23)} and ${RN(24)}:</b> the target level is half the other demon's level plus a random number from 0 to 31.`])}
  <h3>Three demons</h3><p>The Triple Chart gives the race. The target is the average level + 8, minus 4 for each dark ingredient.</p>
  ${ul(["<b>Two lowest from the same family:</b> fuse those two, fuse the result with the third, then move one rank up.",
    "<b>One element:</b> fuse the other two, move one rank up, then fuse with the element.",
    `<b>Two elements:</b> opposite elements (${[62, 63, 64, 65].map(i => N(i) + " and " + N(i + 4)).join(", ")}) change the third demon's rank. Other pairs fuse together first.`,
    "<b>Three elements:</b> fixed results.",
    `<b>${[22, 23, 24, 31, 32, 33, 34, 35].map(RN).join(", ")}:</b> any of these in a triple gives ${slime}. The exception is three different ${RN(33)} demons, which give ${N(236)}.`,
    `<b>"Random" in the chart:</b> one of ${POOL.length} demons, all equally likely.`])}
  <h3>Demons with special conditions</h3>${ul(E.FLAGS.map(f => {
    const c = C(f);
    const who = LIST.filter(d => outNeed(d.id).includes(f) || inNeed(d.id).includes(f)).map(d => esc(nm(d))).join(", ");
    return `<b>${who}</b>${f === 28 ? " (as an ingredient)" : f === 197 ? " (as a result or an ingredient)" : ""}: ${c.h}`;
  }).concat([`<b>${N(0)} and ${N(12)}</b> can never be ingredients.`, `<b>${RN(23)} and ${RN(24)}</b> demons can never be made by fusion. Recruit them in battle.`]))}
  <p class="sub" style="margin-top:20px">Resistances, attack values, drops and skill descriptions come from aqiu384's megaten-fusion-tool (public domain).</p></div>`;
}
draw();
