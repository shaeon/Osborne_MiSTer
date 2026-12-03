#!/usr/bin/env python3
"""Replay a simulator sweep on a real MiSTer and compare the screens.

  hwrun.py --sweep results/ --games-dir /media/fat/games/Osborne --rbf _Computer/test/Osborne_YYYYMMDD
           --host 10.0.2.192 [--key ~/.ssh/id_ed25519_mister] --out hw/ [--filter REGEX]

For every image in the sweep's results.tsv: load the core with an .mgl that mounts the image(s),
press RETURN, then ESC / DIR at the times the simulator needed them (from each run's log.txt),
take a MiSTer screenshot, read it back to text (shot2text.py) and compare it with the simulator's
screen.txt.  Needs ssh (root) and the mrext remote (port 8182) on the MiSTer.
Image names in the sweep are <SRC>_<name>.img; on the MiSTer they are <games-dir>/<SRC>/<name>.img.
Results: OUT/hw_results.tsv (restartable), OUT/<name>.png, OUT/<name>.txt, OUT/index.html.
"""
import argparse, csv, difflib, html, os, re, subprocess, sys, time, urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import shot2text  # noqa: E402

# Linux key codes for the characters we type (negative = with shift)
KEYS = {'\n': 28, '\x1b': 1, ' ': 57, ':': -39, '.': 52, '-': 12, '/': 53}
for i, ch in enumerate('1234567890'):
    KEYS[ch] = 2 + i
for row, base in (('qwertyuiop', 16), ('asdfghjkl', 30), ('zxcvbnm', 44)):
    for i, ch in enumerate(row):
        KEYS[ch] = base + i


class Mister:
    def __init__(self, a):
        self.a = a
        self.ssh = ['ssh', '-o', 'BatchMode=yes', '-i', os.path.expanduser(a.key), f'root@{a.host}']

    def sh(self, cmd):
        return subprocess.run(self.ssh + [cmd], capture_output=True, text=True, timeout=60).stdout

    def key(self, code):
        req = urllib.request.Request(f'http://{self.a.host}:8182/api/controls/keyboard-raw/{code}', method='POST')
        urllib.request.urlopen(req, timeout=5).read()
        time.sleep(0.15)

    def type(self, text):
        for ch in text:
            self.key(-KEYS[ch.lower()] if ch.isupper() else KEYS[ch])

    def load(self, a_img, b_img):
        files = ''.join(f'<file delay="1" type="s" index="{i}" path="../../../..{p}"/>'
                        for i, p in enumerate((a_img, b_img)) if p)
        mgl = f'<mistergamedescription><rbf>{self.a.rbf}</rbf>{files}</mistergamedescription>'
        self.sh(f"cat > /tmp/osb_hw.mgl <<'EOF'\n{mgl}\nEOF\n"
                'echo "load_core /tmp/osb_hw.mgl" > /dev/MiSTer_cmd')

    def shot(self, dst):
        self.sh('rm -f /media/fat/screenshots/Osborne/*.png; echo screenshot > /dev/MiSTer_cmd; sleep 1.2')
        subprocess.run(['scp', '-q', '-o', 'BatchMode=yes', '-i', os.path.expanduser(self.a.key),
                        f'root@{self.a.host}:/media/fat/screenshots/Osborne/*.png', dst], check=True, timeout=60)


def timeline(log):
    """Times (emulated seconds) of the RETURN, ESC and DIR steps, and the end of the run."""
    t = dict(esc=None, dir=None, end=None)
    for l in log.splitlines():
        m = re.match(r'([\d.]+) on "to run CP/M"', l)
        if m: t['esc'] = float(m.group(1))
        m = re.match(r'([\d.]+) step 2: saw "A>', l)
        if m: t['dir'] = float(m.group(1))
        m = re.match(r'RESULT \S+ t=([\d.]+)', l)
        if m: t['end'] = float(m.group(1))
    return t


def sim_screen(path):
    return [l[1:-1] for l in open(path).read().splitlines() if l.startswith('|')]


def compare(sim, hw):
    a = '\n'.join(l.rstrip() for l in sim).strip('\n')
    b = '\n'.join(l.rstrip() for l in hw).strip('\n')
    if a == b:
        return 'MATCH', 1.0
    r = difflib.SequenceMatcher(None, a, b, autojunk=False).ratio()
    return ('CLOSE' if r >= 0.9 else 'DIFF'), r


def run_one(m, a, row):
    name = row['img']
    stem = os.path.splitext(name)[0]
    src, _, rest = name.partition('_')
    disk = f'{a.games_dir}/{src}/{rest}'
    rd = os.path.join(a.sweep, stem)
    log = open(os.path.join(rd, 'log.txt')).read()
    tl = timeline(log)
    data_disk = row['mode'] == 'B:'
    m.load(a.sysdisk if data_disk else disk, disk if data_disk else None)
    time.sleep(a.load_wait)
    t0 = time.time() - 0.1           # emulated time 0.1 s = the ROM prompt is up

    def wait_until(te):
        d = t0 + te * a.slack - time.time()
        if d > 0:
            time.sleep(d)

    m.key(KEYS['\n'])
    if tl['esc'] is not None:
        wait_until(tl['esc'] + 1.0)
        m.key(KEYS['\x1b'])
    if tl['dir'] is not None:
        wait_until(tl['dir'] + 1.5)
        m.type('DIR B:\n' if data_disk else 'DIR\n')
        wait_until(tl['end'] + 2.0)
    else:
        wait_until((tl['end'] or 20) + 1.0)
    png = os.path.join(a.out, stem + '.png')
    m.shot(png)
    hw = shot2text.decode(png)
    open(os.path.join(a.out, stem + '.txt'), 'w').write('\n'.join('|' + l + '|' for l in hw) + '\n')
    status, ratio = compare(sim_screen(os.path.join(rd, 'screen.txt')), hw)
    return dict(img=name, sim=row['status'], hw=status, ratio=f'{ratio:.3f}', wall=f'{time.time()-t0:.0f}')


def write_index(a, rows):
    order = {'DIFF': 0, 'CLOSE': 1, 'MATCH': 2}
    cnt = {}
    for r in rows:
        cnt[r['hw']] = cnt.get(r['hw'], 0) + 1
    rel = os.path.relpath(a.sweep, a.out)
    out = ['<!DOCTYPE html><html><head><meta charset="utf-8"><title>Osborne 1 MiSTer run</title><style>',
           'body{background:#111;color:#ddd;font:13px system-ui,sans-serif;margin:16px}',
           '.r{display:grid;grid-template-columns:1fr 1fr;gap:8px;margin-bottom:14px;background:#1c1c1c;padding:6px;border-radius:6px}',
           '.r img{width:100%;image-rendering:pixelated}.MATCH{color:#7c7}.CLOSE{color:#ec6}.DIFF{color:#f77}h3{grid-column:1/3;margin:2px 0;font-size:13px}',
           '</style></head><body><h1>Osborne 1 core on MiSTer vs simulator</h1><p>' +
           ', '.join(f'<span class="{k}">{k} {v}</span>' for k, v in sorted(cnt.items(), key=lambda x: order.get(x[0], 9))) +
           '. Left: MiSTer screenshot. Right: simulator.</p>']
    for r in sorted(rows, key=lambda r: (order.get(r['hw'], 9), r['img'])):
        s = os.path.splitext(r['img'])[0]
        out.append(f'<div class="r"><h3><span class="{r["hw"]}">{r["hw"]}</span> {html.escape(r["img"])} '
                   f'(sim {r["sim"]}, similarity {r["ratio"]})</h3><img loading="lazy" src="{html.escape(s)}.png">'
                   f'<img loading="lazy" src="{html.escape(rel)}/{html.escape(s)}/frame.png"></div>')
    out.append('</body></html>')
    open(os.path.join(a.out, 'index.html'), 'w').write('\n'.join(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--sweep', required=True)
    ap.add_argument('--out', required=True)
    ap.add_argument('--host', required=True)
    ap.add_argument('--key', default='~/.ssh/id_ed25519_mister')
    ap.add_argument('--rbf', required=True, help='core path for the .mgl, without .rbf')
    ap.add_argument('--games-dir', default='/media/fat/games/Osborne')
    ap.add_argument('--sysdisk', default='/media/fat/games/Osborne/DF/OS1SYSD.img')
    ap.add_argument('--filter', default='')
    ap.add_argument('--load-wait', type=float, default=4.0)
    ap.add_argument('--slack', type=float, default=1.0, help='multiply the simulator times')
    ap.add_argument('--redo', action='store_true')
    a = ap.parse_args()
    a.sweep = os.path.abspath(a.sweep); a.out = os.path.abspath(a.out)
    os.makedirs(a.out, exist_ok=True)
    m = Mister(a)
    rows = [r for r in csv.DictReader(open(os.path.join(a.sweep, 'results.tsv')), delimiter='\t')
            if re.search(a.filter, r['img'])]
    tsv = os.path.join(a.out, 'hw_results.tsv')
    cols = ['img', 'sim', 'hw', 'ratio', 'wall']
    done = {}
    if os.path.exists(tsv) and not a.redo:
        done = {r['img']: r for r in csv.DictReader(open(tsv), delimiter='\t')}
    todo = [r for r in rows if r['img'] not in done]
    print(f'{len(rows)} images, {len(todo)} to run', flush=True)
    res = dict(done)
    for i, r in enumerate(todo, 1):
        try:
            x = run_one(m, a, r)
        except Exception as e:  # keep going; the row is retried next time
            print(f'[{i}/{len(todo)}] ERROR {r["img"]}: {e}', flush=True)
            continue
        res[x['img']] = x
        print(f'[{i}/{len(todo)}] {x["hw"]:5} {x["ratio"]} {x["img"]} (sim {x["sim"]}, {x["wall"]}s)', flush=True)
        with open(tsv, 'w') as fo:
            w = csv.DictWriter(fo, cols, delimiter='\t', extrasaction='ignore'); w.writeheader()
            for k in sorted(res):
                w.writerow(res[k])
        if i % 5 == 0:
            write_index(a, list(res.values()))
    write_index(a, list(res.values()))
    print('index:', os.path.join(a.out, 'index.html'))


if __name__ == '__main__':
    main()
