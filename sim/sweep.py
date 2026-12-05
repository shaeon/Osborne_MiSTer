#!/usr/bin/env python3
"""Boot every disk image in the simulator and make a contact sheet.

  sweep.py --disks DIR --sysdisk OS1SYSD.img --out results/ [-j 8] [--filter REGEX] [--secs 40]

Each image (102400-byte SD or 204800-byte DD raw image) is tried like this:
  * bootable (boot tracks hold data): A: = image, RETURN at the ROM prompt, ESC at the HELP menu,
    then DIR at A>.  Disks that start a program by themselves never reach A>: that is AUTORUN.
  * data only: A: = system disk, B: = image, DIR B:.
Results go to OUT/results.tsv (restartable: images already listed are skipped unless --redo),
OUT/<name>/screen.txt + frame.png, and OUT/index.html.
A manifest.tsv in DIR (columns img, fmt, boot, comment, ...) is used when present.
"""
import argparse, concurrent.futures as cf, csv, html, os, re, shutil, subprocess, sys, time

HERE = os.path.dirname(os.path.abspath(__file__))
VSIM = os.path.join(HERE, 'obj', 'vsim')
ERRORS = ['BOOT ERROR', 'Bdos Err', 'BDOS ERR', 'Disk Error', 'DISK ERROR', 'Disk error', 'Read Error', 'READ ERROR']


def track0_has_data(path):
    d = open(path, 'rb').read()
    return len(set(d[:4096])) > 2


def load_manifest(disks):
    m = {}
    p = os.path.join(disks, 'manifest.tsv')
    if os.path.exists(p):
        for r in csv.DictReader(open(p), delimiter='\t'):
            if r.get('img') and r['img'] != '-':
                m[r['img']] = r
    return m


def classify(rc, screen, boot):
    body = '\n'.join(l[1:-1] for l in screen.splitlines() if l.startswith('|'))
    for e in ERRORS:
        if e in body:
            return 'ERROR', e
    if rc == 0:
        if 'NO FILE' in body.upper():
            return 'EMPTY', 'no files'
        files = sum(l.count(' : ') + 1 for l in body.splitlines() if re.match(r'[A-P]: \S', l))
        return 'OK', f'{files} files' if files else 'A> reached'
    if 'Insert' in body and 'Drive A' in body:
        return 'NOBOOT', 'still at the ROM prompt'
    if not body.strip():
        return 'BLANK', 'blank screen'
    return 'AUTORUN', 'program started (no A>)'


def run_one(name, a):
    r = run_once(name, a, None)
    if r['mode'] == 'boot' and (r['status'] == 'NOBOOT' or (r['status'] == 'ERROR' and r['note'] == 'BOOT ERROR')):
        r2 = run_once(name, a, False)     # boot tracks hold something that is not CP/M: try it as B:
        r2['note'] = f'not bootable ({r["note"]}); ' + r2['note']
        return r2
    return r


def run_once(name, a, boot):
    src = os.path.join(a.disks, name)
    wd = os.path.join(a.out, os.path.splitext(name)[0])
    os.makedirs(wd, exist_ok=True)
    img = os.path.join(wd, 'disk.img')
    shutil.copyfile(src, img)
    if boot is None:
        boot = a.boot.get(name)
    if boot is None:
        boot = track0_has_data(src)
    # the prompt: a line that is just "A>" (52 columns), and a still screen, so a command that the
    # disk types by itself (AUTOST) is not mistaken for the prompt
    PROMPT = 'A>' + ' ' * 50 + '\n'
    cmd = [VSIM, '-o', wd, '-t', str(a.secs), '-settle', '1.0', '-wsettle', '0.6', '-idle', '6', '-stopon', 'BOOT ERROR']
    if boot:
        cmd += ['-a', img, '-w', 'Insert', r'\n', '-on', 'to run CP/M', '{ESC}', '-w', PROMPT, r'DIR\n']
    else:
        sysimg = os.path.join(wd, 'sys.img')
        shutil.copyfile(a.sysdisk, sysimg)
        cmd += ['-a', sysimg, '-b', img, '-w', 'Insert', r'\n', '-on', 'to run CP/M', '{ESC}', '-w', PROMPT, r'DIR B:\n']
    cmd += ['-until', 'A>']
    t0 = time.time()
    p = subprocess.run(cmd, capture_output=True, text=True, cwd=wd)
    open(os.path.join(wd, 'log.txt'), 'w').write(' '.join(cmd) + '\n' + p.stdout + p.stderr)
    screen = open(os.path.join(wd, 'screen.txt')).read() if os.path.exists(os.path.join(wd, 'screen.txt')) else ''
    status, note = classify(p.returncode, screen, boot)
    m = re.search(r'RESULT \S+ t=([\d.]+)', p.stdout)
    for f in ('disk.img', 'disk.img.out', 'sys.img', 'sys.img.out', 'ram.bin', 'frame.pgm'):
        if not a.keep and os.path.exists(os.path.join(wd, f)):
            os.remove(os.path.join(wd, f))
    return dict(img=name, mode='boot' if boot else 'B:', status=status, note=note,
                t=m.group(1) if m else '', wall=f'{time.time()-t0:.0f}')


def write_index(a, rows, manifest):
    order = {'ERROR': 0, 'BLANK': 1, 'NOBOOT': 2, 'AUTORUN': 3, 'EMPTY': 4, 'OK': 5}
    counts = {}
    for r in rows:
        counts[r['status']] = counts.get(r['status'], 0) + 1
    out = ['<!DOCTYPE html><html><head><meta charset="utf-8"><title>Osborne 1 sim sweep</title><style>',
           'body{background:#111;color:#ddd;font:13px system-ui,sans-serif;margin:16px}',
           '.g{display:grid;grid-template-columns:repeat(auto-fill,minmax(330px,1fr));gap:12px}',
           '.c{background:#1c1c1c;border-radius:6px;padding:6px}.c img{width:100%;image-rendering:pixelated}',
           '.s{font-weight:600}.OK{color:#7c7}.EMPTY{color:#aaa}.AUTORUN{color:#7af}.ERROR,.BLANK,.NOBOOT{color:#f77}',
           'small{color:#999}</style></head><body>',
           f'<h1>Osborne 1 simulation sweep</h1><p>{len(rows)} images: ' +
           ', '.join(f'<span class="{k}">{k} {v}</span>' for k, v in sorted(counts.items(), key=lambda x: order.get(x[0], 9))) +
           '</p><div class="g">']
    for r in sorted(rows, key=lambda r: (order.get(r['status'], 9), r['img'])):
        d = os.path.splitext(r['img'])[0]
        c = manifest.get(r['img'], {}).get('comment', '')
        fmt = manifest.get(r['img'], {}).get('fmt', '')
        out.append(f'<div class="c"><a href="{html.escape(d)}/frame.png"><img loading="lazy" src="{html.escape(d)}/frame.png"></a>'
                   f'<div><span class="s {r["status"]}">{r["status"]}</span> {html.escape(r["img"])} '
                   f'<small>{fmt} {r["mode"]} t={r["t"]}s {html.escape(r["note"])}</small></div>'
                   f'<div><small>{html.escape(c)}</small></div></div>')
    out.append('</div></body></html>')
    open(os.path.join(a.out, 'index.html'), 'w').write('\n'.join(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--disks', required=True)
    ap.add_argument('--sysdisk', required=True, help='CP/M system disk for data-only images')
    ap.add_argument('--out', required=True)
    ap.add_argument('-j', type=int, default=max(1, (os.cpu_count() or 2) - 2))
    ap.add_argument('--secs', type=float, default=40)
    ap.add_argument('--filter', default='')
    ap.add_argument('--redo', action='store_true')
    ap.add_argument('--keep', action='store_true', help='keep disk images and RAM dumps')
    a = ap.parse_args()
    a.disks = os.path.abspath(a.disks); a.out = os.path.abspath(a.out); a.sysdisk = os.path.abspath(a.sysdisk)
    os.makedirs(a.out, exist_ok=True)
    manifest = load_manifest(a.disks)
    a.boot = {k: v.get('boot') == 'yes' for k, v in manifest.items() if v.get('boot') in ('yes', 'no')}
    names = sorted(f for f in os.listdir(a.disks) if f.lower().endswith(('.img', '.dsk'))
                   and os.path.getsize(os.path.join(a.disks, f)) in (102400, 204800) and re.search(a.filter, f))
    tsv = os.path.join(a.out, 'results.tsv')
    cols = ['img', 'mode', 'status', 'note', 't', 'wall']
    done = {}
    if os.path.exists(tsv):
        for r in csv.DictReader(open(tsv), delimiter='\t'):
            done[r['img']] = r
    todo = [n for n in names if a.redo or n not in done]   # --redo reruns the filtered images, keeps the rest
    print(f'{len(names)} images, {len(todo)} to run, {a.j} jobs', flush=True)
    rows = dict(done)
    with cf.ThreadPoolExecutor(a.j) as ex:
        futs = {ex.submit(run_one, n, a): n for n in todo}
        for i, f in enumerate(cf.as_completed(futs), 1):
            r = f.result(); rows[r['img']] = r
            print(f'[{i}/{len(todo)}] {r["status"]:8} {r["img"]}  {r["note"]}  ({r["wall"]}s)', flush=True)
            with open(tsv, 'w') as fo:
                w = csv.DictWriter(fo, cols, delimiter='\t', extrasaction='ignore'); w.writeheader()
                for k in sorted(rows):
                    w.writerow(rows[k])
            if i % 10 == 0:
                write_index(a, list(rows.values()), manifest)
    write_index(a, list(rows.values()), manifest)
    print('index:', os.path.join(a.out, 'index.html'))


if __name__ == '__main__':
    main()
