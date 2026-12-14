#!/usr/bin/env python3
"""Refresh app/src/main/assets/credits.json: each port's donation links, from its repo's FUNDING.yml
(or its owner's .github repo) and from links in its README (Ko-fi, Patreon, PayPal, GitHub Sponsors, ...).

Only https links are kept (no crypto addresses, no badge images), at most four per port. Entries
with "forkOf" (PortHub's own forks) are kept as they are. Review the diff before committing.

Usage: python3 tools/update_credits.py   (needs the GitHub CLI, signed in)
"""
import json, re, subprocess, sys, base64, pathlib, concurrent.futures as cf
root = str(pathlib.Path(__file__).resolve().parent.parent)
A = root + '/app/src/main/assets/'
repos = set()
for r in json.load(open(A+'recipes.json', encoding='utf-8'))['recipes']:
    if r['apk'].get('repo'): repos.add(r['apk']['repo'])
repos |= set(json.load(open(A+'console_inputs.json', encoding='utf-8')).keys())
for p in json.load(open(A+'extra_ports.json', encoding='utf-8'))['ports']:
    for s in p.get('sources', []):
        m = re.match(r'https://github\.com/([^/]+/[^/#?]+)', s)
        if m: repos.add(m[1].removesuffix('.git'))
repos = sorted({r for r in repos if not r.lower().startswith('pepepondo/')}, key=str.lower)

def api(path):
    p = subprocess.run(['gh', 'api', path], capture_output=True, text=True, encoding='utf-8')
    if p.returncode != 0 and ('rate limit' in p.stderr.lower() or 'HTTP 403' in p.stderr):
        # Stop rather than write a file that silently lost everyone's links.
        raise SystemExit('GitHub API rate limit reached; nothing written. Try again after it resets.')
    return json.loads(p.stdout) if p.returncode == 0 else None

def content(repo, path):
    j = api(f'repos/{repo}/contents/{path}')
    if isinstance(j, dict) and j.get('content'):
        return base64.b64decode(j['content']).decode('utf-8', 'replace')
    return None

DON = r'https?://(?:www\.)?(?:ko-fi\.com|patreon\.com|buymeacoffee\.com|paypal\.me|paypal\.com/(?:donate|paypalme)|github\.com/sponsors|liberapay\.com|opencollective\.com|boosty\.to|afdian\.(?:net|com)|streamlabs\.com|cash\.app)/[^\s)\]"\'<>]+'
owner_cache = {}
def scan(repo):
    owner = repo.split('/')[0]
    fund = None
    for path in ('.github/FUNDING.yml', 'FUNDING.yml', 'docs/FUNDING.yml'):
        fund = content(repo, path)
        if fund: break
    if fund is None:
        if owner not in owner_cache:
            owner_cache[owner] = content(f'{owner}/.github', 'FUNDING.yml') or content(f'{owner}/.github', '.github/FUNDING.yml')
        fund = owner_cache[owner]
    readme = api(f'repos/{repo}/readme')
    text = base64.b64decode(readme['content']).decode('utf-8', 'replace') if readme else ''
    links = sorted(set(m.rstrip('.,;') for m in re.findall(DON, text, re.I)))
    return repo, {'funding_yml': fund, 'readme_links': links, 'exists': readme is not None or api(f'repos/{repo}') is not None}

res = {}
with cf.ThreadPoolExecutor(8) as ex:
    for repo, r in ex.map(scan, repos):
        res[repo] = r
raw = res
old = json.load(open(A + 'credits.json', encoding='utf-8'))['repos']
PLAT = {'github': 'https://github.com/sponsors/{}', 'patreon': 'https://www.patreon.com/{}', 'open_collective': 'https://opencollective.com/{}',
        'ko_fi': 'https://ko-fi.com/{}', 'liberapay': 'https://liberapay.com/{}', 'buy_me_a_coffee': 'https://buymeacoffee.com/{}', 'polar': 'https://polar.sh/{}'}
LABELS = [('github.com/sponsors', 'GitHub Sponsors'), ('patreon.com', 'Patreon'), ('ko-fi.com', 'Ko-fi'), ('paypal', 'PayPal'),
          ('buymeacoffee.com', 'Buy Me a Coffee'), ('opencollective.com', 'Open Collective'), ('liberapay.com', 'Liberapay'),
          ('boosty.to', 'Boosty'), ('afdian', 'Afdian'), ('polar.sh', 'Polar')]
def label(u):
    for k, l in LABELS:
        if k in u.lower(): return l
    if 'donat' in u.lower(): return 'Donate page'
    return re.sub(r'^https?://(www\.)?', '', u).split('/')[0]
def from_yml(text):
    out = []
    for line in text.splitlines():
        line = line.split(' #')[0].strip()
        if not line or line.startswith('#') or ':' not in line: continue
        key, val = line.split(':', 1)
        vals = [v.strip().strip('"\'') for v in val.strip().strip('[]').split(',')]
        for v in vals:
            if not v or v.startswith('#'): continue
            if key.strip() == 'custom':
                if v.startswith('https://'): out.append(v)
            elif key.strip() in PLAT and re.fullmatch(r'[\w.-]+', v):
                out.append(PLAT[key.strip()].format(v))
    return out
def norm(u): return re.sub(r'^https?://(www\.)?', '', u).rstrip('/').lower()
credits = {}
for repo, v in raw.items():
    links = (from_yml(v['funding_yml']) if v['funding_yml'] else []) + v['readme_links']
    links = [u for u in links if u.startswith('https://') and not re.search(r'\.(png|svg|jpg|gif)$', u, re.I)]
    seen, donate = set(), []
    for u in links:
        if norm(u) in seen: continue
        seen.add(norm(u)); donate.append({'label': label(u), 'url': u})
    if donate: credits[repo.lower()] = {'donate': donate[:4]}
# PortHub's own forks keep their entries: they credit the original port.
for k, v in old.items():
    if v.get('forkOf'): credits[k] = {'forkOf': v['forkOf']}
out = {'version': 1, 'note': 'Donation links from each port repo\'s FUNDING.yml (or its owner\'s) and README. Keys are lower-case GitHub owner/repo.', 'repos': dict(sorted(credits.items()))}
json.dump(out, open(A + 'credits.json', 'w', encoding='utf-8', newline='\n'), indent=2, ensure_ascii=False)
print(len(repos), 'repos scanned,', len(credits), 'entries written')
