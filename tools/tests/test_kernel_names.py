"""Tests of tools/image-builder/kernel_names.py: a kernel image's name table appended after
its bss, and the arm64 Image header's size made to cover it, on a small ELF the test links
and an Image of bytes it makes."""
import importlib.util
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
SPEC = importlib.util.spec_from_file_location(
    'kernel_names', os.path.join(ROOT, 'tools', 'image-builder', 'kernel_names.py'))
kernel_names = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(kernel_names)
GXX = '/usr/bin/g++-14'
SCRIPT = os.path.join(ROOT, 'tools', 'image-builder', 'kernel_names.py')


def image(size, header_size=0x1234):
    """An Image of `size` bytes: the header's size field and magic, the rest a pattern."""
    data = bytearray((i * 7) & 0xff for i in range(size))
    struct.pack_into('<Q', data, 16, header_size)
    data[56:60] = b'ARM\x64'
    return bytes(data)


class Kernel(unittest.TestCase):
    """An ELF whose __trace_names lies at 0x3000 from __image_start (kernel.ld's __image_end)."""

    def setUp(self):
        self.dir = tempfile.mkdtemp()
        source = os.path.join(self.dir, 'k.cpp')
        with open(source, 'w') as f:
            f.write('extern "C" const char __trace_names[];\n'
                    '__attribute__((noinline)) int leaf(int x) { asm(""); return x; }\n'
                    'extern "C" int _start() { return leaf(1) + __trace_names[0]; }\n')
        self.elf_path = os.path.join(self.dir, 'k.elf')
        self.link(source, '0x3000')
        with open(self.elf_path, 'rb') as f:
            self.elf = f.read()

    def link(self, source, names_at, out=None):
        # exceptions-off: a -nostdlib fixture ELF that is never run.
        subprocess.run([GXX, '-O1', '-nostdlib', '-static', '-fno-exceptions', source,
                        '-o', out or self.elf_path, '-Wl,--defsym=__image_start=0x400000',
                        '-Wl,--defsym=__trace_names=%#x' % (0x400000 + int(names_at, 16)),
                        '-Wl,--unresolved-symbols=ignore-all'], check=True)

    def tearDown(self):
        shutil.rmtree(self.dir)

    def test_the_table_follows_the_bss_and_the_header_counts_it(self):
        out = kernel_names.with_names(self.elf, image(0x1800))
        self.assertEqual(out[:16], image(0x1800)[:16])
        self.assertEqual(out[24:0x1800], image(0x1800)[24:])
        self.assertTrue(out[0x1800:0x3000] == bytes(0x1800))
        self.assertEqual(out[0x3000:0x3004], b'VTRN')
        total = struct.unpack_from('<I', out, 0x3000 + 8)[0]
        self.assertEqual(len(out), 0x3000 + total)
        size = struct.unpack_from('<Q', out, 16)[0]
        self.assertEqual(size, (0x3000 + total + 4095) // 4096 * 4096)
        self.assertGreaterEqual(size, len(out))

    def test_the_header_size_rounds_the_table_up_to_a_page(self):
        out = kernel_names.with_names(self.elf, image(0x1800))
        total = len(out) - 0x3000
        self.assertNotEqual(total % 4096, 0)
        self.assertEqual(struct.unpack_from('<Q', out, 16)[0] - 0x3000,
                         (total + 4095) // 4096 * 4096)

    def test_an_image_without_the_symbol_is_left_as_it_is(self):
        no_table = self.elf.replace(b'__trace_names', b'__trace_nameZ')
        data = image(0x1800)
        self.assertIs(kernel_names.with_names(no_table, data), data)

    def test_a_table_inside_the_file_is_refused(self):
        with self.assertRaises(kernel_names.Refused):
            kernel_names.with_names(self.elf, image(0x3001))
        self.assertEqual(kernel_names.with_names(self.elf, image(0x3000))[0x3000:0x3004],
                         b'VTRN')

    def test_a_table_off_a_page_is_refused(self):
        source = os.path.join(self.dir, 'k.cpp')
        odd = os.path.join(self.dir, 'odd.elf')
        self.link(source, '0x3008', odd)
        with open(odd, 'rb') as f:
            elf = f.read()
        with self.assertRaises(kernel_names.Refused):
            kernel_names.with_names(elf, image(0x1800))

    def test_a_file_without_the_header_is_refused(self):
        data = bytearray(image(0x1800))
        data[56:60] = b'ARM\x00'
        with self.assertRaises(kernel_names.Refused):
            kernel_names.with_names(self.elf, bytes(data))

    def test_the_command_rewrites_the_image_and_says_why_it_cannot(self):
        img = os.path.join(self.dir, 'k.img')
        with open(img, 'wb') as f:
            f.write(image(0x1800))
        subprocess.run([sys.executable, SCRIPT, self.elf_path, img], check=True)
        with open(img, 'rb') as f:
            self.assertEqual(f.read()[0x3000:0x3004], b'VTRN')
        with open(img, 'wb') as f:
            f.write(image(0x4000))
        done = subprocess.run([sys.executable, SCRIPT, self.elf_path, img],
                              capture_output=True, text=True, check=False)
        self.assertNotEqual(done.returncode, 0)
        self.assertIn('not on a page past the file', done.stderr)
        with open(img, 'rb') as f:
            self.assertEqual(f.read(), image(0x4000))


if __name__ == '__main__':
    unittest.main()
