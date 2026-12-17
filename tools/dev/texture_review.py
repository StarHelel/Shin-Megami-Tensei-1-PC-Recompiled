#!/usr/bin/env python3
"""T081: a local page to review upscaled textures one by one (original | previous pack | new pack).

    python texture_review.py <native dir with manifest.json> <old pack dir> <new pack dir> <out dir> [--kinds character]

Writes <out dir>/index.html plus per-texture previews (the sprite's occupied area only, on a neutral background):
the original enlarged by nearest, and both packs shrunk to the same on-screen size. The page shows one texture at a
time with OK / Refazer buttons and a note; the verdicts stay in the browser (localStorage) and can be saved as
review.json, which is what gets fed back to the redo step. Needs Pillow (dev only, not used by the installer).
"""
import argparse
import html
import json
import os
import sys

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "textures"))
import make_pack  # noqa: E402

VIEW = 1080  # longest side of a preview, pixels


def bg(im):
    b = Image.new("RGBA", im.size, (78, 78, 88, 255))
    return Image.alpha_composite(b, im.convert("RGBA")).convert("RGB")


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("native")
    ap.add_argument("old")
    ap.add_argument("new")
    ap.add_argument("out")
    ap.add_argument("--kinds", default="character")
    ap.add_argument("--report", help="report.json of a reference-art run: only its textures, with names and fit")
    ap.add_argument("--frames", action="store_true", help="two-frame battle sheets: the two cells alternating instead of the old pack")
    ap.add_argument("--notes", help="earlier review.json: show its notes")
    a = ap.parse_args(argv[1:])
    notes = {}
    if a.notes:
        with open(a.notes, encoding="utf-8") as f:
            notes = json.load(f)
    with open(os.path.join(a.native, "manifest.json"), encoding="utf-8") as f:
        manifest = [e for e in json.load(f) if make_pack.kind_of(e) in a.kinds.split(",")]
    report = {}
    if a.report:
        with open(a.report, encoding="utf-8") as f:
            report = json.load(f)
        manifest = [e for e in manifest if e["name"] in report]
    os.makedirs(os.path.join(a.out, "img"), exist_ok=True)
    items = []
    for k, e in enumerate(manifest):
        n = e["name"]
        w, h = e["size"]
        nat = Image.open(os.path.join(a.native, n + ".png")).convert("RGBA")
        box = nat.getchannel("A").point(lambda v: 255 if v >= 128 else 0).getbbox() or (0, 0, w, h)
        newp = os.path.join(a.new, n + ".png")
        if os.path.exists(newp):  # the new texture may reach beyond the sprite (reference art): show all of it
            na = Image.open(newp).convert("RGBA").getchannel("A").resize((w, h), Image.BOX)
            nb = na.point(lambda v: 255 if v >= 64 else 0).getbbox()
            if nb:
                box = (min(box[0], nb[0]), min(box[1], nb[1]), max(box[2], nb[2]), max(box[3], nb[3]))
        box = (max(0, box[0] - 2), max(0, box[1] - 2), min(w, box[2] + 2), min(h, box[3] + 2))
        bw, bh = box[2] - box[0], box[3] - box[1]
        z = max(1, VIEW // max(bw, bh))
        size = (bw * z, bh * z)
        cols = {"orig": bg(nat.crop(box).resize(size, Image.NEAREST))}
        for tag, d in (("old", a.old), ("new", a.new)):
            p = os.path.join(d, n + ".png")
            if not os.path.exists(p):
                continue
            im = Image.open(p)
            s = im.width // w
            cols[tag] = bg(im.crop(tuple(v * s for v in box)).resize(size, Image.LANCZOS))
        if a.frames and os.path.exists(newp):
            cols.pop("old", None)
            im = Image.open(newp).convert("RGBA")
            c = im.width // 2
            fr = [bg(im.crop((q * c, 0, (q + 1) * c, im.height))) for q in (0, 1)]
            fr[0].save(os.path.join(a.out, "img", f"{k:03d}_anim.webp"), save_all=True, append_images=fr[1:], duration=450, loop=0, quality=92)
        for tag, im in cols.items():
            im.save(os.path.join(a.out, "img", f"{k:03d}_{tag}.jpg"), quality=92)
        info = ""
        if n in report:
            r = report[n]
            info = ", ".join(r["names"]) + "  ·  " + "  ".join(
                f"{x['art'].replace('_Artwork.png', '')} {x['iou']:.2f}{'' if x['used'] else ' (não usada)'}" for x in r["figs"])
        if n in notes:
            info += "  ·  " + ("seu pedido: " + notes[n]["note"] if notes[n].get("v") == "redo" else "aprovado antes")
        items.append({"i": k, "name": n, "size": [w, h], "offset": e["offset"],
                      "cols": sorted(cols) + (["anim"] if a.frames else []), "info": info})
        if (k + 1) % 50 == 0:
            print(f"  {k + 1}/{len(manifest)}", flush=True)
    with open(os.path.join(a.out, "index.html"), "w", encoding="utf-8") as f:
        f.write(PAGE.replace("__ITEMS__", json.dumps(items)).replace("__TITLE__", html.escape(a.kinds)))
    print(f"{len(items)} texturas -> {os.path.join(a.out, 'index.html')}")
    return 0


PAGE = r"""<!DOCTYPE html>
<html lang="pt-BR"><head><meta charset="utf-8"><title>Revisão de texturas (__TITLE__)</title>
<style>
body{margin:0;background:#141414;color:#ddd;font:15px system-ui,sans-serif}
header{display:flex;gap:14px;align-items:center;padding:10px 14px;background:#1e1e1e;position:sticky;top:0;z-index:2;flex-wrap:wrap}
header b{font-size:17px}
button{font:inherit;padding:7px 14px;border:0;border-radius:6px;cursor:pointer;background:#333;color:#eee}
button.ok{background:#2e7d32}button.redo{background:#b23b3b}button.on{outline:3px solid #fff}
#grid{display:flex;gap:10px;padding:12px;justify-content:center;align-items:flex-start}
figure{margin:0;text-align:center;flex:1;max-width:33%}
figure img{width:100%;image-rendering:auto;background:#4e4e58;cursor:zoom-in}
figure.zoom img{width:auto;max-width:none;cursor:zoom-out}
figcaption{padding:4px;color:#ffd54f}
#note{width:280px;padding:6px;background:#222;color:#eee;border:1px solid #444;border-radius:6px}
.small{color:#999;font-size:13px}
#strip{display:flex;flex-wrap:wrap;gap:3px;padding:6px 14px}
#strip span{width:10px;height:10px;border-radius:2px;background:#444;cursor:pointer}
#strip span.ok{background:#2e7d32}#strip span.redo{background:#b23b3b}#strip span.cur{outline:2px solid #fff}
</style></head><body>
<header>
 <button id="prev">◀ Anterior</button><b id="pos"></b><button id="next">Próxima ▶</button>
 <button class="ok" id="bok">OK (O)</button><button class="redo" id="bredo">Refazer (R)</button>
 <input id="note" placeholder="observação (opcional)">
 <span id="count" class="small"></span>
 <button id="save">Salvar review.json</button>
 <span class="small">Setas ← →: navegar · clique na imagem: tamanho real</span>
</header>
<div id="strip"></div>
<div class="small" style="padding:0 14px" id="name"></div>
<div id="grid"></div>
<script>
const ITEMS=__ITEMS__, KEY='kongo-review-'+location.pathname+'-'+ITEMS.length, LABEL={orig:'Original',old:'Pacote atual',new:'Novo (arte oficial)',anim:'Movimento'};
const LS=(()=>{try{const t=window.localStorage;t.getItem('x');return t}catch(e){const m={};return{getItem:k=>m[k]??null,setItem:(k,v)=>{m[k]=String(v)}}}})();
let st=JSON.parse(LS.getItem(KEY)||'{}'), cur=+(LS.getItem(KEY+'-cur')||0);
const $=id=>document.getElementById(id);
function save(){LS.setItem(KEY,JSON.stringify(st));LS.setItem(KEY+'-cur',cur)}
function strip(){const s=$('strip');s.innerHTML='';ITEMS.forEach((it,k)=>{const e=document.createElement('span');
 const v=st[it.name];if(v)e.className=v.v;if(k===cur)e.classList.add('cur');e.title=(k+1)+'';e.onclick=()=>{cur=k;show()};s.appendChild(e)})}
function show(){const it=ITEMS[cur];$('pos').textContent=(cur+1)+' / '+ITEMS.length;
 $('name').textContent=(it.info?it.info+'  ·  ':'')+it.name+'  ·  '+it.size.join('×')+'  ·  DATA.BIN 0x'+it.offset.toString(16);
 const g=$('grid');g.innerHTML='';for(const c of ['orig','old','new','anim']){if(!it.cols.includes(c))continue;
  const f=document.createElement('figure');f.innerHTML=`<img src="img/${String(it.i).padStart(3,'0')}_${c}.${c==='anim'?'webp':'jpg'}"><figcaption>${LABEL[c]}</figcaption>`;
  f.querySelector('img').onclick=()=>f.classList.toggle('zoom');g.appendChild(f)}
 const v=st[it.name]||{};$('bok').classList.toggle('on',v.v==='ok');$('bredo').classList.toggle('on',v.v==='redo');$('note').value=v.note||'';
 const n=Object.values(st);$('count').textContent=`OK ${n.filter(x=>x.v==='ok').length} · Refazer ${n.filter(x=>x.v==='redo').length} · faltam ${ITEMS.length-n.filter(x=>x.v).length}`;
 strip();save()}
function mark(v){const it=ITEMS[cur];st[it.name]={v,note:$('note').value};if(cur<ITEMS.length-1)cur++;show()}
$('prev').onclick=()=>{if(cur>0){cur--;show()}};$('next').onclick=()=>{if(cur<ITEMS.length-1){cur++;show()}};
$('bok').onclick=()=>mark('ok');$('bredo').onclick=()=>mark('redo');
$('note').oninput=()=>{const it=ITEMS[cur];st[it.name]=Object.assign(st[it.name]||{},{note:$('note').value});save()};
$('save').onclick=()=>{const b=new Blob([JSON.stringify(st,null,1)],{type:'application/json'});const a=document.createElement('a');a.href=URL.createObjectURL(b);a.download='review.json';a.click()};
document.addEventListener('keydown',e=>{if(e.target.id==='note')return;if(e.key==='ArrowRight')$('next').click();else if(e.key==='ArrowLeft')$('prev').click();
 else if(e.key==='o'||e.key==='O')mark('ok');else if(e.key==='r'||e.key==='R')mark('redo')});
show();
</script></body></html>
"""

if __name__ == "__main__":
    sys.exit(main(sys.argv))
