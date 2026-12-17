// Demon fusion of Shin Megami Tensei (PS1), ported from the game's own code (DATA.BIN overlay, 0x8011ce7c and up).
// validate.py runs the original MIPS code next to this file and compares every pair and a large sample of triples.
"use strict";
function makeEngine(data) {
  const T = data.t, N = 255, FAIL = 255, SLIME = 245, CERBERUS = 139, PASCAL = 308, RANDOM = 254, CORPSES = 236;
  const DARK = 25, ELEMENT = 10, MESSIAN = 23, GAEAN = 24, UNDEAD = 33;
  const race = new Int16Array(512).fill(-1), lvl = new Int16Array(512), tribe = new Int16Array(512);
  data.demons.forEach(d => { race[d.id] = d.race; lvl[d.id] = d.lvl; tribe[d.id] = T.tribe[d.race]; });
  // Conditions: story flags the game checks. `need` collects (as bits) the ones a fusion depends on.
  const FLAGS = [28, 71, 119, 197, 201, 202, 208];
  const bit = new Int16Array(256); FLAGS.forEach((f, i) => { bit[f] = 1 << i; });
  const lockIn = new Int16Array(512), lockOut = new Int16Array(512); // 0 free, -1 never, else flag bit
  for (const [t, o] of [[T.lockIn, lockIn], [T.lockOut, lockOut]])
    for (const id in t) o[id] = t[id] ? bit[t[id]] : -1;
  let have = 0x7f, need = 0, rand = null;

  const ok = (lock, id) => {
    const l = lock[id];
    if (!l) return true;
    if (l < 0) return false;
    need |= l;
    return (have & l) !== 0;
  };
  const isElem = id => id >= 62 && id <= 69;
  function find(L, r, clamp) { // the weakest demon of the race at or above level L
    for (let i = T.first[r + 1] - 1; i >= T.first[r]; i--) if (lvl[i] >= L) return i;
    return clamp ? T.first[r] : -1;
  }
  function lowest(L, races) { // the lowest level among the races' matches
    let best = -1;
    for (const r of races) { const i = find(L, r, false); if (i >= 0 && (best < 0 || lvl[i] < lvl[best])) best = i; }
    return best < 0 ? FAIL : best;
  }
  function shift(id, d) { // d < 0 ranks up, wrapping inside the race
    const a = T.first[race[id]], n = T.first[race[id] + 1] - a;
    return a + (((id - a + d) % n) + n) % n;
  }
  function elem(e, id) { // rank change an element gives to a demon: 0 (cannot), 1, -1, -2
    const b = T.elem[race[id] * 4 + ((e - 62) >> 1)];
    return [0, 1, -1, -2][(e & 1 ? b : b >> 4) & 15] || 0;
  }
  function dark(a, b) {
    if (a === SLIME || b === SLIME) {
      const o = a === SLIME ? b : a;
      return race[o] === MESSIAN || race[o] === GAEAN ? FAIL : o;
    }
    const da = race[a] >= DARK, db = race[b] >= DARK;
    if (da && db) {
      if (race[a] === race[b]) {
        const r = T.darkSame[race[a] - DARK];
        return r === 255 ? shift(Math.min(a, b), 1) : find(((lvl[a] + lvl[b]) >> 1) + 2, r, true);
      }
      return shift(lvl[a] >= lvl[b] ? a : b, 1);
    }
    const D = da ? a : b, L = da ? b : a, s = lvl[a] + lvl[b];
    if (lvl[D] < lvl[L]) return s % 7 ? SLIME : shift(L, -1);
    return s % 3 ? SLIME : shift(D, -1);
  }
  function two(a, b) {
    let r;
    if (a === PASCAL || b === PASCAL) r = CERBERUS;
    else {
      if (!ok(lockIn, a) || !ok(lockIn, b)) return FAIL;
      if ((a === 72 && b === 53) || (a === 53 && b === 72)) return 12;
      if (race[a] >= DARK || race[b] >= DARK) {
        r = dark(a, b);
        if (a === SLIME || b === SLIME) return r;
      } else {
        const c = T.race2[race[a] * 25 + race[b]], half = (lvl[a] + lvl[b]) >> 1;
        if (c === 255) r = FAIL;
        else if (c & 0x40) {
          switch (c & 15) {
            case 0: r = lowest(half + 3, T.tribeRaces[tribe[a]]); break;
            case 1: {
              const e = race[a] === ELEMENT ? a : b, o = e === a ? b : a, s = elem(e, o);
              r = s ? shift(o, s) : FAIL; break;
            }
            case 2: r = T.elemPair[(a - 62) * 8 + b - 62]; break;
            default: {
              const m = (c & 15) === 3 ? MESSIAN : GAEAN, o = race[a] === m ? b : a;
              r = lowest((lvl[o] >> 1) + (rand() & 31), m === MESSIAN ? T.messian : T.gaean);
            }
          }
        } else if (c & 0x80) r = 62 + (c & 15);
        else r = find(half + 2, c, true);
      }
      if (r === FAIL || !ok(lockOut, r)) return FAIL;
    }
    return r === a || r === b ? SLIME : r;
  }
  function three(a, b, c) {
    let r;
    if (a === PASCAL || b === PASCAL || c === PASCAL) r = CERBERUS;
    else {
      if (!ok(lockIn, a) || !ok(lockIn, b) || !ok(lockIn, c)) return FAIL;
      if (race[a] === UNDEAD && race[b] === UNDEAD && race[c] === UNDEAD)
        return a === CORPSES || b === CORPSES || c === CORPSES ? SLIME : CORPSES;
      if (a !== b && b !== c && a !== c && [a, b, c].every(x => x >= 35 && x <= 37)) r = 34;
      else if (tribe[a] >= 9 || tribe[b] >= 9 || tribe[c] >= 9) return SLIME;
      else {
        const n = isElem(a) + isElem(b) + isElem(c);
        r = n === 0 ? tri0(a, b, c) : n === 1 ? tri1(a, b, c) : n === 2 ? tri2(a, b, c) : tri3(a, b, c);
      }
    }
    if (r === a || r === b || r === c) return SLIME;
    return r === FAIL || r === RANDOM || ok(lockOut, r) ? r : FAIL;
  }
  const key = id => lvl[id] * 100 + Math.abs(race[id] - 39);
  function tri0(a, b, c) {
    const bonus = 8 - 4 * ((race[a] >= DARK) + (race[b] >= DARK) + (race[c] >= DARK));
    let t;
    if (key(a) > key(b)) { t = a; a = b; b = t; }
    if (key(b) > key(c)) { t = b; b = c; c = t; }
    if (key(a) > key(b)) { t = a; a = b; b = t; }
    const p = T.tribePair[tribe[a] * 8 + tribe[b]];
    if (p === 255) {
      let r = two(a, b);
      if (r === FAIL) return FAIL;
      r = two(r, c);
      return r === FAIL ? FAIL : shift(r, -1);
    }
    const q = T.triRace[tribe[c] * 22 + p];
    if (q === 255) return rand ? pick() : RANDOM;
    return find(((lvl[a] + lvl[b] + lvl[c]) / 3 | 0) + bonus, q, true);
  }
  function pick() { for (;;) { const r = rand() & 255; if (r >= 70 && r <= 174 && ok(lockOut, r)) return r; } }
  function tri1(a, b, c) {
    const e = isElem(a) ? a : isElem(b) ? b : c;
    const x = e === a ? c : a, y = e === a || e === c ? b : c; // the element swaps places with the third demon
    let r = two(x, y);
    if (r === FAIL) return FAIL;
    r = shift(r, -1);
    return r === e ? SLIME : two(r, e);
  }
  function tri2(a, b, c) {
    const x = !isElem(a) ? a : !isElem(b) ? b : c;
    const e = x === a ? b : a, f = x === c ? b : c;
    if (T.opposite[e - 62] === f) {
      if (race[x] >= DARK) return FAIL;
      const s = elem(e, x) + elem(f, x);
      return s ? shift(x, -s - 1) : SLIME;
    }
    const r = two(e, f);
    return r === FAIL ? FAIL : two(r - 1, x);
  }
  function tri3(a, b, c) {
    [a, b, c] = [a, b, c].sort((p, q) => q - p); // weakest first: the ids go down as the level goes up
    const lo = a < 66, hi = c > 65;
    if (lo || hi) {
      const P = lo ? T.elem3a : T.elem3b, o = lo ? 62 : 66;
      return P[0x10 + P[(a - o) * 4 + b - o] * 4 + c - o];
    }
    if (b < 66) { const t = a; a = c; c = t; }
    let r = two(a, b);
    if (r === FAIL) return FAIL;
    r = two(r, c);
    return r === FAIL ? FAIL : shift(r, -1);
  }
  // Public: each call returns the result id; `needs()` says which story flags it depended on.
  const run = (f, a, b, c, opt) => {
    need = 0; have = opt && opt.have !== undefined ? opt.have : 0x7f; rand = opt && opt.rand || null;
    return f(a, b, c);
  };
  return {
    FAIL, SLIME, CERBERUS, PASCAL, RANDOM, FLAGS, race, lvl, tribe, lockIn, lockOut, N,
    two: (a, b, opt) => run(two, a, b, 0, opt),
    three: (a, b, c, opt) => run(three, a, b, c, opt),
    fast2: (a, b) => { need = 0; have = 0x7f; rand = null; return two(a, b); },
    fast3: (a, b, c) => { need = 0; have = 0x7f; rand = null; return three(a, b, c); },
    needs: () => need,
    isRandom2: (a, b) => {
      if (a === PASCAL || b === PASCAL || race[a] >= DARK || race[b] >= DARK) return false;
      const c = T.race2[race[a] * 25 + race[b]];
      return c !== 255 && (c & 0x40) !== 0 && (c & 15) > 2;
    },
    /** Results of a pair with Messians or Gaeans: {id: chances out of 32}. */
    odds2(a, b) {
      const o = {};
      for (let i = 0; i < 32; i++) { const r = run(two, a, b, 0, { rand: () => i }); o[r] = (o[r] || 0) + 1; }
      return o;
    },
    /** Demons a "random" triple can give, all equally likely. */
    randomPool: () => data.demons.filter(d => d.id >= 70 && d.id <= 174 && !lockOut[d.id]).map(d => d.id),
  };
}
if (typeof module !== "undefined") module.exports = { makeEngine };
