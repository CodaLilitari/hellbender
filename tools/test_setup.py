"""The lift cache must survive an interrupted setup without reusing partial C.
Run with python -B tools/test_setup.py. No game, toolkit, or compiler required.
"""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[1]


class SetupTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = root = Path(temp.name)
        for d in ('game', 'tools/lift', 'work'):
            (root / d).mkdir(parents=True)
        shutil.copyfile(ROOT / 'run_lift.py', root / 'run_lift.py')
        (root / 'tools/lift/drive32.py').write_text("""
import os
from pathlib import Path

def lift_image(*args):
    print('driver ran')
    return {'errors': int(os.environ['ERRORS']), 'unimplemented': {}}, [123]
""")
        self.replacements = root / 'tools/replacements.py'
        self.replacements.write_text('pass')
        (root / 'game/HELLBEND.EXE').write_bytes(b'test')
        (root / 'work/hellbender.functions.json').write_text('[]')

    def lift(self, *args, errors=0, ok=True):
        p = subprocess.run([sys.executable, '-B', 'run_lift.py', *args], cwd=self.root,
                           env=dict(os.environ, PCRECOMP=str(self.root), ERRORS=str(errors)),
                           capture_output=True, text=True, timeout=10)
        self.assertEqual(p.returncode == 0, ok, p.stderr or p.stdout)
        return 'driver ran' in p.stdout

    def test_retry_after_error(self):
        self.assertTrue(self.lift())
        self.assertFalse(self.lift('--if-needed'))
        self.lift(errors=1, ok=False)
        self.assertTrue((self.root / 'src/recomp/gen/recomp_dispatch.c').exists())
        self.assertTrue(self.lift('--if-needed'))

    def test_changed_inputs(self):
        self.assertTrue(self.lift('--if-needed'))
        for path in ('game/HELLBEND.EXE', 'work/hellbender.functions.json', 'tools/lift/drive32.py'):
            with (self.root / path).open('a') as f:
                f.write('\n')
            self.assertTrue(self.lift('--if-needed'), path)
        self.assertFalse(self.lift('--if-needed'))


if __name__ == '__main__':
    unittest.main()
