#!/usr/bin/env python3
"""Résumé des logs de mkxp-z NX2 après une session de test.

    switch/tools/nx2-logscan.py [dossier] [--prev] [--all]

Le dossier (par défaut $NX2_LOG_DIR, sinon le dossier courant) contient mkxp.log et mkxp-err.log,
copiés depuis sdmc:/mkxp/logs/. --prev lit mkxp-prev.log / mkxp-err-prev.log
(la session d'avant). --all affiche chaque entrée au lieu des 15 premières.
Les sections perf, lenteurs de lecture, polices et exceptions demandent
trace = on dans sdmc:/mkxp/config.ini.
"""
import os
import re
import sys
from collections import Counter, OrderedDict

# Default folder: $NX2_LOG_DIR, else the current folder
DEFAULT_DIR = os.environ.get("NX2_LOG_DIR", ".")
LIMIT = 15

# Lignes de mkxp-err.log qui ne sont pas des problèmes (bruit connu).
NOISE = [
    r"NVK is not a conformant",
    r"fluid_stat is a stub",
    r"No capture backend",
    r"^MESA: info",
    r"^\[nx\] compiled ",
    r"warning: key .* is duplicated",
    r"warning: else without rescue",
    r"warning: (mismatched indentations|found `= literal'|possibly useless use|assigned but unused|"
    r"ambiguous first argument|`\*' interpreted|parentheses after method name|"
    r"unused literal ignored|literal in condition|character class has duplicated range|"
    r"regular expression has|statement not reached|"
    r"`&' interpreted as argument prefix|Float .* out of range|shadowing outer local variable)",
]
NOISE_RE = re.compile("|".join(NOISE))
PROBLEM_RE = re.compile(r"error|fail|invalid|unable|cannot|can't|couldn't|not found|abort|panic|\(EE\)|\(WW\)",
                        re.I)


def read(path):
    if not os.path.exists(path):
        return None
    with open(path, encoding="utf-8", errors="replace") as f:
        return f.read().splitlines()


def show(title, items, all_items, fmt=lambda x: x):
    print(f"\n== {title} ({len(items)})")
    if not items:
        print("   rien")
        return
    for it in (items if all_items else items[:LIMIT]):
        print("   " + fmt(it))
    if not all_items and len(items) > LIMIT:
        print(f"   ... {len(items) - LIMIT} de plus (--all)")


def short(s, n=220):
    s = s.strip()
    return s if len(s) <= n else s[:n] + "…"


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    prev = "--prev" in sys.argv
    all_items = "--all" in sys.argv
    d = args[0] if args else DEFAULT_DIR
    suf = "-prev" if prev else ""
    out = read(os.path.join(d, f"mkxp{suf}.log"))
    err = read(os.path.join(d, f"mkxp-err{suf}.log"))
    if out is None and err is None:
        sys.exit(f"pas de mkxp{suf}.log ni mkxp-err{suf}.log dans {d}")
    out = out or []
    err = err or []
    trace_on = any(l.startswith("[trace]") for l in out)

    # --- Session
    print("== Session")
    for l in err:
        if re.match(r"(mkxp-z NX2 built|\[nx2\] options|\[nx\] game:|RGSS version|\[nx\] window \d+x\d+, scaling"
                    r"|\[nx2\] key map|\[nx2\] MIDI soundfont|\[nx\] resize_screen)", l):
            print("   " + short(l))
    print(f"   trace : {'oui' if trace_on else 'non (mets trace = on pour les sections perf, lectures, polices)'}")

    # --- Fin de session
    print("\n== Fin de session")
    ending = [l for l in out if "game ending:" in l]
    exits = [l for l in out if re.search(r"\] f\d+(?: t[\d.]+)? (exit|exit!|abort|Process\.\w+)\(", l)]
    if ending:
        print("   " + short(ending[-1], 400))
        for l in exits[-3:]:
            print("   " + short(l, 400))
    else:
        print("   PAS de 'game ending' : crash natif (écran d'erreur), ou fermeture par le menu HOME.")
        print("   Dernières lignes de mkxp.log :")
        for l in out[-8:]:
            print("     " + short(l, 300))
        print("   Dernières lignes de mkxp-err.log :")
        for l in err[-8:]:
            print("     " + short(l, 300))

    # --- Boîtes de message du jeu (erreurs Ruby non rattrapées, print)
    msg = [l for l in err if "[msgbox]" in l]
    show("Boîtes de message ([msgbox], souvent une erreur du jeu)", msg, all_items, lambda l: short(l, 400))

    # --- Exceptions Ruby
    raises = OrderedDict()
    win32 = Counter()
    missing = OrderedDict()
    for l in out:
        m = re.search(r"\] f(\d+)(?: t[\d.]+)? raise (\S+): (.*) at (\S+)$", l)
        if not m:
            continue
        frame, cls, text, where = m.groups()
        if "Win32API is not supported" in text:
            dll = re.search(r"loading (\S+?):", text)
            win32["(échec chargement) " + (dll.group(1) if dll else text[:60])] += 1
            continue
        if cls.startswith("Errno::ENOENT") or "NoFileError" in cls:
            missing.setdefault(text, f"f{frame} {where}")
            continue
        key = f"{cls}: {text[:150]} @ {where}"
        raises.setdefault(key, f"f{frame}")
    for l in err:
        m = re.match(r"Exception `(\S+)' at (\S+) - (.*)", l)
        if not m:
            continue
        cls, where, text = m.groups()
        if "Win32API is not supported" in text:
            continue
        if cls.startswith("Errno::ENOENT"):
            missing.setdefault(text, where)
            continue
        raises.setdefault(f"{cls}: {text[:150]} @ {where}", "err")
    show("Exceptions Ruby (chaque classe/endroit une fois ; beaucoup sont rattrapées par le jeu)",
         list(raises.items()), all_items, lambda kv: f"{kv[1]:>6}  {short(kv[0], 300)}")

    # --- Win32API
    for l in err:
        m = re.match(r"\[Win32API\] \[([^\]:]+):([^\]]+)\]", l)
        if m:
            win32[f"{m.group(1)}:{m.group(2)}"] += 1
    show("Win32API (appels Windows, répondus 0 par win32_wrap)", win32.most_common(), all_items,
         lambda kv: f"{kv[1]:>6}x {kv[0]}")

    # --- Fichiers introuvables
    for l in out:
        m = re.search(r"Bitmap\.new\((\"[^\"]*\").*not found as a plain file", l)
        if m:
            missing.setdefault("image " + m.group(1), "")
    show("Fichiers introuvables", list(missing.items()), all_items, lambda kv: f"{short(kv[0], 200)}  {kv[1]}")

    # --- Polices
    fonts = []
    for l in out:
        if "font " in l and "MISSING" in l:
            for name in re.findall(r"(\"[^\"]+\")=MISSING", l):
                if name not in fonts:
                    fonts.append(name)
    show("Polices manquantes (à copier dans sdmc:/mkxp/fonts/ depuis ton Windows)", fonts, all_items)

    # --- Pauses
    slow = []
    kbd = None  # how long the Switch keyboard stayed open, if it just closed
    last_slow = None
    for l in out:
        k = re.search(r"\[swkbd\] keyboard open (\d+) ?ms", l)
        if k:
            kbd = int(k.group(1))
            continue
        d = re.search(r"\] f\d+(?: t[\d.]+)?\s+(in|gc|ruby): (.*)$", l)
        if d and last_slow is not None:
            last_slow[4] += f"\n            {dict(gc='GC', ruby='Ruby')[d.group(1)] if d.group(1) != 'in' else 'détail'} : {short(d.group(2), 400)}"
            continue
        m = re.search(r"\] f(\d+)(?: t([\d.]+))? slow: (\d+) ms between updates, from (.*) to (.*)$", l)
        if not m:
            continue
        last_slow = None
        ms = int(m.group(3))
        note = ""
        if kbd is not None and kbd <= ms <= kbd + 1500:
            note = f"  (clavier Switch ouvert {kbd} ms : attente du joueur, pas un gel)"
        kbd = None
        if ms >= 200:
            when = f" à {float(m.group(2)):.1f} s" if m.group(2) else ""
            last_slow = [ms, m.group(1) + when + note, m.group(4), m.group(5), ""]
            slow.append(last_slow)
    slow.sort(key=lambda x: -x[0])
    show("Pauses de 200 ms ou plus entre deux images (les plus longues d'abord)", slow, all_items,
         lambda s: f"{s[0]:>6} ms  f{s[1]}\n            avant : {short(s[2], 200)}\n            après : {short(s[3], 200)}{s[4]}")

    reads = []
    for l in out:
        m = re.search(r"\] f(\d+)(?: t[\d.]+)?\s+(.*) took ([\d.]+) ms", l)
        if m:
            reads.append((float(m.group(3)), m.group(1), m.group(2)))
            continue
        m = re.search(r"\] f(\d+)(?: t[\d.]+)?\s+loaded in ([\d.]+) ms", l)
        if m and float(m.group(2)) >= 50:
            reads.append((float(m.group(2)), m.group(1), "image (Bitmap.new de la ligne précédente)"))
    reads.sort(key=lambda x: -x[0])
    show("Lectures et appels lents (File.open, load_data, Marshal.load, Audio, images de 50 ms et plus)", reads,
         all_items, lambda r: f"{r[0]:>8.1f} ms  f{r[1]}  {short(r[2], 200)}")

    # --- Performances
    perf = []
    for l in out:
        m = re.search(r"\] f(\d+)(?: t[\d.]+)? perf: fps ([\d.]+) target (\S+) worst (\d+) ms(?: late (\d+) hitches (\d+))? gc \+(\d+) heap (\d+)"
                      r"(?: mem ([\d.]+)/([\d.]+) MB)?(?: bitmaps (-?\d+) live)?", l)
        if m:
            f, fps, tgt, worst, late, hitch, gc, heap, used, total, bmp = m.groups()
            perf.append(dict(f=int(f), fps=float(fps), tgt=float(tgt) if tgt.replace(".", "").isdigit() else None,
                             worst=int(worst), gc=int(gc), heap=int(heap),
                             late=int(late) if late else None, hitch=int(hitch) if hitch else None,
                             used=float(used) if used else None, total=float(total) if total else None,
                             bmp=int(bmp) if bmp else None))
    print(f"\n== Performances (fenêtres de 10 s : {len(perf)}, soit ~{len(perf) * 10 // 60} min)")
    if perf:
        avg = sum(p["fps"] for p in perf) / len(perf)
        low = [p for p in perf if p["tgt"] and p["fps"] < 0.9 * p["tgt"]]
        print(f"   FPS moyen {avg:.1f} ; fenêtres sous 90 % de la cible du jeu : {len(low)} ({100 * len(low) // len(perf)} %)")
        hp = [p for p in perf if p["late"] is not None]
        if hp:
            mins = len(hp) * 10 / 60
            nl = sum(p["late"] for p in hp); nh = sum(p["hitch"] for p in hp)
            print(f"   images en retard (> 1,5 image) : {nl}, soit {nl / mins:.0f}/min ; à-coups (> 2,5 images) : {nh}, "
                  f"soit {nh / mins:.0f}/min (détail : lignes « hitch: »)")
            hl = [re.search(r"hitch: (\d+) ms \(logic (\d+) ms, Graphics.update (\d+) ms\)", l) for l in out]
            hl = [tuple(map(int, m.groups())) for m in hl if m]
            if hl:
                lg = sum(1 for h in hl if h[1] >= h[2])
                print(f"   à-coups détaillés : {len(hl)}, dont {lg} dans la logique Ruby (voir « slow: ») et "
                      f"{len(hl) - lg} dans Graphics.update (dessin, envoi de textures, swap)")
        lt = [re.search(r"late: (\d+) in game logic, (\d+) in Graphics.update", l) for l in out]
        lt = [tuple(map(int, m.groups())) for m in lt if m]
        if lt:
            print(f"   images en retard d'une image : {sum(a for a, _ in lt)} dans la logique du jeu, "
                  f"{sum(b for _, b in lt)} dans Graphics.update")
            for tag, label in (("late in", "appels moteur"), ("late ruby", "méthodes Ruby (mode profil)")):
                acc = Counter()
                for l in out:
                    m = re.search(tag + r"(?: \(\d+ frames\))?: (.*)", l)
                    if not m:
                        continue
                    for part in m.group(1).split(", "):
                        mm = re.match(r"(.+?) (?:\d+x )?(\d+) ms$", part)
                        if mm:
                            acc[mm.group(1)] += int(mm.group(2))
                if acc:
                    print(f"   dans ces images, {label} : " +
                          ", ".join(f"{k} {v} ms" for k, v in acc.most_common(10)))
        targets = Counter(int(p["tgt"]) for p in perf if p["tgt"])
        print("   cibles du jeu : " + ", ".join(f"{t} fps ({n} fenêtres)" for t, n in sorted(targets.items())))
        for p in sorted(low, key=lambda p: p["fps"] / p["tgt"])[: (None if all_items else LIMIT)]:
            print(f"     f{p['f']:<7} {p['fps']:5.1f}/{p['tgt']:.0f} fps, pire image {p['worst']} ms, gc +{p['gc']}")
        mem = [p for p in perf if p["used"] is not None]
        if mem:
            first, last = mem[0]["used"], mem[-1]["used"]
            peak = max(p["used"] for p in mem)
            print(f"   mémoire : début {first:.0f} Mo, pic {peak:.0f} Mo, fin {last:.0f} Mo, sur {mem[0]['total']:.0f} Mo")
            # Pente après les 5 premières minutes (chargements du début).
            tail = mem[30:] if len(mem) > 60 else []
            if tail:
                hours = (len(tail) - 1) * 10 / 3600
                slope = (tail[-1]["used"] - tail[0]["used"]) / hours if hours else 0
                verdict = "FUITE PROBABLE" if slope > 20 else "stable"
                print(f"   tendance après 5 min : {slope:+.0f} Mo/heure ({verdict})")
        bmps = [p for p in perf if p["bmp"] is not None]
        if bmps:
            print(f"   bitmaps vivants : début {bmps[0]['bmp']}, pic {max(p['bmp'] for p in bmps)}, fin {bmps[-1]['bmp']}"
                  " (une hausse continue = bitmaps jamais libérés)")
            if peak > 0.85 * mem[0]["total"]:
                print("   ATTENTION : plus de 85 % de la mémoire utilisée")
        heap = [p["heap"] for p in perf]
        print(f"   objets Ruby vivants : début {heap[0]}, fin {heap[-1]}, max {max(heap)}")
    else:
        print("   pas de ligne perf (trace off, ou build plus ancien)")

    # --- Moteur
    eng = Counter()
    for l in err:
        if NOISE_RE.search(l) or l.startswith("Exception `") or "[msgbox]" in l or l.startswith("[Win32API]"):
            continue
        if PROBLEM_RE.search(l):
            eng[short(re.sub(r"0x[0-9a-f]+", "0x…", l), 200)] += 1
    show("Messages du moteur à regarder (mkxp-err.log)", eng.most_common(), all_items,
         lambda kv: f"{kv[1]:>5}x {kv[0]}")

    compat = [l for l in out if l.startswith("[compat]")]
    show("Correctifs de compatibilité appliqués ([compat])", compat, all_items, short)


if __name__ == "__main__":
    main()
