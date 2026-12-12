import importlib.util
from pathlib import Path
import tempfile
import subprocess
import sys
import unittest

spec = importlib.util.spec_from_file_location('metadata', Path(__file__).parents[1] / 'package_metadata.py')
metadata = importlib.util.module_from_spec(spec)
spec.loader.exec_module(metadata)


class MetadataTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.tree = Path(self.temp.name)

    def write(self, name, content=''):
        p = self.tree / name
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(content)

    def package(self, name, complete=False, registered=False, deps=''):
        self.write(f'share/colcon-core/packages/{name}', deps)
        self.write(f'share/{name}/package.dsv', '\n'.join(
            f'source;share/{name}/local_setup.{shell}' for shell in ('sh', 'bash', 'zsh', 'ps1')))
        if complete:
            for shell in ('sh', 'bash', 'zsh'):
                self.write(f'share/{name}/local_setup.{shell}')
        if registered:
            self.write(f'share/ament_index/resource_index/packages/{name}')

    def test_quarantine_only_failed_marker_and_keep_interface(self):
        self.package('multisensor_calibration', deps='multisensor_calibration_interface')
        self.package('multisensor_calibration_interface', complete=True, registered=True)
        self.assertEqual(metadata.quarantine_incomplete_packages(self.tree), ['multisensor_calibration'])
        self.assertTrue((self.tree / '.incomplete-colcon-packages/multisensor_calibration').exists())
        self.assertTrue((self.tree / 'share/multisensor_calibration/package.dsv').exists())
        self.assertTrue((self.tree / 'share/colcon-core/packages/multisensor_calibration_interface').exists())
        self.assertEqual(metadata.quarantine_incomplete_packages(self.tree), [])

    def test_registered_package_missing_hook_fails_without_mutation(self):
        self.package('broken', registered=True)
        with self.assertRaisesRegex(RuntimeError, 'broken: missing'):
            metadata.quarantine_incomplete_packages(self.tree)
        self.assertTrue((self.tree / 'share/colcon-core/packages/broken').exists())

    def test_manifest_without_registration_is_not_silently_removed(self):
        self.package('broken')
        self.write('share/broken/package.xml', '<package/>')
        with self.assertRaises(RuntimeError):
            metadata.quarantine_incomplete_packages(self.tree)

    def test_installed_dependant_blocks_quarantine(self):
        self.package('failed')
        self.package('consumer', complete=True, registered=True, deps='failed')
        with self.assertRaisesRegex(RuntimeError, 'consumer: depends on incomplete failed'):
            metadata.quarantine_incomplete_packages(self.tree)
        self.assertTrue((self.tree / 'share/colcon-core/packages/failed').exists())

    def test_verify_only_rejects_orphan_then_accepts_clean_tree(self):
        self.package('failed')
        command = [sys.executable, '-I', str(Path(__file__).parents[1] / 'package_tree.py'),
                   str(self.tree), '--install-prefix', '/opt/homebrew/opt/test-ros',
                   '--verify-only']
        before = subprocess.run(command, capture_output=True, text=True)
        self.assertNotEqual(before.returncode, 0)
        self.assertIn('Incomplete colcon packages remain: failed', before.stderr)
        metadata.quarantine_incomplete_packages(self.tree)
        after = subprocess.run(command, capture_output=True, text=True)
        self.assertEqual(after.returncode, 0, after.stderr)

    def test_plain_cmake_and_optional_powershell_are_preserved(self):
        self.package('valid', complete=True, registered=True)
        self.write('share/colcon-core/packages/plain')
        self.write('share/plain/package.dsv', 'source;share/plain/hook/path.sh')
        self.assertEqual(metadata.incomplete_packages(self.tree), [])

# Keep the patch safe to rerun and compatible with newer upstream source.
patch_spec = importlib.util.spec_from_file_location('pcl_patch', Path(__file__).parents[2] / 'patches/multisensor_pcl_links.py')
pcl_patch = importlib.util.module_from_spec(patch_spec)
patch_spec.loader.exec_module(pcl_patch)


class PclPatchTests(unittest.TestCase):
    def test_legacy_and_idempotence(self):
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp) / 'CMakeLists.txt'
            p.write_text('target_link_libraries(${LIBRARY_TARGET_NAME}\n    pcl_visualization\n)\n')
            self.assertTrue(pcl_patch.patch(p))
            first = p.read_text()
            self.assertIn('${PCL_LIBRARIES}', first)
            self.assertFalse(pcl_patch.patch(p))
            self.assertEqual(p.read_text(), first)

    def test_new_upstream_is_unchanged(self):
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp) / 'CMakeLists.txt'
            p.write_text('target_link_libraries(${LIBRARY_TARGET_NAME} PUBLIC ${PCL_LIBRARIES})')
            self.assertFalse(pcl_patch.patch(p))

    def test_unrecognized_source_fails(self):
        with tempfile.TemporaryDirectory() as temp:
            p = Path(temp) / 'CMakeLists.txt'
            p.write_text('project(unknown)')
            with self.assertRaises(RuntimeError):
                pcl_patch.patch(p)


if __name__ == '__main__':
    unittest.main()
