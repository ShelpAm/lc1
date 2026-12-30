#include "network.hpp"
#include "lc1/error.hpp"

#include <charconv>

namespace lc1 {
namespace net {
using asio::awaitable;
using asio::use_awaitable;
using asio::ip::tcp;

tcp::endpoint tcp_address(Endpoint const &endpoint)
{
    asio::error_code error;
    auto address = asio::ip::make_address(endpoint.address, error);
    if (error)
        throw Error("invalid server IP address {}", endpoint.address);
    return {address, endpoint.port};
}

// A short read is normal on a TCP stream. Bound each frame before allocating.
awaitable<Bytes> receive(tcp::socket &socket, std::size_t limit)
{
    std::uint32_t size;
    co_await asio::async_read(socket, asio::buffer(&size, sizeof(size)), use_awaitable);
    if (!size || size > limit)
        throw Error("invalid network frame size {}", size);
    Bytes packet(size);
    co_await asio::async_read(socket, asio::buffer(packet), use_awaitable);
    co_return packet;
}

awaitable<void> transmit(tcp::socket &socket, Bytes packet)
{
    auto const size = static_cast<std::uint32_t>(packet.size());
    std::array<asio::const_buffer, 2> data{asio::buffer(&size, sizeof(size)), asio::buffer(packet)};
    co_await asio::async_write(socket, data, use_awaitable);
}

} // namespace net

Endpoint Endpoint::parse(std::string_view text)
{
    auto split = text.rfind(':');
    if (split == std::string_view::npos || !split)
        throw Error("expected IP:PORT, got {}", text);
    auto ip = text.substr(0, split);
    if (ip.starts_with('[') && ip.ends_with(']'))
        ip = ip.substr(1, ip.size() - 2);
    std::uint16_t port{};
    auto end = text.data() + text.size();
    auto result = std::from_chars(text.data() + split + 1, end, port);
    if (result.ec != std::errc{} || result.ptr != end || !port)
        throw Error("invalid server port in {}", text);
    return {std::string(ip), port};
}

} // namespace lc1
