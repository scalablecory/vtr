"""tools/lint/split_header.py: a header's bodies move to detail/<file>_impl.hpp, the
declarations and their comments stay, templates are defined without `inline`, and what
cannot move safely is refused. The fixture header and its split both compile (g++-14
-fsyntax-only) and give the same answers when a test program runs them."""
import contextlib
import importlib.util
import io
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
from unittest.mock import patch

TOOL = Path(__file__).resolve().parents[1] / 'lint' / 'split_header.py'
spec = importlib.util.spec_from_file_location('split_header', TOOL)
sh = importlib.util.module_from_spec(spec)
spec.loader.exec_module(sh)

GXX = '/usr/bin/g++-14'
HEADER = 'libraries/core/x/include/vtr/x/x.hpp'
DETAIL = 'libraries/core/x/include/vtr/x/detail/x_impl.hpp'
FIXTURE = '''// x: a fixture for the header split.
#pragma once

#include <cstddef>

namespace vtr::x {

// Sums the first `count` values.
template <class T, std::size_t N = 4>
T sum(const T (&values)[N], std::size_t count = N) noexcept {
  T total{};
  for (std::size_t k = 0; k < count; ++k)
    total += values[k];
  return total;
}

// Twice the value.
inline int twice(int value) noexcept {
  const int doubled = value * 2;
  return doubled;
}

// Squares at compile time; a static_assert below needs the body.
constexpr int square(int value) noexcept {
  const int product = value * value;
  return product;
}
static_assert(square(3) == 9);

// A base with a virtual function.
struct base {
  virtual ~base() = default;
  virtual int kind() const noexcept { return 0; }
};

// A ring of N values.
template <class T, std::size_t N = 3>
  requires(N > 0)
class ring : public base {
public:
  // Overrides base::kind.
  int kind() const noexcept override {
    const int mine = 1;
    return mine;
  }
  // A raw string spanning lines.
  const char* text() const noexcept {
    return R"(a
  b)";
  }
  using size_type = std::size_t;
  // An empty ring holding `fill` in every slot.
  explicit ring(T fill = T{}) noexcept : head_{0}, count_(0) {
    for (auto& slot : slots_)
      slot = fill;
  }
  // The number of values held.
  [[nodiscard]] size_type size() const noexcept { return count_; }
  // Appends one value; false when full.
  [[nodiscard]] bool push(T value) noexcept {
    if (count_ == N)
      return false;
    slots_[(head_ + count_++) % N] = value;
    return true;
  }
  // The capacity, in a member type.
  static constexpr size_type capacity(int scale = 1) noexcept {
    const size_type result = N * static_cast<size_type>(scale);
    return result;
  }
  // Applies `fn` to every value held.
  template <class F = void (*)(T)>
  void each(F fn, size_type first_index = 0) const {
    for (size_type k = first_index; k < count_; ++k)
      fn(slots_[(head_ + k) % N]);
  }
  // Compares two rings.
  friend bool operator==(const ring& a, const ring& b) noexcept {
    if (a.count_ != b.count_)
      return false;
    return true;
  }
  // Leaves out-of-line.
  int later(int value) const noexcept;

private:
  T slots_[N]{};
  size_type head_, count_;
};

// The out-of-line one.
template <class T, std::size_t N>
  requires(N > 0)
int ring<T, N>::later(int value) const noexcept {
  const int result = value + static_cast<int>(count_);
  return result;
}

// A plain class: its bodies stay.
class plain {
public:
  int get() const noexcept {
    const int out = v_;
    return out;
  }

private:
  int v_ = 3;
};

} // namespace vtr::x
'''
PROGRAM = '''#include <vtr/x/x.hpp>
#include <cstdio>
int main() {
  int v[4] = {1, 2, 3, 4};
  vtr::x::ring<int> r(0);
  (void)r.push(5);
  (void)r.push(6);
  int seen = 0;
  r.each([&](int x) { seen += x; });
  vtr::x::plain p;
  const vtr::x::base& b = r;
  std::printf("%d %d %d %zu %zu %d %d %d %d [%s]\\n", vtr::x::sum(v), vtr::x::sum(v, 2),
              vtr::x::twice(4), r.size(), r.capacity(2), seen, r.later(1), p.get(), b.kind(),
              r.text());
  return r == r ? 0 : 1;
}
'''


def run(argv, root):
    """split_header's exit code and output; move_entries' `mutate.py --check-spec` of the
    fixture spec is stubbed (it checks against the real tree)."""
    out = io.StringIO()
    with patch.object(sh.move_entries.subprocess, 'run') as check_spec, \
            contextlib.redirect_stdout(out):
        check_spec.return_value.returncode = 0
        rc = sh.main(argv, root=str(root), specs=['spec.json'])
    return rc, out.getvalue()


class SplitHeader(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = Path(self.tmp.name)
        (self.root / HEADER).parent.mkdir(parents=True)
        (self.root / HEADER).write_text(FIXTURE)
        (self.root / 'tools/lint').mkdir(parents=True)
        (self.root / 'tools/lint/ratchet.json').write_text(json.dumps(
            {'short-name': {HEADER: ['name `a` in `operator==`']}}))
        (self.root / 'spec.json').write_text(json.dumps([
            {'file': HEADER, 'why': 'w', 'from': '      slot = fill;', 'to': '', 'cmd': 'true'}]))

    def tearDown(self):
        self.tmp.cleanup()

    def split(self, *extra):
        rc, out = run([HEADER] + list(extra), self.root)
        header = (self.root / HEADER).read_text()
        detail = (self.root / DETAIL).read_text() if (self.root / DETAIL).exists() else None
        return rc, out, header, detail

    def build_and_run(self, *more):
        exe = self.root / 'a.out'
        (self.root / 'main.cpp').write_text(PROGRAM)
        subprocess.run([GXX, '-std=c++23', '-Wall', '-Wextra', '-Werror', '-I',
                        str(self.root / 'libraries/core/x/include'), str(self.root / 'main.cpp'),
                        *[str(self.root / name) for name in more], '-o', str(exe)],
                       check=True, capture_output=True)
        return subprocess.run([str(exe)], capture_output=True, text=True, check=True).stdout

    @unittest.skipUnless(shutil.which(GXX), 'needs g++-14')
    def test_split_compiles_and_answers_the_same(self):
        before = self.build_and_run()
        rc, out, header, detail = self.split()
        self.assertEqual(rc, 0, out)
        self.assertEqual(self.build_and_run(), before)
        # Either file included first compiles.
        (self.root / 'detail_first.cpp').write_text('#include <vtr/x/detail/x_impl.hpp>\n')
        subprocess.run([GXX, '-std=c++23', '-fsyntax-only', '-I',
                        str(self.root / 'libraries/core/x/include'),
                        str(self.root / 'detail_first.cpp')], check=True)

    def test_declarations_and_comments_stay(self):
        rc, out, header, detail = self.split()
        self.assertEqual(rc, 0, out)
        for line in ('// Sums the first `count` values.',
                     'T sum(const T (&values)[N], std::size_t count = N) noexcept;',
                     'inline int twice(int value) noexcept;',
                     '  explicit ring(T fill = T{}) noexcept;',
                     '  [[nodiscard]] bool push(T value) noexcept;',
                     '  static constexpr size_type capacity(int scale = 1) noexcept;',
                     '  void each(F fn, size_type first_index = 0) const;',
                     'template <class T, std::size_t N = 3>',
                     '  // Applies `fn` to every value held.'):
            self.assertIn(line, header)
        self.assertNotIn('total += values[k]', header)
        self.assertTrue(header.rstrip().endswith(
            '#include <vtr/x/detail/x_impl.hpp> // IWYU pragma: export'))
        self.assertIn('#include <vtr/x/x.hpp> // IWYU pragma: keep', detail)

    def test_definitions_drop_defaults_and_member_specifiers(self):
        rc, out, header, detail = self.split()
        self.assertIn('template <class T, std::size_t N>\nT sum(const T (&values)[N], '
                      'std::size_t count) noexcept {', detail)
        self.assertIn('inline int twice(int value) noexcept {', detail)
        self.assertIn('template <class T, std::size_t N> requires(N > 0)\n'
                      'ring<T, N>::ring(T fill) noexcept : head_{0}, count_(0) {', detail)
        self.assertIn('bool ring<T, N>::push(T value) noexcept {', detail)
        self.assertIn('constexpr auto ring<T, N>::capacity(int scale) noexcept -> size_type {',
                      detail)
        self.assertIn('template <class T, std::size_t N> requires(N > 0)\ntemplate <class F>\n'
                      'void ring<T, N>::each(F fn, size_type first_index) const {', detail)
        self.assertIn('int ring<T, N>::kind() const noexcept {', detail)
        self.assertIn('  return R"(a\n  b)";\n  }', detail)  # a raw string keeps its lines
        self.assertNotRegex(detail, r'\binline\b(?!.*twice)')
        self.assertNotIn('[[nodiscard]]', detail)
        self.assertNotIn('explicit', detail)
        self.assertNotIn('static size_type', detail)
        # Bodies leave their class dedented.
        self.assertIn('\n  for (auto& slot : slots_)\n    slot = fill;\n}', detail)

    def test_the_out_of_line_member_moves_with_its_comment(self):
        rc, out, header, detail = self.split()
        self.assertNotIn('// The out-of-line one.', header)
        self.assertIn('// The out-of-line one.\ntemplate <class T, std::size_t N>\n'
                      '  requires(N > 0)\nint ring<T, N>::later', detail)
        self.assertIn('  int later(int value) const noexcept;', header)

    def test_what_stays(self):
        rc, out, header, detail = self.split()
        # A one-line body, a hidden friend, a plain class's member, a constexpr function a
        # static_assert uses.
        self.assertIn('size_type size() const noexcept { return count_; }', header)
        self.assertIn('friend bool operator==(const ring& a, const ring& b) noexcept {', header)
        self.assertIn('    const int out = v_;', header)
        self.assertIn('  const int product = value * value;', header)
        self.assertIn('`square`: used in the header before its definition', out)
        self.assertNotIn('`get`', out)

    @unittest.skipUnless(shutil.which(GXX), 'needs g++-14')
    def test_members_moves_a_plain_class_s_bodies_as_inline(self):
        before = self.build_and_run()
        rc, out, header, detail = self.split('--members')
        self.assertEqual(rc, 0, out)
        self.assertIn('  int get() const noexcept;', header)
        self.assertIn('inline int plain::get() const noexcept {\n  const int out = v_;', detail)
        self.assertNotRegex(detail, r'\binline\b.*ring<T, N>')
        # Two files include it, so a body that was not `inline` would be defined twice.
        (self.root / 'other.cpp').write_text('#include <vtr/x/x.hpp>\n')
        self.assertEqual(self.build_and_run('other.cpp'), before)

    def test_keep_short(self):
        rc, out, header, detail = self.split('--keep-short', '4')
        self.assertIn('  const int doubled = value * 2;', header)
        self.assertNotIn('twice', detail)

    def test_dry_run_writes_nothing_and_reports_the_entries(self):
        rc, out, header, detail = self.split('--dry-run')
        self.assertEqual(rc, 0, out)
        self.assertEqual(header, FIXTURE)
        self.assertIsNone(detail)
        self.assertIn('move %s:9 `sum` (free)' % HEADER, out)
        self.assertIn('spec spec.json: "w" moved, dedented by 2', out)
        self.assertEqual(json.loads((self.root / 'spec.json').read_text())[0]['file'], HEADER)

    def test_entries_move_with_the_code(self):
        rc, out, header, detail = self.split()
        moved = json.loads((self.root / 'spec.json').read_text())[0]
        self.assertEqual((moved['file'], moved['from']), (DETAIL, '    slot = fill;'))

    def test_refusals(self):
        (self.root / HEADER).write_text(
            '// r.\n#pragma once\nnamespace r {\n#if 1\ninline int a(int v) {\n  return v;\n'
            '  }\n#endif\nextern "C" {\ninline int b(int v) {\n  return v;\n  }\n}\n'
            'template <class T> struct s {\n  auto c(int v) {\n    return v;\n  }\n'
            '  void d(auto v) {\n    (void)v;\n  }\n};\n'
            'template <> struct s<int> {\n  template <class U> void e(U v) {\n    (void)v;\n'
            '  }\n};\n}\n')
        rc, out, header, detail = self.split()
        self.assertEqual(rc, 1)
        for name, why in (('a', 'inside an #if'), ('b', 'inside an extern "C" block'),
                          ('c', 'a deduced return type'), ('d', 'an `auto` parameter'),
                          ('e', 'a member of a specialization')):
            self.assertRegex(out, r'refused \S+ `%s`: %s' % (name, re.escape(why)))
        self.assertIsNone(detail)

    def test_bad_arguments(self):
        self.assertEqual(run([DETAIL], self.root)[0], 2)
        (self.root / DETAIL).parent.mkdir(parents=True)
        (self.root / DETAIL).write_text('')
        rc, out = run([HEADER], self.root)
        self.assertEqual(rc, 2)
        self.assertIn('exists', out)

    def test_include_guard_keeps_the_include_inside(self):
        text = '#ifndef X_HPP\n#define X_HPP\nint f();\n#endif\n'
        out = sh.add_include(text, 'vtr/x/detail/x_impl.hpp')
        self.assertTrue(out.endswith('// IWYU pragma: export\n\n#endif\n'))
        self.assertEqual(sh.pp_depth(sh.cxx.Source(text), 3), 0)


if __name__ == '__main__':
    unittest.main()
