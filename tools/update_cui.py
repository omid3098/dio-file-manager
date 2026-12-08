"""Check or update Dio File Manager's pin to upstream CUI."""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

UPSTREAM = 'https://github.com/yappologistic/CUI.git'
MARKER = 'cui__paint_edit_shaped'
MARKER_FILE = 'src/cui_textedit.c'
REPO = Path(__file__).resolve().parents[1]
SHA = r'[0-9a-f]{40}'

EXIT_OK = 0
EXIT_ERROR = 1
EXIT_NO_NETWORK = 2
EXIT_NO_MARKER = 4
EXIT_STALE = 10


class Stop(Exception):
    def __init__(self, code, message):
        super().__init__(message)
        self.code = code


def git(args, cwd=None, check=True):
    flags = getattr(subprocess, 'CREATE_NO_WINDOW', 0)
    env = dict(os.environ, GIT_TERMINAL_PROMPT='0', GCM_INTERACTIVE='never')
    done = subprocess.run(['git', *map(str, args)], cwd=cwd, capture_output=True, text=True, encoding='utf-8',
                          errors='replace', creationflags=flags, env=env)
    if check and done.returncode:
        raise Stop(EXIT_ERROR, f'git {" ".join(map(str, args))} failed: {(done.stderr or done.stdout).strip()}')
    return done


def remove_tree(path):
    """Git pack files can be read-only on Windows."""
    def writable(func, target, _error):
        os.chmod(target, 0o700)
        func(target)
    if sys.version_info >= (3, 12):
        shutil.rmtree(path, onexc=writable)
    else:
        shutil.rmtree(path, onerror=writable)


def main_checkout(repo):
    """The folder that holds the repository's .git: the parent of the common git dir."""
    common = git(['rev-parse', '--path-format=absolute', '--git-common-dir'], cwd=repo).stdout.strip()
    return Path(common).parent


def pin_text(repository, commit):
    return (
        '# WRITTEN BY tools/update_cui.py. Do not edit by hand.\n'
        '# Pins upstream yappologistic/CUI (including merged PR #12 right-to-left text field editing).\n'
        '# To check freshness:  python tools/update_cui.py --check\n'
        '# To update CUI:       python tools/update_cui.py\n'
        f'set(DFM_CUI_REPOSITORY "{repository}")\n'
        f'set(DFM_CUI_COMMIT "{commit}")\n')


def read_pin(pin_file):
    text = pin_file.read_text(encoding='utf-8')
    pin = {}
    for key in ('REPOSITORY', 'COMMIT'):
        values = re.findall(rf'^[ \t]*set\(DFM_CUI_{key}[ \t]+"([^"\n]+)"\)[ \t]*$', text, re.MULTILINE)
        if len(values) != 1:
            raise Stop(EXIT_ERROR, f'{pin_file} must set DFM_CUI_{key} exactly once.')
        pin[key] = values[0]
    if not re.fullmatch(SHA, pin['COMMIT']):
        raise Stop(EXIT_ERROR, f'{pin_file} must pin a full lowercase commit SHA.')
    return pin


def ls_remote(upstream, ref):
    result = git(['ls-remote', '--symref', '--', upstream, ref], check=False)
    if result.returncode:
        raise Stop(EXIT_NO_NETWORK, f'Cannot reach upstream {upstream}: {result.stderr.strip()}')
    return result.stdout


def upstream_head(upstream):
    refs = ls_remote(upstream, 'HEAD')
    heads = re.findall(rf'^({SHA})\tHEAD$', refs, re.MULTILINE)
    if len(heads) != 1 or not re.search(r'^ref: refs/heads/[^\t\n]+\tHEAD$', refs, re.MULTILINE):
        raise Stop(EXIT_ERROR, f'Upstream {upstream} did not advertise a valid default-branch HEAD.')
    return heads[0]


def export_tree(clone, commit, target):
    """Stage a read-only source tree beside the queue's destination."""
    target.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=f'{target.name}-', dir=target.parent) as temp:
        archive = Path(temp) / 'source.zip'
        git(['archive', '--format=zip', f'--output={archive}', commit], cwd=clone)
        tree = Path(temp) / 'tree'
        with zipfile.ZipFile(archive) as bundle:
            bundle.extractall(tree)
        for path in tree.rglob('*'):
            if path.is_file():
                path.chmod(0o444)
        try:
            tree.rename(target)
        except OSError:
            if not target.is_dir():
                raise


def check_pin(pin_file, upstream):
    pin = read_pin(pin_file)
    print(f'Pinned: {pin["REPOSITORY"]} at {pin["COMMIT"]}')
    print(f'Upstream: {upstream}')
    head = upstream_head(upstream)
    print(f'Upstream HEAD: {head}')
    if pin != {'REPOSITORY': upstream, 'COMMIT': head}:
        print('CUI pin is stale. Run: python tools/update_cui.py')
        return EXIT_STALE
    print('CUI pin is current.')
    return EXIT_OK


def update(commit_arg, pin_file, upstream, work, main_root, queue_tree):
    read_pin(pin_file)
    if commit_arg is not None and not re.fullmatch(r'[0-9a-fA-F]{4,40}', commit_arg):
        raise Stop(EXIT_ERROR, f'{commit_arg!r} must be a full or unambiguous short commit SHA.')
    requested = commit_arg.lower() if commit_arg is not None else upstream_head(upstream)

    if work:
        work.mkdir(parents=True, exist_ok=False)
    else:
        work = Path(tempfile.mkdtemp(prefix='cui-update-'))
    try:
        try:
            git(['clone', '--quiet', '--no-checkout', '--no-tags', '--no-local', '--', upstream, work])
        except Stop:
            ls_remote(upstream, 'refs/heads/*')
            raise
        objects = git([f'rev-parse', f'--disambiguate={requested}'], cwd=work).stdout.split()
        if len(objects) != 1 or not re.fullmatch(SHA, objects[0]):
            raise Stop(EXIT_ERROR, f'{requested} does not identify a unique object in upstream {upstream}.')
        commit = objects[0]
        if (git(['cat-file', '-t', commit], cwd=work).stdout.strip() != 'commit'
                or not git(['for-each-ref', '--contains', commit, 'refs/remotes/origin/'], cwd=work).stdout.strip()):
            raise Stop(EXIT_ERROR, f'{requested} is not a commit on any upstream branch at {upstream}.')

        shown = git(['show', f'{commit}:{MARKER_FILE}'], cwd=work, check=False)
        if shown.returncode or MARKER not in shown.stdout:
            raise Stop(EXIT_NO_MARKER, f'{commit} lacks {MARKER} in {MARKER_FILE}. The CUI pin was not changed.')

        if queue_tree:
            main_root = main_root or main_checkout(pin_file.parents[1])
            target = main_root / '.agent-work' / f'cui-src-{commit[:7]}'
            if not target.is_dir():
                export_tree(work, commit, target)
            print(f'Queue tree: {target}')
    finally:
        remove_tree(work)

    content = pin_text(upstream, commit).encode('utf-8')
    if pin_file.read_bytes() != content:
        with tempfile.TemporaryDirectory(dir=pin_file.parent) as temp:
            pending = Path(temp) / pin_file.name
            pending.write_bytes(content)
            pending.replace(pin_file)
    print(f'CUI is pinned to {upstream} at {commit}.')
    return EXIT_OK


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('commit', nargs='?', help='full or unambiguous short upstream commit SHA')
    ap.add_argument('--latest', action='store_true', help='pin the upstream default-branch HEAD (the default)')
    ap.add_argument('--check', action='store_true', help='compare the pin with upstream HEAD without writing files')
    ap.add_argument('--no-queue-tree', action='store_true', help='update the pin without exporting a local queue tree')
    ap.add_argument('--upstream', default=UPSTREAM, help=argparse.SUPPRESS)
    ap.add_argument('--repo', type=Path, default=REPO, help=argparse.SUPPRESS)
    ap.add_argument('--work', type=Path, help=argparse.SUPPRESS)
    ap.add_argument('--main-root', type=Path, help=argparse.SUPPRESS)
    args = ap.parse_args(argv)
    pin_file = args.repo / 'cmake' / 'cui-pin.cmake'
    try:
        if args.check:
            if args.commit is not None or args.latest or args.no_queue_tree:
                raise Stop(EXIT_ERROR, '--check cannot be combined with a commit, --latest, or --no-queue-tree.')
            return check_pin(pin_file, args.upstream)
        if args.latest and args.commit is not None:
            raise Stop(EXIT_ERROR, '--latest cannot be combined with a commit.')
        return update(args.commit, pin_file, args.upstream, args.work, args.main_root, not args.no_queue_tree)
    except Stop as stop:
        print(f'update_cui: {stop}', file=sys.stderr)
        return stop.code
    except (OSError, UnicodeError, zipfile.BadZipFile) as error:
        print(f'update_cui: {error}', file=sys.stderr)
        return EXIT_ERROR


if __name__ == '__main__':
    sys.exit(main())
