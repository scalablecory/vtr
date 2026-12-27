// What a device has from its machine (decision 0269): the machine knows it from its constructor on,
// so guest::run (guest.hpp) keeps it going and stops it without being told. `disk_controller` and
// `kept_adapter` are two. Who writes another derives from this:
//
//   class my_device final : public hv::device {
//   public:
//     explicit my_device(hv::guest& vm) noexcept : device(vm) {}
//   private:
//     bool poll_device() noexcept override { return channel_.poll(); }
//     vtr::task<void> give_back() override;
//   };
//
// Its life. Make the machine first, so that it is destroyed last. A device may be made and
// destroyed before run(), after it, or in the program. It is a panic, with a sentence, to destroy
// a machine before its device, or a device while run() works with it.
#pragma once

#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>

namespace vtr::hyperv {

class guest; // guest.hpp

// The base of a device. Not moved: its machine has its address.
class device {
public:
  device(const device&) = delete;
  device& operator=(const device&) = delete;

protected:
  explicit device(guest& vm) noexcept;
  virtual ~device();
  // Panics while run() works with the device. For a destructor whose members are at work then: the
  // base's own comes after they are gone.
  void check_free() const noexcept;
  // Takes the coroutine frames of one more give_back() now, so that a lack of memory later does
  // not keep the device from being stopped. run() does it for a device that is there before the
  // program; one that is made in the program calls it as it starts. Throws: `out_of_space`.
  void expect_stop();

  guest* const vm_;

private:
  friend class guest;

  // For the event loop, after the bus and the interrupts: whether anything happened. What it
  // resumes may destroy devices, this one too.
  virtual bool poll_device() noexcept = 0;
  // Its own work beside the program, until `stop`. An empty task: it has none.
  virtual task<void> keep_going(io::cancel_token stop);
  // Gives back what it shares with the host. run() asks for it before the program begins, after
  // the program, and after the bus is left: a device that is not started does nothing.
  // Throws: `io_failure` (`error::host_timeout`) for a host that does not answer.
  virtual task<void> give_back() = 0;
  // Whether it waits in vain for the host.
  [[nodiscard]] virtual bool waits_in_vain() const noexcept;

  device* next_ = nullptr; // on the machine's list, in the order in which they were made
  device** link_;          // what points here
  task<void> last_stop_;   // a give_back() for after the leave
  bool at_work_ = false;   // run() has it do its own work, or give back
};

} // namespace vtr::hyperv
