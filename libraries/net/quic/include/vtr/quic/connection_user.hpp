// What a protocol over QUIC keeps for a connection.
#pragma once

namespace vtr::quic {

// HTTP/3's session derives from it. It is reached from the connection without a search:
// connection::set_user.
class connection_user {
public:
  using gone_fn = void (*)(connection_user& self) noexcept;

  // The connection calls it when it ends: it is destroyed, or made anew for another client,
  // which needs no turn of the driver's and gives no event. The connection is not to be
  // touched any more, not from inside this call either, and it has forgotten this user, who
  // may be destroyed here.
  void connection_gone() noexcept { gone_(*this); }

protected:
  explicit connection_user(gone_fn gone) noexcept : gone_(gone) {}
  connection_user(const connection_user&) = default;
  connection_user& operator=(const connection_user&) = default;
  ~connection_user() = default;

private:
  gone_fn gone_; // a pointer, not a virtual function: that would keep a type's name in an image
};

} // namespace vtr::quic
