#include "system.hpp"

#include <cstdio>
#include <utility>
#include <vtr/allocators/pages.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/ioring/block.hpp>

#include <winternl.h>

// Waits of a kernel object delivered to a completion port. ntdll exports them and Microsoft
// documents them (Windows 8 and later), but no SDK header declares them.
extern "C" {
NTSTATUS NTAPI NtCreateWaitCompletionPacket(HANDLE* packet, ACCESS_MASK access,
                                            POBJECT_ATTRIBUTES attributes);
NTSTATUS NTAPI NtAssociateWaitCompletionPacket(HANDLE packet, HANDLE port, HANDLE object, void* key,
                                               void* overlapped, NTSTATUS status,
                                               ULONG_PTR information, BOOLEAN* already_signaled);
NTSTATUS NTAPI NtCancelWaitCompletionPacket(HANDLE packet, BOOLEAN remove_queued);
}

namespace vtr::ioring {

namespace {
void* take_pages(void*, std::size_t bytes) noexcept { return alloc::pages::allocate(bytes); }
void give_pages(void*, void* memory, std::size_t bytes) noexcept {
  alloc::pages::deallocate(memory, bytes);
}

// What marks the completions of a cancel request and of a registration; no slot is there.
constexpr UINT_PTR cancel_request = 0;
constexpr UINT_PTR registration = 1;

HIORING native(void* ring) noexcept { return static_cast<HIORING>(ring); }

template <class F>
void find(HMODULE module, const char* name, F& out) noexcept {
  out = reinterpret_cast<F>(reinterpret_cast<void*>(::GetProcAddress(module, name)));
}

system_functions find_all() noexcept {
  system_functions f;
  f.start_work = &::TrySubmitThreadpoolCallback;
  const HMODULE module = ::GetModuleHandleW(L"kernelbase.dll");
  if (module == nullptr)
    return f;
  find(module, "QueryIoRingCapabilities", f.capabilities);
  find(module, "CreateIoRing", f.create);
  find(module, "GetIoRingInfo", f.info);
  find(module, "IsIoRingOpSupported", f.supported);
  find(module, "SetIoRingCompletionEvent", f.set_event);
  find(module, "SubmitIoRing", f.submit);
  find(module, "PopIoRingCompletion", f.pop);
  find(module, "CloseIoRing", f.close);
  find(module, "BuildIoRingReadFile", f.read);
  find(module, "BuildIoRingWriteFile", f.write);
  find(module, "BuildIoRingCancelRequest", f.cancel);
  find(module, "BuildIoRingRegisterBuffers", f.register_buffers);
  return f;
}

// A result as the slots carry it: bytes, or a Windows error code negated. An HRESULT that
// wraps no such code is a failure of the transfer.
std::int64_t result_of(const IORING_CQE& entry) noexcept {
  if (SUCCEEDED(entry.ResultCode))
    return static_cast<std::int64_t>(entry.Information);
  if (HRESULT_FACILITY(entry.ResultCode) == FACILITY_WIN32)
    return -static_cast<std::int64_t>(HRESULT_CODE(entry.ResultCode));
  return -std::int64_t{ERROR_GEN_FAILURE};
}

// Windows is short of memory for the submission; everything stays queued.
bool passing_shortage(HRESULT code) noexcept {
  return code == E_OUTOFMEMORY || code == HRESULT_FROM_WIN32(ERROR_NO_SYSTEM_RESOURCES) ||
         code == HRESULT_FROM_WIN32(ERROR_WORKING_SET_QUOTA) ||
         code == HRESULT_FROM_WIN32(ERROR_COMMITMENT_LIMIT);
}
} // namespace

bool system_functions::complete() const noexcept {
  return capabilities != nullptr && create != nullptr && info != nullptr && supported != nullptr &&
         set_event != nullptr && submit != nullptr && pop != nullptr && close != nullptr &&
         read != nullptr && write != nullptr && cancel != nullptr && register_buffers != nullptr;
}

system_functions& functions() noexcept {
  static system_functions found = find_all();
  return found;
}

ring::ring(iocp::port& port, const ring_options& options)
    : port_(port), table_(io::op_page_source{nullptr, &take_pages, &give_pages}) {
  source_.self = this;
  source_.pass = [](iocp::packet_source& s, bool blocking) noexcept {
    return static_cast<source&>(s).self->pass(blocking);
  };
  source_.packet = [](iocp::packet_source& s) noexcept {
    ring& self = *static_cast<source&>(s).self;
    self.packet_asked_ = false; // the packet object waits once per request
    return self.collect();
  };
  try {
    open(options);
  } catch (const vtr::failure&) {
    close();
    throw;
  }
}

void ring::open(const ring_options& options) {
  if (options.entries == 0 || options.entries > 65536)
    vtr::raise<vtr::invalid_argument>(io::error::invalid_argument);
  const system_functions& f = functions();
  if (!f.complete())
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  IORING_CAPABILITIES newest{};
  if (FAILED(f.capabilities(&newest)))
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  const auto version =
      options.version != 0 ? static_cast<IORING_VERSION>(options.version) : newest.MaxVersion;
  if (version > newest.MaxVersion)
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  HIORING made = nullptr;
  const HRESULT code =
      f.create(version, IORING_CREATE_FLAGS{}, options.entries, options.entries * 2, &made);
  if (code == IORING_E_VERSION_NOT_SUPPORTED)
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  if (FAILED(code))
    vtr::raise<vtr::io_failure>(io::error::io_failure);
  ring_ = made;
  if (!f.supported(made, IORING_OP_READ) || !f.supported(made, IORING_OP_WRITE) ||
      !f.supported(made, IORING_OP_CANCEL))
    vtr::raise<vtr::invalid_argument>(io::error::unsupported);
  IORING_INFO info{};
  event_ = ::CreateEventW(nullptr, FALSE, FALSE, nullptr);
  if (event_ == nullptr || FAILED(f.info(made, &info)) || FAILED(f.set_event(made, event_)) ||
      ::NtCreateWaitCompletionPacket(&packet_, GENERIC_ALL, nullptr) < 0)
    vtr::raise<vtr::io_failure>(io::error::io_failure);
  entries_ = info.SubmissionQueueSize;
  completions_ = info.CompletionQueueSize;
}

void ring::close() noexcept {
  if (ring_ != nullptr)
    (void)functions().close(native(std::exchange(ring_, nullptr)));
  for (void** handle : {&packet_, &event_})
    if (*handle != nullptr)
      ::CloseHandle(std::exchange(*handle, nullptr));
}

ring::~ring() {
  // From here the event is this function's to wait for, not the port's.
  if (packet_asked_ && ::NtCancelWaitCompletionPacket(packet_, TRUE) >= 0)
    port_.packet_withdrawn();
  packet_asked_ = false;
  while (in_flight() != 0) {
    if (cancelable_ != 0) // again for one that Windows had no memory for
      table_.for_each_live([this](op_slot& slot) { cancel(slot); });
    const bool taken = submit();
    if (!collect())
      ::WaitForSingleObject(event_, taken ? INFINITE : 1);
  }
  // A pool thread may still be leaving flushed(), whose last step is this counter.
  while (callbacks_.load(std::memory_order_acquire) != 0)
    ::SwitchToThread();
  port_.withdraw(source_);
  close();
}

bool ring::submit() noexcept {
  if (queued_ == 0)
    return true;
  ++stats_.submissions;
  const HRESULT code = functions().submit(native(ring_), 0, 0, nullptr);
  if (SUCCEEDED(code)) {
    queued_ = 0;
    return true;
  }
  if (passing_shortage(code))
    return false;
  char message[64];
  std::snprintf(message, sizeof message, "SubmitIoRing failed: 0x%lx",
                static_cast<unsigned long>(code));
  panic(message);
}

bool ring::admit() noexcept {
  // Windows refuses a submission that its completion queue has no room for.
  return expected_ + cancelable_ + 2 <= completions_ && make_room();
}

bool ring::make_room() noexcept {
  if (queued_ == entries_)
    (void)submit();
  return queued_ < entries_;
}

bool ring::queued(op_slot& slot, bool built) noexcept {
  if (!built)
    return false;
  slot.payload.cancelable = true;
  ++cancelable_;
  ++queued_;
  ++expected_;
  port_.serve(source_);
  return true;
}

// --- registered memory --------------------------------------------------------------------

void ring::register_memory(std::span<std::byte> memory) {
  VTR_ASSERT(!memory.empty() && memory.size() <= UINT32_MAX);
  const region made{memory.data(), static_cast<std::uint32_t>(memory.size())};
  if (!registering_) {
    regions_.push_back(made);
  } else {
    std::vector<region> all = newer_.empty() ? regions_ : newer_;
    all.push_back(made);
    newer_ = std::move(all);
  }
  port_.serve(source_);
}

std::size_t ring::registered_bytes() const noexcept {
  std::size_t bytes = 0;
  for (std::uint32_t i = 0; i < usable_; ++i)
    bytes += regions_[i].size;
  return bytes;
}

ring::place ring::place_of(const std::byte* at, std::uint32_t size) const noexcept {
  for (std::uint32_t i = 0; i < usable_; ++i) {
    // A buffer below the region is a huge offset.
    const std::uintptr_t offset =
        reinterpret_cast<std::uintptr_t>(at) - reinterpret_cast<std::uintptr_t>(regions_[i].at);
    if (offset <= regions_[i].size && size <= regions_[i].size - offset)
      return {i, static_cast<std::uint32_t>(offset)};
  }
  return {not_registered, 0};
}

void ring::ask_registration() noexcept {
  static_assert(sizeof(region) == sizeof(IORING_BUFFER_INFO) &&
                offsetof(region, size) == offsetof(IORING_BUFFER_INFO, Length));
  if (!registration_due() || expected_ + cancelable_ + 1 > completions_ || !make_room())
    return;
  // Transfers queued before this use the old table, whose regions the new one begins with.
  // Those after it do not wait for the answer: a refused request leaves no table at all.
  usable_ = 0;
  asked_ = agreed_ < regions_.size() ? agreed_ + 1 : agreed_;
  if (FAILED(functions().register_buffers(
          native(ring_), asked_, reinterpret_cast<const IORING_BUFFER_INFO*>(regions_.data()),
          registration))) {
    registration_ended(false);
    port_.serve(source_);
    return;
  }
  registering_ = true;
  ++queued_;
  ++expected_;
}

void ring::registration_ended(bool agreed) noexcept {
  registering_ = false;
  if (!newer_.empty()) {
    regions_.swap(newer_);
    newer_.clear();
  }
  if (agreed) {
    agreed_ = usable_ = asked_;
    return;
  }
  ++stats_.refusals;
  // The new region is given up, or, when there was none, all that Windows agreed to before.
  if (asked_ == agreed_)
    agreed_ = 0;
  regions_.erase(regions_.begin() + agreed_, regions_.begin() + asked_);
}

// --- transfers ----------------------------------------------------------------------------

// A transfer's buffer as Windows takes it: by its place in registered memory, or its address.
struct transfer_buffer {
  IORING_BUFFER_REF ref;
  transfer_buffer(ring& on, const std::byte* at, std::uint32_t size) noexcept
      : ref(const_cast<void*>(static_cast<const void*>(at))) {
    const ring::place place = on.place_of(at, size);
    if (place.region == ring::not_registered)
      return;
    ref = IORING_BUFFER_REF(place.region, place.offset);
    ++on.stats_.registered;
  }
};

bool ring::queue_read(op_slot& slot, std::byte* to, std::uint64_t offset) noexcept {
  return admit() &&
         queued(slot, SUCCEEDED(functions().read(
                          native(ring_), IORING_HANDLE_REF(static_cast<HANDLE>(slot.payload.file)),
                          transfer_buffer(*this, to, slot.payload.wanted).ref, slot.payload.wanted,
                          offset, reinterpret_cast<UINT_PTR>(&slot), IOSQE_FLAGS_NONE)));
}

bool ring::queue_write(op_slot& slot, const std::byte* from, std::uint64_t offset,
                       bool through) noexcept {
  return admit() &&
         queued(slot,
                SUCCEEDED(functions().write(
                    native(ring_), IORING_HANDLE_REF(static_cast<HANDLE>(slot.payload.file)),
                    transfer_buffer(*this, from, slot.payload.wanted).ref, slot.payload.wanted,
                    offset, through ? FILE_WRITE_FLAGS_WRITE_THROUGH : FILE_WRITE_FLAGS_NONE,
                    reinterpret_cast<UINT_PTR>(&slot), IOSQE_FLAGS_NONE)));
}

void ring::cancel(op_slot& slot) noexcept {
  // A flush runs to its end, and so does a transfer when Windows has no memory for the
  // submission that would make room.
  if (!slot.payload.cancelable || !make_room())
    return;
  if (FAILED(functions().cancel(native(ring_),
                                IORING_HANDLE_REF(static_cast<HANDLE>(slot.payload.file)),
                                reinterpret_cast<UINT_PTR>(&slot), cancel_request)))
    return;
  slot.payload.cancelable = false;
  --cancelable_;
  ++stats_.cancels;
  ++queued_;
  ++expected_;
  port_.serve(source_);
}

// Runs on a thread of Windows' pool.
struct flush_work {
  static void CALLBACK run(PTP_CALLBACK_INSTANCE, void* context) noexcept {
    auto& slot = *static_cast<op_slot*>(context);
    ring::flushed(slot, ::FlushFileBuffers(slot.payload.file) != 0 ? 0 : ::GetLastError());
  }
};

bool ring::start_flush(op_slot& slot) noexcept {
  callbacks_.fetch_add(1, std::memory_order_relaxed);
  if (functions().start_work(&flush_work::run, &slot, nullptr) == 0) {
    callbacks_.fetch_sub(1, std::memory_order_relaxed);
    return false;
  }
  ++stats_.flushes;
  ++flushing_;
  port_.serve(source_);
  return true;
}

void ring::flushed(op_slot& slot, std::uint32_t code) noexcept {
  ring& self = *slot.payload.on;
  slot.payload.flush_code = code;
  op_slot* head = self.flushed_.load(std::memory_order_relaxed);
  do
    slot.payload.flushed_next = head;
  while (!self.flushed_.compare_exchange_weak(head, &slot, std::memory_order_release,
                                              std::memory_order_relaxed));
  // The slot is the ring's again. The ring lives until callbacks_ is 0.
  ::SetEvent(self.event_);
  self.callbacks_.fetch_sub(1, std::memory_order_release);
}

void ring::deliver(op_slot& slot, std::int64_t result) noexcept {
  op_payload& p = slot.payload;
  if (p.flush_after && result == std::int64_t{p.wanted}) {
    // The write is done; it completes when it is durable.
    p.flush_after = false;
    if (start_flush(slot))
      return;
    result = -std::int64_t{ERROR_NO_SYSTEM_RESOURCES};
  }
  file_handle::untrack(slot);
  if (auto waiter = table_.complete(table_.id_of(slot), result))
    waiter.resume();
}

bool ring::collect() noexcept {
  bool any = false;
  op_slot* next = flushed_.exchange(nullptr, std::memory_order_acquire);
  while (next != nullptr) {
    op_slot& slot = *next;
    next = slot.payload.flushed_next; // before the slot is freed
    any = true;
    --flushing_;
    deliver(slot, slot.payload.flush_code == 0 ? std::int64_t{slot.payload.wanted}
                                               : -std::int64_t{slot.payload.flush_code});
  }
  // At most one queue's worth: operations that the resumed coroutines start, and that end
  // at once, wait for the next pass.
  IORING_CQE entry;
  for (std::uint32_t taken = 0; expected_ != 0 && taken < completions_; ++taken) {
    if (functions().pop(native(ring_), &entry) != S_OK)
      break;
    any = true;
    --expected_;
    ++stats_.completions;
    if (entry.UserData == cancel_request)
      continue;
    if (entry.UserData == registration) {
      registration_ended(SUCCEEDED(entry.ResultCode));
      continue;
    }
    auto& slot = *reinterpret_cast<op_slot*>(entry.UserData);
    if (std::exchange(slot.payload.cancelable, false))
      --cancelable_;
    deliver(slot, result_of(entry));
  }
  if (in_flight() != 0 || registration_due())
    port_.serve(source_);
  return any;
}

void ring::wait_for_packet() noexcept {
  if (packet_asked_)
    return;
  BOOLEAN signaled = FALSE;
  const NTSTATUS status = ::NtAssociateWaitCompletionPacket(
      packet_, port_.handle(), event_, static_cast<iocp::packet_source*>(&source_), nullptr, 0, 0,
      &signaled);
  VTR_ASSERT(status >= 0); // both handles are this object's, and nothing waits on them
  packet_asked_ = true;
  ++stats_.packets;
  port_.packet_due();
}

bool ring::pass(bool blocking) noexcept {
  ask_registration();
  const bool taken = submit();
  if (collect())
    return true;
  if (!taken) {
    // Windows had no memory for the submission: again soon, and not in a spin.
    port_.serve(source_);
    if (blocking)
      ::Sleep(1);
    return blocking;
  }
  if (!blocking || in_flight() == 0)
    return false;
  // A completion from here on sets the event again, so none is slept through.
  if (!packet_asked_) {
    ::ResetEvent(event_);
    if (collect())
      return true;
  }
  wait_for_packet();
  return false;
}

} // namespace vtr::ioring
