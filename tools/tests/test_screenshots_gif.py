"""tools/screenshots/gif.py: the animated GIF of the event log, decoded again by a
decoder written here from the GIF89a specification (and by Pillow, when installed, as a
second one), on fixtures. Mutations: tools/tests/screenshots_mutations.json."""
import importlib.util
import io
from pathlib import Path
import random
import struct
import unittest

_PATH = Path(__file__).resolve().parents[1] / 'screenshots' / 'gif.py'
_SPEC = importlib.util.spec_from_file_location('vtr_shots_gif', _PATH)
gif = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(gif)

try:
    from PIL import Image
except ImportError:
    Image = None

BLACK, WHITE, RED, BLUE = b'\x00\x00\x00', b'\xff\xff\xff', b'\xff\x00\x00', b'\x00\x00\xff'


def unlzw(data, min_size, clears=None):
    """The indices of LZW DATA (GIF89a appendix F), decoded apart from the module; each
    clear code's position among the indices is appended to CLEARS."""
    clear, end = 1 << min_size, (1 << min_size) + 1
    pos, out = 0, []

    def read(size):
        nonlocal pos
        value = 0
        for i in range(size):
            bit = pos + i
            value |= ((data[bit // 8] >> (bit % 8)) & 1) << i
        pos += size
        return value

    size, table, previous = min_size + 1, None, None
    while True:
        if pos + size > len(data) * 8:
            raise ValueError('no end code')
        code = read(size)
        if table is not None and code > len(table):
            raise ValueError('code %d past the table' % code)
        if code == clear:
            if clears is not None:
                clears.append(len(out))
            size, table, previous = min_size + 1, [[i] for i in range(clear)] + [[], []], None
            continue
        if code == end:
            return out
        if previous is None:
            entry = table[code]
        else:
            entry = table[code] if code < len(table) else previous + previous[:1]
            if len(table) < 4096:
                table.append(previous + entry[:1])
        out += entry
        if len(out) > 1 << 20:  # far past any fixture: a broken stream, decoded no further
            raise ValueError('more indices than any fixture has')
        previous = entry
        if len(table) == 1 << size and size < 12:
            size += 1


def decode(data):
    """{'size', 'colors', 'loop', 'frames': [(box, disposal, delay, pictures' rgb)]}: each
    frame drawn over the one before, as a viewer shows it."""
    assert data[:6] == b'GIF89a' and data[-1:] == b'\x3b'
    width, height, packed, _, _ = struct.unpack('<HHBBB', data[6:13])
    assert packed & 0x80, 'no global color table'
    count = 2 << (packed & 7)
    table = [data[13 + 3 * i:16 + 3 * i] for i in range(count)]
    pos = 13 + 3 * count
    canvas = [0] * (width * height)
    result = {'size': (width, height), 'colors': table, 'loop': None, 'frames': []}
    control = None
    while data[pos] != 0x3b:
        if data[pos] == 0x21:
            label, size = data[pos + 1], data[pos + 2]
            body = data[pos + 3:pos + 3 + size]
            if label == 0xf9:
                control = (body[0] >> 2 & 7, struct.unpack('<H', body[1:3])[0])
            elif label == 0xff and body == b'NETSCAPE2.0':
                # Then the sub-block of 3: 1, and the loop count.
                assert data[pos + 14:pos + 16] == b'\x03\x01'
                result['loop'] = struct.unpack('<H', data[pos + 16:pos + 18])[0]
            pos += 3 + size
            while data[pos]:
                pos += 1 + data[pos]
            pos += 1
            continue
        assert data[pos] == 0x2c, data[pos]
        left, top, w, h, flags = struct.unpack('<HHHHB', data[pos + 1:pos + 10])
        assert flags == 0, 'a local table or interlacing'
        min_size, pos = data[pos + 10], pos + 11
        blocks = b''
        while data[pos]:
            blocks += data[pos + 1:pos + 1 + data[pos]]
            pos += 1 + data[pos]
        pos += 1
        indices = unlzw(blocks, min_size)
        assert len(indices) == w * h, (len(indices), w, h)
        for y in range(h):
            canvas[(top + y) * width + left:(top + y) * width + left + w] = \
                indices[y * w:(y + 1) * w]
        rgb = b''.join(table[i] for i in canvas)
        result['frames'].append(((left, top, left + w, top + h),) + control + (rgb,))
    return result


def solid(width, height, color):
    return (width, height, color * (width * height))


def drawn(picture, x, y, color):
    width, height, rgb = picture
    at = (y * width + x) * 3
    return width, height, rgb[:at] + color + rgb[at + 3:]


def noise(width, height, colors, seed):
    rng = random.Random(seed)
    return width, height, b''.join(rng.choice(colors) for _ in range(width * height))


class LzwTest(unittest.TestCase):
    def round_trip(self, indices, min_size):
        got = unlzw(gif.lzw(indices, min_size), min_size)
        first = next((i for i, (a, b) in enumerate(zip(got, indices)) if a != b),
                     min(len(got), len(indices)))
        self.assertTrue(got == list(indices), 'the indices differ at %d' % first)

    def test_short_runs(self):
        self.round_trip(b'', 2)
        self.round_trip(b'\x01', 2)
        self.round_trip(b'\x00\x01\x00\x01\x00\x01\x00\x01', 2)

    def test_the_code_size_grows_at_each_power_of_two(self):
        rng = random.Random(7)
        for count in (2, 4, 16, 256):
            bits = max(2, (count - 1).bit_length())
            self.round_trip(bytes(rng.randrange(count) for _ in range(3000)), bits)

    def test_a_full_table_is_cleared(self):
        rng = random.Random(8)
        indices = bytes(rng.randrange(16) for _ in range(40000))  # far past 4096 codes
        data = gif.lzw(indices, 4)
        clears = []
        # Compared as a whole: unittest's diff of two long lists takes minutes.
        self.assertTrue(unlzw(data, 4, clears) == list(indices), 'the indices differ')
        self.assertGreater(len(clears), 2, clears)  # the first, then one per full table

    def test_a_long_run_uses_the_code_just_added(self):
        self.round_trip(b'\x03' * 5000, 2)

    def test_it_starts_with_clear_and_ends_with_end(self):
        data = gif.lzw(b'', 2)
        self.assertEqual(data, bytes([0b101100]))  # clear (4) then end (5), three bits each


class FramesTest(unittest.TestCase):
    def test_the_palette_is_in_order_of_first_use_across_pictures(self):
        pictures = [solid(2, 1, WHITE), drawn(solid(2, 1, WHITE), 1, 0, RED)]
        self.assertEqual(gif.palette_of(pictures), {WHITE: 0, RED: 1})

    def test_257_colors_are_refused(self):
        rgb = b''.join(bytes([i & 0xff, i >> 8, 0]) for i in range(257))
        with self.assertRaisesRegex(ValueError, 'more than 256'):
            gif.palette_of([(257, 1, rgb)])
        gif.palette_of([(256, 1, rgb[:768])])

    def test_an_unchanged_picture_lengthens_the_frame_before_up_to_the_cap(self):
        a, b = solid(3, 2, WHITE), drawn(solid(3, 2, WHITE), 0, 0, RED)
        _, frames = gif.frames_of([a, a, a, b, b], [40, 40, 40, 10, 10], [100] * 5)
        self.assertEqual([delay for _, delay in frames], [100, 20])

    def test_each_picture_merged_is_capped_by_its_own_cap(self):
        a, b = solid(3, 2, WHITE), drawn(solid(3, 2, WHITE), 0, 0, RED)
        _, frames = gif.frames_of([a, a, a, b, b], [40, 40, 40, 10, 10], [100, 60, 60, 5, 15])
        self.assertEqual([delay for _, delay in frames], [60, 15])

    def test_the_changed_box(self):
        before = bytes(20)
        after = bytearray(before)
        after[1 * 5 + 2] = 1
        after[3 * 5 + 4] = 1
        self.assertEqual(gif.changed_box(5, 4, before, bytes(after)), (2, 1, 5, 4))
        self.assertIsNone(gif.changed_box(5, 4, before, before))


class EncodeTest(unittest.TestCase):
    def animation(self, pictures, delays, cap=1000):
        colors, frames = gif.frames_of(pictures, delays, [cap] * len(pictures))
        return gif.encode(pictures[0][0], pictures[0][1], colors, frames)

    def test_each_frame_is_exact_and_only_its_change_is_stored(self):
        first = noise(30, 20, [BLACK, WHITE, RED], 1)
        second = drawn(drawn(first, 4, 3, BLUE), 9, 7, BLUE)
        third = drawn(second, 29, 19, WHITE if second[2][-3:] != WHITE else BLACK)
        got = decode(self.animation([first, second, third], [10, 20, 500]))
        self.assertEqual(got['size'], (30, 20))
        self.assertEqual([f[0] for f in got['frames']],
                         [(0, 0, 30, 20), (4, 3, 10, 8), (29, 19, 30, 20)])
        self.assertEqual([f[3] for f in got['frames']], [first[2], second[2], third[2]])

    def test_frames_are_not_disposed_and_keep_their_delays(self):
        a, b = solid(4, 4, WHITE), drawn(solid(4, 4, WHITE), 2, 2, RED)
        got = decode(self.animation([a, b], [25, 500]))
        self.assertEqual([(f[1], f[2]) for f in got['frames']], [(1, 25), (1, 500)])

    def test_it_loops_forever(self):
        self.assertEqual(decode(self.animation([solid(2, 2, RED)], [10]))['loop'], 0)

    def test_the_color_table_holds_the_palette_padded_to_a_power_of_two(self):
        pictures = [noise(8, 8, [BLACK, WHITE, RED, BLUE, b'\x01\x02\x03'], 2)]
        table = decode(self.animation(pictures, [10]))['colors']
        self.assertEqual(len(table), 8)
        self.assertEqual(sorted(table[:5]), sorted([BLACK, WHITE, RED, BLUE, b'\x01\x02\x03']))
        self.assertEqual(table[5:], [BLACK] * 3)

    def test_one_color_takes_a_two_entry_table(self):
        got = decode(self.animation([solid(3, 3, BLUE)], [10]))
        self.assertEqual(len(got['colors']), 2)
        self.assertEqual(got['frames'][0][3], BLUE * 9)

    def test_an_unchanged_frame_given_to_encode_is_a_one_pixel_frame(self):
        colors = {WHITE: 0}
        data = gif.encode(2, 2, colors, [(bytes(4), 10), (bytes(4), 30)])
        self.assertEqual(decode(data)['frames'][1][:3], ((0, 0, 1, 1), 1, 30))

    def test_sub_blocks_are_at_most_255_bytes(self):
        self.assertEqual(gif.sub_blocks(b'x' * 300), b'\xff' + b'x' * 255 + b'\x2d' + b'x' * 45 +
                         b'\x00')
        self.assertEqual(gif.sub_blocks(b''), b'\x00')

    @unittest.skipIf(Image is None, 'Pillow is not installed')
    def test_pillow_reads_the_same_frames(self):
        first = noise(40, 30, [BLACK, WHITE, RED, BLUE], 3)
        second = noise(40, 30, [BLACK, WHITE, RED, BLUE], 4)
        third = drawn(second, 0, 0, RED if second[2][:3] != RED else BLUE)
        image = Image.open(io.BytesIO(self.animation([first, second, third], [10, 10, 10])))
        for i, picture in enumerate((first, second, third)):
            image.seek(i)
            self.assertEqual(image.convert('RGB').tobytes(), picture[2], 'frame %d' % i)

    def several_hundred_colors(self):
        """Three 20x10 pictures, 200 colors each and 400 in all: past one table."""
        greys = [bytes([i, i, 0]) for i in range(200)]
        blues = [bytes([0, i, 200]) for i in range(200)]
        first = (20, 10, b''.join(greys))
        second = (20, 10, b''.join(blues))
        third = drawn(second, 3, 2, greys[7])
        return [first, second, third]

    def test_past_256_colors_each_frame_has_its_own_table(self):
        data = self.animation(self.several_hundred_colors(), [10, 10, 10])
        self.assertEqual(data[10] & 0x80, 0)  # no global color table
        # Each image descriptor (after its graphic control extension) has a local table.
        # The extension is 8 bytes; the descriptor's packed byte is its tenth.
        at = [i + 8 for i in range(len(data) - 3) if data[i:i + 3] == b'\x21\xf9\x04']
        self.assertEqual([data[i] for i in at], [0x2c] * 3)
        self.assertTrue(all(data[i + 9] & 0x80 for i in at), [data[i + 9] for i in at])

    def test_a_frame_of_more_than_256_colors_is_refused(self):
        rgb = b''.join(bytes([i & 0xff, i >> 8, 1]) for i in range(300))
        with self.assertRaisesRegex(ValueError, 'more than 256'):
            self.animation([(300, 1, rgb)], [10])

    @unittest.skipIf(Image is None, 'Pillow is not installed')
    def test_pillow_reads_frames_of_their_own_tables(self):
        pictures = self.several_hundred_colors()
        image = Image.open(io.BytesIO(self.animation(pictures, [10, 10, 10])))
        for i, picture in enumerate(pictures):
            image.seek(i)
            self.assertEqual(image.convert('RGB').tobytes(), picture[2], 'frame %d' % i)


if __name__ == '__main__':
    unittest.main()
