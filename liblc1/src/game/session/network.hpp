#pragma once

#include "protocol.hpp"

#include <asio.hpp>

namespace lc1::net {
asio::ip::tcp::endpoint tcp_address(Endpoint const &endpoint);
asio::awaitable<Bytes> receive(asio::ip::tcp::socket &socket, std::size_t limit);
asio::awaitable<void> transmit(asio::ip::tcp::socket &socket, Bytes packet);
} // namespace lc1::net
