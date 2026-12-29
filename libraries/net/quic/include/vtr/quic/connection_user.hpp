// What a protocol over QUIC keeps for a connection.
#pragma once

namespace vtr::quic {

// HTTP/3's session derives from it. It is reached from the connection without a search:
// connection::set_user.
class connection_user {
public:
  // The connection ends here: it is destroyed, or made anew for another client, which needs
  // no turn of the driver's and gives no event. It is not to be touched any more, not from
  // inside this call either, and it has forgotten this user, who may be destroyed here.
  virtual void connection_gone() noexcept = 0;

protected:
  connection_user() = default;
  connection_user(const connection_user&) = default;
  connection_user& operator=(const connection_user&) = default;
  ~connection_user() = default;
};

} // namespace vtr::quic
