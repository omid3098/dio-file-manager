"""Exercise tools/update_cui.py against local bare upstream repositories."""
from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import update_cui  # noqa: E402
import queue_check  # noqa: E402


def git(cwd, *args):
    done = subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@invalid', *args], cwd=cwd,
                          capture_output=True, text=True, creationflags=getattr(subprocess, 'CREATE_NO_WINDOW', 0))
    assert done.returncode == 0, done.stderr
    return done.stdout.strip()


def commit(repo, name, text, message):
    path = repo / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding='utf-8', newline='\n')
    git(repo, 'add', '-A')
    git(repo, 'commit', '-q', '-m', message)
    return git(repo, 'rev-parse', 'HEAD')


class UpdateCuiTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory(prefix='update-cui-')
        self.addCleanup(temp.cleanup)
        self.tmp = Path(temp.name)
        self.source = self.tmp / 'source'
        git(self.tmp, 'init', '-q', '-b', 'trunk', self.source)
        self.before_marker = commit(self.source, 'src/cui_textedit.c', 'int plain(void);\n', 'initial')
        self.base = commit(self.source, 'src/cui_textedit.c', 'int cui__paint_edit_shaped(void);\n', 'add shaping')
        self.head = commit(self.source, 'src/keep.c', 'int keep;\n', 'update')
        self.upstream = self.tmp / 'upstream.git'
        git(self.tmp, 'clone', '-q', '--bare', self.source, self.upstream)
        self.repo = self.tmp / 'app'
        self.pin = self.repo / 'cmake' / 'cui-pin.cmake'
        self.pin.parent.mkdir(parents=True)
        self.write_pin(self.upstream, self.base)
        self.main_root = self.tmp / 'main'
        self.work = self.tmp / 'clone'

    def write_pin(self, repository, sha):
        self.pin.write_bytes(update_cui.pin_text(repository, sha).encode('utf-8'))
        self.before = self.pin.read_bytes()

    def run_cli(self, *args, upstream=None):
        out, err = StringIO(), StringIO()
        with redirect_stdout(out), redirect_stderr(err):
            code = update_cui.main([*args, '--upstream', str(upstream or self.upstream), '--repo', str(self.repo),
                                    '--work', str(self.work), '--main-root', str(self.main_root)])
        self.assertFalse(self.work.exists(), 'temporary clone was left behind')
        return code, out.getvalue(), err.getvalue()

    def assert_pin(self, sha):
        self.assertEqual(update_cui.read_pin(self.pin), {'REPOSITORY': str(self.upstream), 'COMMIT': sha})
        self.assertEqual(self.pin.read_bytes(), update_cui.pin_text(self.upstream, sha).encode('utf-8'))

    def assert_untouched(self):
        self.assertEqual(self.pin.read_bytes(), self.before)
        self.assertFalse(self.main_root.exists())

    def test_default_update_pins_head_and_exports_the_queue_tree(self):
        code, _, err = self.run_cli()
        self.assertEqual(code, update_cui.EXIT_OK, err)
        self.assert_pin(self.head)
        tree = self.main_root / '.agent-work' / f'cui-src-{self.head[:7]}'
        self.assertEqual(queue_check.cui_source(self.main_root, self.pin), tree)
        source = tree / 'src/keep.c'
        self.assertEqual(source.read_text(encoding='utf-8'), 'int keep;\n')
        self.assertFalse(source.stat().st_mode & stat.S_IWRITE)
        self.assertFalse((tree / '.git').exists())

    def test_latest_uses_default_branch_and_can_skip_queue_export(self):
        commit(self.source, 'src/side.c', 'int side;\n', 'newer change on another branch')
        git(self.source, 'push', '-q', self.upstream, 'HEAD:refs/heads/side')
        code, _, err = self.run_cli('--latest', '--no-queue-tree')
        self.assertEqual(code, update_cui.EXIT_OK, err)
        self.assert_pin(self.head)
        self.assertFalse(self.main_root.exists())

    def test_explicit_short_and_full_branch_commits_do_not_need_default_head(self):
        side = commit(self.source, 'src/side.c', 'int side;\n', 'side branch change')
        git(self.source, 'push', '-q', self.upstream, 'HEAD:refs/heads/side')
        git(self.upstream, 'symbolic-ref', 'HEAD', 'refs/heads/missing')
        for requested, exact in ((self.base[:7], self.base), (side, side)):
            with self.subTest(requested=requested):
                code, _, err = self.run_cli(requested, '--no-queue-tree')
                self.assertEqual(code, update_cui.EXIT_OK, err)
                self.assert_pin(exact)

    def test_current_pin_still_restores_missing_queue_tree(self):
        self.write_pin(self.upstream, self.head)
        code, _, err = self.run_cli()
        self.assertEqual(code, update_cui.EXIT_OK, err)
        self.assertEqual(self.pin.read_bytes(), self.before)
        self.assertTrue((queue_check.cui_source(self.main_root, self.pin) / 'src/keep.c').is_file())

    def test_offline_update_and_check_leave_files_untouched(self):
        for args in ((), (self.base,), ('--check',)):
            with self.subTest(args=args):
                code, _, err = self.run_cli(*args, upstream=self.tmp / 'missing.git')
                self.assertEqual(code, update_cui.EXIT_NO_NETWORK, err)
                self.assertIn('Cannot reach upstream', err)
                self.assert_untouched()

    def test_missing_marker_leaves_pin_and_queue_untouched(self):
        code, _, err = self.run_cli(self.before_marker)
        self.assertEqual(code, update_cui.EXIT_NO_MARKER, err)
        self.assertIn(update_cui.MARKER, err)
        self.assert_untouched()

    def test_failed_export_leaves_pin_untouched(self):
        target = self.main_root / '.agent-work' / f'cui-src-{self.head[:7]}'
        target.parent.mkdir(parents=True)
        target.write_text('occupied', encoding='utf-8')
        code, _, err = self.run_cli()
        self.assertEqual(code, update_cui.EXIT_ERROR, err)
        self.assertEqual(self.pin.read_bytes(), self.before)
        self.assertEqual(list(target.parent.iterdir()), [target])
        self.assertEqual(target.read_text(encoding='utf-8'), 'occupied')

    def test_invalid_and_tag_only_commits_are_refused(self):
        tag_only = commit(self.source, 'src/tag.c', 'int tag;\n', 'not on an upstream branch')
        git(self.source, 'tag', 'test-tag', tag_only)
        git(self.source, 'push', '-q', self.upstream, 'refs/tags/test-tag')
        for requested in ('HEAD', 'a' * 40, tag_only):
            with self.subTest(requested=requested):
                code, _, err = self.run_cli(requested)
                self.assertEqual(code, update_cui.EXIT_ERROR, err)
                self.assert_untouched()

    def test_invalid_pin_is_refused(self):
        self.write_pin(self.upstream, '1234567')
        for args in ((), ('--check',)):
            with self.subTest(args=args):
                code, _, err = self.run_cli(*args)
                self.assertEqual(code, update_cui.EXIT_ERROR, err)
                self.assert_untouched()

    def test_check_current_is_read_only_and_only_queries_head(self):
        self.write_pin(self.upstream, self.head)
        with patch.object(update_cui, 'git', wraps=update_cui.git) as git_call:
            code, out, err = self.run_cli('--check')
        self.assertEqual(code, update_cui.EXIT_OK, err)
        git_call.assert_called_once_with(['ls-remote', '--symref', '--', str(self.upstream), 'HEAD'], check=False)
        self.assertIn(f'Pinned: {self.upstream} at {self.head}', out)
        self.assertIn(f'Upstream HEAD: {self.head}', out)
        self.assert_untouched()

    def test_check_stale_for_old_sha_or_wrong_repository(self):
        for repository, sha in ((self.upstream, self.base), ('https://example.test/old-fork.git', self.head)):
            with self.subTest(repository=repository, sha=sha):
                self.write_pin(repository, sha)
                code, out, err = self.run_cli('--check')
                self.assertEqual(code, update_cui.EXIT_STALE, err)
                self.assertIn(f'Pinned: {repository} at {sha}', out)
                self.assertIn(f'Upstream HEAD: {self.head}', out)
                self.assertIn('Run: python tools/update_cui.py', out)
                self.assert_untouched()

    def test_incompatible_flags_return_usage_error(self):
        for args in (('--check', '--latest'), ('--check', self.head), ('--check', '--no-queue-tree'),
                     ('--latest', self.head)):
            with self.subTest(args=args):
                code, _, err = self.run_cli(*args)
                self.assertEqual(code, update_cui.EXIT_ERROR, err)
                self.assertIn('cannot be combined', err)
                self.assert_untouched()

    def test_the_committed_pin_is_upstream_in_the_script_format(self):
        pin_file = ROOT / 'cmake' / 'cui-pin.cmake'
        pin = update_cui.read_pin(pin_file)
        self.assertEqual(pin['REPOSITORY'], update_cui.UPSTREAM)
        self.assertRegex(pin['COMMIT'], r'^[0-9a-f]{40}$')
        self.assertEqual(pin_file.read_text(encoding='utf-8'), update_cui.pin_text(pin['REPOSITORY'], pin['COMMIT']))


if __name__ == '__main__':
    unittest.main()
