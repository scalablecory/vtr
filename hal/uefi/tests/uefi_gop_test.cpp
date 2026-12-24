// Host tests of the display's firmware side (gop.hpp): mode records read or refused, the
// choice among several GOPs, and the boot-service calls against a scripted firmware.
#include <array>
#include <cstdint>
#include <vector>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uefi/gop.hpp>

using namespace vtr;
using namespace vtr::uefi;

namespace {
// A mode record and the mode pointing at it.
struct mode_fixture {
  gop_mode_information info{};
  gop_mode mode{};
  mode_fixture(gop_pixel_format f, std::uint32_t w, std::uint32_t h, std::uint32_t stride,
               std::uint64_t base = 0x80000000, std::uint64_t size = 0)
      : info{0, w, h, f, {}, stride},
        mode{1, 0, &info, sizeof info, base, size ? size : std::uint64_t{stride} * h * 4} {}
};

// The scripted firmware: GOP handles, each with a mode and maybe the console GUID.
struct fake_firmware {
  struct handle {
    gop_mode* mode = nullptr; // nullptr: the handle has no GOP
    bool console = false;
  };
  std::vector<handle> handles;
  std::vector<graphics_output> gops;
  std::vector<void*> listed;
  bool locate_fails = false;
  int freed = 0;
  std::vector<std::array<std::uint64_t, 4>> page_requests; // type, memory, pages, address
};
fake_firmware* fw = nullptr;

status VTR_EFIAPI fake_locate(std::uint32_t search, const guid* protocol, void*,
                              std::uint64_t* count, void*** out) {
  if (fw->locate_fails || search != boot_services::by_protocol ||
      !(*protocol == graphics_output_protocol))
    return error_bit | 14; // NOT_FOUND
  fw->listed.clear();
  for (auto& h : fw->handles)
    fw->listed.push_back(&h);
  *count = fw->listed.size();
  *out = fw->listed.data();
  return success;
}
status VTR_EFIAPI fake_handle_protocol(void* h, const guid* protocol, void** out) {
  auto* hd = static_cast<fake_firmware::handle*>(h);
  if (*protocol == graphics_output_protocol) {
    if (!hd->mode)
      return error_bit | 3; // UNSUPPORTED
    fw->gops.push_back({nullptr, nullptr, nullptr, hd->mode});
    *out = &fw->gops.back();
    return success;
  }
  if (*protocol == console_out_device && hd->console) {
    *out = hd;
    return success;
  }
  return error_bit | 3;
}
status VTR_EFIAPI fake_free_pool(void* p) {
  if (p == fw->listed.data())
    ++fw->freed;
  return success;
}
status VTR_EFIAPI fake_allocate_pages(std::uint32_t type, std::uint32_t memory, std::uint64_t pages,
                                      std::uint64_t* address) {
  fw->page_requests.push_back({type, memory, pages, *address});
  return error_bit | 14; // NOT_FOUND: not conventional memory
}

boot_services services_for(fake_firmware& f) {
  fw = &f;
  f.gops.reserve(16);
  boot_services bs{};
  bs.fn[boot_services::locate_handle_buffer_i] = reinterpret_cast<void*>(&fake_locate);
  bs.fn[boot_services::handle_protocol_i] = reinterpret_cast<void*>(&fake_handle_protocol);
  bs.fn[boot_services::free_pool_i] = reinterpret_cast<void*>(&fake_free_pool);
  bs.fn[boot_services::allocate_pages_i] = reinterpret_cast<void*>(&fake_allocate_pages);
  return bs;
}
} // namespace

TEST_CASE("uefi gop: RGB and BGR 8:8:8:8 modes are read as their formats") {
  mode_fixture rgb(gop_pixel_format::rgb_reserved_8, 1024, 768, 1024);
  const auto a = read_mode(rgb.mode);
  REQUIRE(a.has_value());
  CHECK(*a == framebuffer{0x80000000, 1024u * 768 * 4, 1024, 768, 1024, text_grid::rgbx_8888});
  mode_fixture bgr(gop_pixel_format::bgr_reserved_8, 800, 600, 832);
  const auto b = read_mode(bgr.mode);
  REQUIRE(b.has_value());
  CHECK(b->format == text_grid::bgrx_8888 && b->stride == 832 && b->width == 800);
  const auto v = view_of(*b, reinterpret_cast<std::byte*>(0x1000));
  CHECK(v.valid() && v.stride == 832 && v.height == 600);
}

TEST_CASE("uefi gop: a bit-mask mode takes its pixel size from its highest mask bit") {
  mode_fixture m(gop_pixel_format::bit_mask, 640, 480, 640, 0x80000000, 640u * 480 * 2);
  m.info.pixel_information = {0xf800, 0x07e0, 0x001f, 0};
  auto fb = read_mode(m.mode);
  REQUIRE(fb.has_value());
  CHECK(fb->format == text_grid::pixel_format{0xf800, 0x07e0, 0x001f, 2});
  m.info.pixel_information = {0x3ff00000, 0x000ffc00, 0x000003ff, 0xc0000000}; // 10 bits
  CHECK(read_mode(m.mode).error() == display_absent::bad_masks);
  m.info.pixel_information = {0xff0000, 0xff00, 0xff, 0xff000000};
  m.mode.frame_buffer_size = 640u * 480 * 4;
  fb = read_mode(m.mode);
  REQUIRE(fb.has_value());
  CHECK(fb->format.bytes == 4);
  m.info.pixel_information = {0xff0000, 0xff00, 0xff, 0};
  fb = read_mode(m.mode);
  REQUIRE(fb.has_value());
  CHECK(fb->format.bytes == 3); // packed 24-bit
  CHECK(bitmask_pixel_bytes({0xe0, 0x1c, 0x03, 0}) == 1);
}

TEST_CASE("uefi gop: unusable masks are refused") {
  mode_fixture m(gop_pixel_format::bit_mask, 640, 480, 640);
  m.info.pixel_information = {0xff0000, 0xff00, 0, 0}; // no blue
  CHECK(read_mode(m.mode).error() == display_absent::bad_masks);
  m.info.pixel_information = {0xff0000, 0xff00, 0xff, 0x0000ff}; // reserved over blue
  CHECK(read_mode(m.mode).error() == display_absent::bad_masks);
  m.info.pixel_information = {0xf0f000, 0x0f00, 0xff, 0}; // red split
  CHECK(read_mode(m.mode).error() == display_absent::bad_masks);
}

TEST_CASE("uefi gop: PixelBltOnly and unknown formats mean no display") {
  mode_fixture m(gop_pixel_format::blt_only, 1024, 768, 1024);
  CHECK(read_mode(m.mode).error() == display_absent::blt_only);
  m.info.pixel_format = static_cast<gop_pixel_format>(4);
  CHECK(read_mode(m.mode).error() == display_absent::unknown_format);
  CHECK(std::string_view(describe(display_absent::blt_only)) ==
        "GOP is PixelBltOnly (no linear framebuffer)");
}

TEST_CASE("uefi gop: a mode with no record, no pixels or a short buffer is refused") {
  mode_fixture m(gop_pixel_format::bgr_reserved_8, 1024, 768, 1024);
  m.mode.info = nullptr;
  CHECK(read_mode(m.mode).error() == display_absent::no_mode);
  m.mode.info = &m.info;
  m.mode.size_of_info = sizeof m.info - 1;
  CHECK(read_mode(m.mode).error() == display_absent::no_mode);
  m.mode.size_of_info = sizeof m.info + 8; // a later revision's longer record is fine
  CHECK(read_mode(m.mode).has_value());
  m.info.horizontal_resolution = 0;
  CHECK(read_mode(m.mode).error() == display_absent::bad_geometry);
  m.info.horizontal_resolution = 1024;
  m.info.vertical_resolution = 0;
  CHECK(read_mode(m.mode).error() == display_absent::bad_geometry);
  m.info.vertical_resolution = 768;
  m.info.pixels_per_scan_line = 1023;
  CHECK(read_mode(m.mode).error() == display_absent::bad_geometry);
  m.info.pixels_per_scan_line = 1024;
  m.mode.frame_buffer_base = 0;
  CHECK(read_mode(m.mode).error() == display_absent::bad_geometry);
  m.mode.frame_buffer_base = 0x80000000;
  m.mode.frame_buffer_size = 1024u * 768 * 4 - 1;
  CHECK(read_mode(m.mode).error() == display_absent::short_buffer);
  m.info.pixels_per_scan_line = 1056;
  m.mode.frame_buffer_size = 1056u * 767 * 4 + 1024 * 4; // the last line needs no padding
  CHECK(read_mode(m.mode).has_value());
  m.mode.frame_buffer_size -= 1;
  CHECK(read_mode(m.mode).error() == display_absent::short_buffer);
  m.mode.frame_buffer_base = ~std::uint64_t{0} - 4096; // the range wraps
  m.mode.frame_buffer_size = ~std::uint64_t{0};
  CHECK(read_mode(m.mode).error() == display_absent::short_buffer);
}

TEST_CASE("uefi gop: the console's GOP is chosen, else the first usable one") {
  mode_fixture blt(gop_pixel_format::blt_only, 1024, 768, 1024);
  mode_fixture a(gop_pixel_format::bgr_reserved_8, 800, 600, 800, 0x80000000);
  mode_fixture b(gop_pixel_format::bgr_reserved_8, 1280, 800, 1280, 0x90000000);
  using list = std::vector<gop_candidate>;
  CHECK(choose_framebuffer(list{}).error() == display_absent::no_gop);
  CHECK(choose_framebuffer(list{{nullptr, true}}).error() == display_absent::no_mode);
  CHECK(std::string_view(describe(display_absent::no_mode)) == "GOP has no mode information");
  CHECK(choose_framebuffer(list{{nullptr, true}, {&a.mode, false}})->base == 0x80000000);
  CHECK(choose_framebuffer(list{{&blt.mode, true}}).error() == display_absent::blt_only);
  CHECK(choose_framebuffer(list{{&blt.mode, false}, {&a.mode, false}, {&b.mode, false}})->base ==
        0x80000000);
  CHECK(choose_framebuffer(list{{&a.mode, false}, {&b.mode, true}})->base == 0x90000000);
  CHECK(choose_framebuffer(list{{&blt.mode, true}, {&b.mode, false}})->base == 0x90000000);
}

TEST_CASE("uefi gop: locate asks for every GOP handle, prefers the console, frees the list") {
  mode_fixture a(gop_pixel_format::bgr_reserved_8, 800, 600, 800, 0x80000000);
  mode_fixture b(gop_pixel_format::bgr_reserved_8, 1280, 800, 1280, 0x90000000);
  fake_firmware f;
  f.handles = {{nullptr, true}, {&a.mode, false}, {&b.mode, true}};
  boot_services bs = services_for(f);
  const auto fb = locate_framebuffer(bs);
  REQUIRE(fb.has_value());
  CHECK(fb->base == 0x90000000 && fb->width == 1280);
  CHECK(f.freed == 1);
}

TEST_CASE("uefi gop: a framebuffer's size is the span its lines draw, not FrameBufferSize") {
  // A firmware that reports a whole 256 MiB BAR for an 800 by 600 mode, 832 pixels a line.
  mode_fixture m(gop_pixel_format::bgr_reserved_8, 800, 600, 832, 0x80000000,
                 std::uint64_t{256} << 20);
  const auto fb = read_mode(m.mode);
  REQUIRE(fb.has_value());
  CHECK_EQ(fb->size, (599u * 832 + 800) * 4);
  CHECK_EQ(fb->size, view_of(*fb, reinterpret_cast<std::byte*>(0x1000)).span_bytes());
  // What is reserved is that span's pages, not the BAR's.
  fake_firmware f;
  boot_services bs = services_for(f);
  reserve_framebuffer(bs, *fb);
  REQUIRE(f.page_requests.size() == 1u);
  CHECK_EQ(f.page_requests[0][2], ((599u * 832 + 800) * 4 + 0xfff) / 0x1000);
}

TEST_CASE("uefi gop: GOP handles past max_gop_handles are ignored") {
  mode_fixture a(gop_pixel_format::bgr_reserved_8, 800, 600, 800, 0x80000000);
  mode_fixture b(gop_pixel_format::bgr_reserved_8, 1280, 800, 1280, 0x90000000);
  fake_firmware f;
  for (std::size_t i = 0; i < max_gop_handles; ++i)
    f.handles.push_back({&a.mode, false});
  f.handles.push_back({&b.mode, true}); // the console, but past the cap
  boot_services bs = services_for(f);
  const auto fb = locate_framebuffer(bs);
  REQUIRE(fb.has_value());
  CHECK_EQ(fb->base, 0x80000000u);
  CHECK(f.freed == 1);
}

TEST_CASE("uefi gop: no GOP handle, or a failed search, is no display") {
  fake_firmware f;
  boot_services bs = services_for(f);
  CHECK(locate_framebuffer(bs).error() == display_absent::no_gop);
  f.locate_fails = true;
  CHECK(locate_framebuffer(bs).error() == display_absent::no_gop);
  CHECK(f.freed == 0); // neither gave a buffer to free
}

TEST_CASE("uefi gop: the framebuffer's pages are asked for at their address as reserved") {
  fake_firmware f;
  boot_services bs = services_for(f);
  reserve_framebuffer(bs, {0x80000800, 0x1000, 32, 32, 32, text_grid::bgrx_8888});
  REQUIRE(f.page_requests.size() == 1u);
  CHECK(f.page_requests[0][0] == boot_services::allocate_address);
  CHECK(f.page_requests[0][1] == reserved);
  CHECK(f.page_requests[0][2] == 2u); // 0x80000000 to 0x80002000
  CHECK(f.page_requests[0][3] == 0x80000000u);
}

TEST_CASE("uefi gop: each reason for no display has a text of its own") {
  CHECK_EQ(testing::error_text_fault(display_absent::no_gop, display_absent::not_linked), "");
}
