"""qemu_run's QEMU command line for an x86-64 image: which accelerator a CPU model gets."""
from pathlib import Path
import sys
import unittest
from unittest import mock

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools' / 'test-runner'))
import qemu_run  # noqa: E402


def machine_and_cpu(cpu):
    with mock.patch.object(qemu_run, 'qemu_binary', lambda name: name):
        cmd = qemu_run.qemu_command('image.img', 'vars.fd', cpu=cpu)
    return cmd[cmd.index('-machine') + 1], cmd[cmd.index('-cpu') + 1]


class Accelerator(unittest.TestCase):
    def test_the_host_cpu_runs_under_kvm(self):
        self.assertEqual(machine_and_cpu('host'), ('q35,accel=kvm', 'host'))

    def test_the_host_cpu_with_properties_runs_under_kvm_and_keeps_them(self):
        cpu = 'host,hv-time,-x2apic'
        self.assertEqual(machine_and_cpu(cpu), ('q35,accel=kvm', cpu))

    def test_another_model_is_emulated(self):
        self.assertEqual(machine_and_cpu('max'), ('q35,accel=tcg', 'max'))
        self.assertEqual(machine_and_cpu('max,-rdseed'), ('q35,accel=tcg', 'max,-rdseed'))


if __name__ == '__main__':
    unittest.main()
