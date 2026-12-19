"""Check the frozen surface using the same verifier as the uploaded SDK."""
import importlib.util
import json
from pathlib import Path
import unittest

root = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('package', root/'scripts/check-package.py')
package = importlib.util.module_from_spec(spec)
spec.loader.exec_module(package)
modules = ['base', 'core', *(root/'cmake/modules.txt').read_text().splitlines()]


class Headers(dict):
    def namelist(self):
        return list(self)

    def read(self, name):
        return self[name]


def inventory(version):
    headers = Headers()
    for path in [*(root/'core/include/winzero').glob("*.h"), *(root/'modules').glob("*/include/winzero/*.h")]:
        headers['include/winzero/'+path.name] = path.read_bytes()
    if version.startswith('1.0.'):
        added = json.loads((root/'tests/api-1.1.json').read_bytes())['added']
        for name in added:
            headers.pop('include/winzero/'+name)
    if version.startswith(('1.0.', '1.1.', '1.2.')):
        added13 = json.loads((root/'tests/api-1.3.json').read_bytes())['added']
        for name in added13:
            headers.pop('include/winzero/'+name)
    body = (root/'cmake/sdk_version.h.in').read_text()
    for key, value in zip(['MAJOR', 'MINOR', 'PATCH'], version.split('-')[0].split('.')):
        body = body.replace('@PROJECT_VERSION_'+key+'@', value)
    headers['include/winzero/version.h'] = body.replace('@WINZERO_SEMVER@', version).encode()
    return headers


class Contract(unittest.TestCase):
    def test_allowed(self):
        for v in ('1.0.0','1.0.0-rc.3','1.1.0-rc.1','1.1.0','1.2.0-rc.1','1.2.0','1.2.1-rc.1','1.2.1','1.3.0-rc.1','1.3.0'):
            self.assertTrue(package.release_track('v'+v))
            package.check_api(inventory(v), v, modules)

    def test_13_inventory(self):
        for version in ('1.3.0-dev.1', '1.3.0-rc.1', '1.3.0'):
            original = inventory(version)
            self.assertEqual(len(original), 24)
            package.check_api(original, version, modules)
            for key in original:
                bad = original.copy()
                bad[key] += b'\nvoid UnexpectedApi();'
                with self.subTest(version=version, header=key), self.assertRaises(ValueError):
                    package.check_api(Headers(bad), version, modules)
            for older in ('1.0.0', '1.1.0', '1.2.1'):
                with self.assertRaises(ValueError):
                    package.check_api(inventory(older), version, modules)

    def test_unsupported(self):
        for v in ('v1.2.1-dev.1','v1.2.1-rc.01','v1.2.1+build','v1.2.2',
                  'v1.2.0-dev.1','v1.2.0-rc.01','v1.2.0-rc.0','v1.2.0+build','v1.1.0-dev.1','v1.1.0-rc.0','v1.1.0-rc.01','v1.0.1','v1.1.1','1.1.0','v2.0.0','v1.1.0+build'):
            self.assertFalse(package.release_track(v))

    def test_12_inventory(self):
        for version in ('1.2.0-dev.1', '1.2.0-rc.1', '1.2.0', '1.2.1-rc.1', '1.2.1'):
            original = inventory(version)
            self.assertEqual(len(original), 21)
            package.check_api(original, version, modules)
            for key in original:
                bad = original.copy()
                bad[key] += b'\nvoid UnexpectedApi();'
                with self.subTest(version=version, header=key), self.assertRaises(ValueError):
                    package.check_api(Headers(bad), version, modules)
            for older in ('1.0.0', '1.1.0'):
                with self.assertRaises(ValueError):
                    package.check_api(inventory(older), version, modules)
            key = 'include/winzero/version.h'
            stale = original.copy()
            stale[key] = original[key].replace(b'PATCH 1', b'PATCH 0') if version.startswith('1.2.1') else original[key].replace(b'PATCH 0',b'PATCH 1')
            with self.assertRaises(ValueError):
                package.check_api(Headers(stale), version, modules)
            original[key] = original[key].replace(b'MINOR 2', b'MINOR 1')
            with self.assertRaises(ValueError):
                package.check_api(original, version, modules)

    def test_header_changes(self):
        for change in ('remove','extra','old','version','numeric','component'):
            headers = inventory('1.1.0')
            names = list(modules)
            if change == 'remove':
                del headers['include/winzero/ui.h']
            if change == 'extra':
                headers['include/winzero/unlisted.h'] = b'// unreviewed'
            if change == 'old':
                headers['include/winzero/window.h'] += b'void changed();'
            if change == 'numeric':
                key='include/winzero/version.h'
                headers[key]=headers[key].replace(b'MINOR 1',b'MINOR 9')
            if change == 'version':
                headers['include/winzero/version.h'] = inventory('1.0.0')['include/winzero/version.h']
            if change == 'component':
                names.pop()
            with self.subTest(change=change), self.assertRaises(ValueError):
                package.check_api(headers, '1.1.0', names)


if __name__ == '__main__':
    unittest.main()
