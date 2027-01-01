// A datagram socket whose sends cost less when several are begun before the first has ended: one
// call hands all of them to the system (io_uring). Who sends many datagrams asks for it at compile
// time. To another socket they go one after the other, since each is a call of its own and a second
// one on its way would save nothing.
#pragma once

#include <vtr/io/concepts.hpp>

namespace vtr::io {

// A datagram socket that gains by it says so:
//  static constexpr bool sends_together = true;
// and then several send_to may be on their way at once. Each resumes its own waiter, in any order,
// and the datagrams may leave in another order than that of the calls.
template <class D>
concept together_datagram_socket = datagram_socket<D> && requires { requires D::sends_together; };

} // namespace vtr::io
