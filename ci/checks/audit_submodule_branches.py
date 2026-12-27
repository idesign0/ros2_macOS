#!/usr/bin/env python3
"""Report submodules that ignore an upstream branch matching this distro.

Three separate package failures in kilted run 51955712418 -- pcl_ros, v4l2_camera and
dual_laser_merger -- were one mistake wearing three hats: the submodule tracked a branch meant for
a different ROS distro, so the source could not compile against this distro's libraries. In every
case upstream already had a branch named after this distro with the fix in it.

That class is mechanically detectable. For each submodule, if upstream carries a branch named after
the distro being built (or <distro>-devel) and we track something else, this prints it. It does not
decide anything: plenty of repositories have no distro branches and `main` or `master` is the only
sensible choice, and a fork branch is often deliberately not the distro name. The point is that a
mismatch should be a decision somebody made, recorded in ci/checks/branch-exceptions.txt, rather
than something nobody noticed.

Usage:  audit_submodule_branches.py <distro> [--gitmodules PATH] [--jobs N] [--strict]
        --strict exits 1 when an unexplained mismatch is found.
"""
import argparse, concurrent.futures, pathlib, re, subprocess, sys

ENTRY = re.compile(
    r'\[submodule "[^"]+"\]\n\tpath = ([^\n]+)\n\turl = ([^\n]+)\n(?:\tbranch = ([^\n]+)\n)?')


def remote_branches(url, timeout=60):
    try:
        out = subprocess.run(['git', 'ls-remote', '--heads', url],
                             capture_output=True, text=True, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None
    if out.returncode != 0:
        return None
    return {l.split('refs/heads/', 1)[1] for l in out.stdout.splitlines() if 'refs/heads/' in l}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('distro')
    ap.add_argument('--gitmodules', default='.gitmodules')
    ap.add_argument('--jobs', type=int, default=12)
    ap.add_argument('--strict', action='store_true')
    a = ap.parse_args()

    entries = ENTRY.findall(pathlib.Path(a.gitmodules).read_text())

    # What counts as "this distro's branch". lyrical is the Rolling development distro, and almost no
    # upstream names a branch after it -- `rolling` IS its branch, so asking for a lyrical branch
    # would report every repository in the tree and mean nothing.
    ALIASES = {'lyrical': ('rolling',)}
    names = (a.distro, *ALIASES.get(a.distro, ()))
    wanted = {n for base in names for n in (base, f'{base}-devel')}

    exc_path = pathlib.Path('ci/checks/branch-exceptions.txt')
    exceptions = set()
    if exc_path.exists():
        for line in exc_path.read_text().splitlines():
            line = line.split('#', 1)[0].strip()
            if line:
                exceptions.add(line)

    # Only repositories we do NOT already track on a distro branch are worth a network call.
    candidates = [(p, u, b) for p, u, b in entries if (b or '') not in wanted]
    print(f'{len(entries)} submodules, {len(candidates)} not on a {a.distro} branch; querying...',
          file=sys.stderr)

    findings, unreachable = [], []
    with concurrent.futures.ThreadPoolExecutor(max_workers=a.jobs) as ex:
        for (p, u, b), heads in zip(candidates, ex.map(lambda c: remote_branches(c[1]), candidates)):
            if heads is None:
                unreachable.append((p, u))
                continue
            avail = sorted(wanted & heads)
            if avail and p not in exceptions:
                findings.append((p, b or '(none)', avail[0], u))

    for p, cur, want, _ in sorted(findings):
        print(f'MISMATCH  {p}\n          tracks {cur!r} but upstream has {want!r}')
    for p, u in sorted(unreachable):
        print(f'UNREACHABLE  {p}  ({u})')
    print(f'\n{len(findings)} mismatch(es), {len(unreachable)} unreachable, '
          f'{len(exceptions)} exception(s) on record')
    return 1 if (a.strict and findings) else 0


if __name__ == '__main__':
    sys.exit(main())
