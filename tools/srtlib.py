import re

TS = re.compile(r'(\d+):(\d+):(\d+),(\d+)\s*-->\s*(\d+):(\d+):(\d+),(\d+)')
TAG = re.compile(r'<[^>]*>|\{[^}]*\}')

def t2s(h, m, s, ms):
    return int(h) * 3600 + int(m) * 60 + int(s) + int(ms) / 1000

def s2t(x):
    if x < 0:
        x = 0
    ms = int(round(x * 1000))
    h, ms = divmod(ms, 3600000)
    m, ms = divmod(ms, 60000)
    s, ms = divmod(ms, 1000)
    return f'{h:02d}:{m:02d}:{s:02d},{ms:03d}'

def read(path):
    txt = open(path, encoding='utf-8-sig').read().replace('\r\n', '\n')
    out = []
    for block in re.split(r'\n\s*\n', txt.strip()):
        lines = block.split('\n')
        for i, l in enumerate(lines):
            m = TS.search(l)
            if m:
                g = m.groups()
                start, end = t2s(*g[:4]), t2s(*g[4:])
                raw = lines[i + 1:]
                out.append({'start': start, 'end': end, 'raw': raw,
                            'text': TAG.sub('', ' '.join(raw)).strip()})
                break
    return out

def write(path, subs):
    with open(path, 'w', encoding='utf-8', newline='\r\n') as f:
        for i, s in enumerate(subs, 1):
            f.write(f"{i}\n{s2t(s['start'])} --> {s2t(s['end'])}\n")
            f.write('\n'.join(s['raw']) + '\n\n')
