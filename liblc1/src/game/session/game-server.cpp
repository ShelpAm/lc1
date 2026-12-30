#include "lc1/game/session/game-server.hpp"
#include "lc1/error.hpp"
#include "network.hpp"

#include <algorithm>
#include <asio/experimental/parallel_group.hpp>
#include <format>
#include <mutex>
#include <spdlog/spdlog.h>
#include <thread>
#include <vector>

namespace lc1 {
namespace {
using asio::awaitable;
using asio::use_awaitable;
using asio::ip::tcp;
using net::Bytes;
using net::receive;
using net::tcp_address;
using net::transmit;
using Clock = std::chrono::steady_clock;

struct Peer {
    explicit Peer(tcp::socket incoming)
        : executor(incoming.get_executor()), socket(std::move(incoming)),
          changed(executor, Clock::time_point::max())
    {
    }

    asio::any_io_executor const executor;
    tcp::socket socket;
    asio::steady_timer changed;
    std::optional<GameSimulation::Connection> connection;

    awaitable<void> inputs()
    {
        for (;;) {
            auto command = net::read_command(co_await receive(socket, net::max_command));
            if (auto *input = std::get_if<net::BoundInput>(&command))
                connection->send(input->character, std::move(input->input));
            else
                connection->transfer_control(std::get<CharacterId>(command));
        }
    }

    awaitable<void> publish(GameSimulation &simulation)
    {
        net::SnapshotStream stream;
        float rate{};
        for (;;) {
            auto current = simulation.snapshot();
            auto speed = simulation.time_rate();
            if (current == stream.previous && rate == speed) {
                // Cancellation signals a publication. A slow socket skips intermediate
                // ticks and resumes from the last snapshot sent on this connection.
                auto [error] = co_await changed.async_wait(asio::as_tuple(use_awaitable));
                if ((co_await asio::this_coro::cancellation_state).cancelled() !=
                    asio::cancellation_type::none)
                    co_return;
                if (error && error != asio::error::operation_aborted)
                    throw Error("snapshot notification: {}", error.message());
                continue;
            }
            rate = speed;
            auto packet = stream.encode(std::move(current), connection->player_id(), rate);
            co_await transmit(socket, std::move(packet));
        }
    }
};
} // namespace

struct GameServer::Impl {
    asio::io_context io;
    tcp::acceptor listener;
    Endpoint bound;
    // The registry is shared; each peer's socket, timer and stream live on its strand.
    std::mutex peers_mutex;
    std::map<PlayerId, std::shared_ptr<Peer>> peers;
    std::uint32_t tick_rate;
    GameSimulation simulation;
    std::vector<std::jthread> workers;

    Impl(Save const &save, std::filesystem::path const &catalog, std::filesystem::path const &root,
         SimulationSettings settings, Endpoint const &listen)
        : listener(asio::make_strand(io), tcp_address(listen)),
          bound{listen.address, listener.local_endpoint().port()},
          tick_rate(settings.world.tick_rate), simulation(save, catalog, root, settings, [this] {
              asio::post(io, [this] {
                  std::scoped_lock lock{peers_mutex};
                  for (auto const &[id, peer] : peers)
                      asio::post(peer->executor, [peer] { peer->changed.cancel(); });
              });
          })
    {
        accept();
        auto const count = std::clamp(std::thread::hardware_concurrency(), 2U, 4U);
        workers.reserve(count);
        try {
            for (unsigned i = 0; i < count; ++i)
                workers.emplace_back([this] { io.run(); });
        }
        catch (...) {
            io.stop();
            throw;
        }
        spdlog::info("[server] listening {}:{} io_threads={}", bound.address, bound.port, count);
    }

    ~Impl() { io.stop(); }

    void accept()
    {
        listener.async_accept(asio::make_strand(io), [this](asio::error_code error,
                                                            tcp::socket socket) {
            if (!error) {
                auto peer = std::make_shared<Peer>(std::move(socket));
                asio::co_spawn(peer->executor, serve(peer),
                               [this, peer](std::exception_ptr failure) {
                                   if (peer->connection) {
                                       auto id = peer->connection->player_id();
                                       {
                                           std::scoped_lock lock{peers_mutex};
                                           peers.erase(id);
                                       }
                                       peer->connection->disconnect();
                                       spdlog::info("[server] disconnected player={}", id.value);
                                   }
                                   if (failure) {
                                       try {
                                           std::rethrow_exception(failure);
                                       }
                                       catch (std::system_error const &e) {
                                           spdlog::debug("[server] socket: {}", e.what());
                                       }
                                       catch (Error const &e) {
                                           spdlog::error("[server] {}", e.diagnostic());
                                       }
                                       catch (std::exception const &e) {
                                           spdlog::error("[server] {}", e.what());
                                       }
                                   }
                               });
            }
            else
                spdlog::warn("[server] accept: {}", error.message());
            accept();
        });
    }

    awaitable<void> serve(std::shared_ptr<Peer> owner)
    {
        auto &peer = *owner;
        peer.socket.set_option(tcp::no_delay(true));
        auto hello = net::read_hello(co_await receive(peer.socket, 64));
        net::Welcome reply{};
        if (hello.version != net::protocol_version) {
            reply.error =
                std::format("incompatible lc1 protocol (server v{})", net::protocol_version);
            spdlog::warn("[server] rejected client protocol v{}: {}", hello.version, reply.error);
        }
        else {
            peer.connection = simulation.connect();
            reply.player = peer.connection->player_id();
            {
                std::scoped_lock lock{peers_mutex};
                peers.emplace(reply.player, owner);
            }
            reply.continent = simulation.continent().identity();
            reply.tick_rate = tick_rate;
        }
        co_await transmit(peer.socket, net::encode(reply));
        if (!peer.connection)
            co_return;
        spdlog::info("[server] connected player={}", reply.player.value);
        // Report the terminating operation, not the cancellation of its sibling.
        auto [order, input, output] =
            co_await asio::experimental::make_parallel_group(
                asio::co_spawn(peer.executor, peer.inputs(), asio::deferred),
                asio::co_spawn(peer.executor, peer.publish(simulation), asio::deferred))
                .async_wait(asio::experimental::wait_for_one(), use_awaitable);
        if (auto failure = order.front() == 0 ? input : output)
            std::rethrow_exception(failure);
    }
};

GameServer::GameServer(std::filesystem::path const &directory, std::filesystem::path const &catalog,
                       std::filesystem::path const &root, SimulationSettings settings,
                       Endpoint const &listen)
try
    : impl_(std::make_unique<Impl>(Save{directory, std::vector<SerializedPlayer>{}}, catalog, root,
                                   settings, listen)) {
}
catch (std::system_error const &e) {
    throw Error("listen {}:{}: {}", listen.address, listen.port, e.what());
}
GameServer::~GameServer() = default;

Endpoint GameServer::endpoint() const
{
    return impl_->bound;
}

GameSimulation &GameServer::simulation()
{
    return impl_->simulation;
}

} // namespace lc1
