#include "lc1/game/session/game-client.hpp"
#include "lc1/error.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/dialog/dialog.hpp"
#include "lc1/game/session/player-prediction.hpp"
#include "network.hpp"

#include <deque>
#include <mutex>
#include <spdlog/spdlog.h>
#include <string_view>
#include <thread>

namespace lc1 {
using asio::awaitable;
using asio::use_awaitable;
using asio::ip::tcp;
using net::Bytes;
using net::receive;
using net::tcp_address;
using net::transmit;
using Clock = std::chrono::steady_clock;

struct GameClient::Impl {
    asio::io_context io;
    tcp::socket socket{io};
    PlayerId player{};
    std::uint64_t sequence{};
    // Only the main thread knows which binding was shown when it sampled input.
    std::optional<CharacterId> displayed;
    PlayerPrediction prediction;
    std::uint32_t tick_rate{};
    std::optional<Continent> continent;
    DialogCatalog dialogs;
    net::SnapshotStream stream;
    std::deque<Bytes> outgoing;
    std::mutex mutex;
    std::shared_ptr<WorldSnapshot const> previous, current;
    Clock::time_point published;
    std::uint64_t bytes{};
    std::exception_ptr failure;
    std::jthread worker;

    Impl(Endpoint const &endpoint, std::filesystem::path const &root,
         std::filesystem::path const &catalog)
        : dialogs(catalog)
    {
        constexpr auto timeout = std::chrono::seconds{15};
        asio::steady_timer timer(io, timeout);
        std::string_view stage = "establishing TCP connection";
        bool timed_out = false;
        timer.async_wait([&](asio::error_code ec) {
            if (!ec) {
                timed_out = true;
                socket.close();
            }
        });
        // Only the initial handshake and first snapshot block the caller.
        asio::co_spawn(io, connect(endpoint, root, stage), [&](std::exception_ptr e) {
            failure = e;
            timer.cancel();
        });
        io.run();
        if (timed_out)
            throw Error("connect {}:{} timed out after {}s while {} (client protocol v{})",
                        endpoint.address, endpoint.port, timeout.count(), stage,
                        net::protocol_version);
        if (failure)
            std::rethrow_exception(failure);
        io.restart();
        asio::co_spawn(io, read_loop(), [this](std::exception_ptr e) { fail(e); });
        spdlog::info("[client] connected {}:{} player={} tick={} first_bytes={}", endpoint.address,
                     endpoint.port, player.value, current->tick, bytes);
        worker = std::jthread([this] { io.run(); });
    }

    ~Impl() { io.stop(); }

    awaitable<void> connect(Endpoint const &endpoint, std::filesystem::path const &root,
                            std::string_view &stage)
    {
        co_await socket.async_connect(tcp_address(endpoint), use_awaitable);
        socket.set_option(tcp::no_delay(true));
        stage = "sending Hello";
        co_await transmit(socket, net::encode(net::Hello{net::protocol_version}));
        stage = "waiting for server Welcome after sending Hello";
        auto reply = net::read_welcome(co_await receive(socket, 4096));
        if (!reply.error.empty())
            throw Error("server {}:{} rejected connection (client protocol v{}): {}",
                        endpoint.address, endpoint.port, net::protocol_version, reply.error);
        tick_rate = reply.tick_rate;
        player = reply.player;
        continent.emplace(Continent::load(reply.continent, root));
        stage = "waiting for the first snapshot";
        co_await read_snapshot();
    }

    awaitable<void> read_snapshot()
    {
        auto packet = co_await receive(socket, net::max_snapshot);
        auto next = stream.decode(packet, *continent);
        auto now = Clock::now();
        std::scoped_lock lock{mutex};
        bytes += sizeof(std::uint32_t) + packet.size();
        if (!current)
            previous = next;
        else if (next->tick != current->tick)
            previous = current;
        else {
            // Rescale only the unfinished part of this interval on a speed change.
            auto elapsed = std::chrono::duration<double>(now - published);
            now -= std::chrono::duration_cast<Clock::duration>(elapsed * current->time_rate /
                                                               next->time_rate);
        }
        current = std::move(next);
        published = now;
    }

    awaitable<void> read_loop()
    {
        for (;;)
            co_await read_snapshot();
    }

    void fail(std::exception_ptr e)
    {
        if (!e)
            return;
        std::scoped_lock lock{mutex};
        if (!failure)
            failure = e;
        asio::error_code ignored;
        socket.close(ignored);
    }

    void check() const
    {
        if (failure) {
            try {
                std::rethrow_exception(failure);
            }
            catch (std::system_error const &e) {
                throw Error("server disconnected: {}", e.what());
            }
        }
    }

    awaitable<void> write_loop()
    {
        while (!outgoing.empty()) {
            co_await transmit(socket, std::move(outgoing.front()));
            outgoing.pop_front();
        }
    }

    void queue(net::Command const &command)
    {
        auto packet = net::encode(command);
        if (packet.size() > net::max_command)
            throw Error("input exceeds network size limit");
        {
            std::scoped_lock lock{mutex};
            check();
        }
        asio::post(io, [this, packet = std::move(packet)]() mutable {
            outgoing.push_back(std::move(packet));
            if (outgoing.size() == 1)
                asio::co_spawn(io, write_loop(), [this](std::exception_ptr e) { fail(e); });
        });
    }
};

GameClient::GameClient(Endpoint const &endpoint, std::filesystem::path const &root,
                       std::filesystem::path const &catalog)
try : impl_(std::make_unique<Impl>(endpoint, root, catalog)) {
}
catch (std::system_error const &e) {
    throw Error("connect {}:{}: {}", endpoint.address, endpoint.port, e.what());
}
GameClient::~GameClient() = default;
GameClient::GameClient(GameClient &&) noexcept = default;

PlayerId GameClient::player_id() const
{
    return impl_->player;
}

Continent const &GameClient::continent() const
{
    return *impl_->continent;
}

DialogCatalog const &GameClient::dialog_catalog() const
{
    return impl_->dialogs;
}

std::uint64_t GameClient::received_bytes() const
{
    std::scoped_lock lock{impl_->mutex};
    return impl_->bytes;
}

std::uint64_t GameClient::send(ClientInput input)
{
    if (!impl_->displayed)
        throw Error("select a character before sending input");
    auto const sent = Clock::now();
    net::Command const command{net::BoundInput{*impl_->displayed, std::move(input)}};
    impl_->queue(command);
    impl_->prediction.submit(++impl_->sequence, std::get<net::BoundInput>(command).input.controls,
                             sent);
    return impl_->sequence;
}

void GameClient::transfer_control(CharacterId target)
{
    impl_->queue(target);
}

WorldSnapshot GameClient::presentation_snapshot() const
{
    std::shared_ptr<WorldSnapshot const> previous, current;
    Clock::time_point received, now;
    {
        std::scoped_lock lock{impl_->mutex};
        impl_->check();
        previous = impl_->previous;
        current = impl_->current;
        received = impl_->published;
        now = Clock::now();
    }
    auto const elapsed = std::chrono::duration<float>(now - received);
    auto const alpha =
        std::clamp(elapsed.count() * impl_->tick_rate * current->time_rate, 0.F, 1.F);
    auto frame = interpolate_world(*previous, *current, alpha);
    if (auto it = frame.players.find(impl_->player); it != frame.players.end())
        impl_->displayed = it->second.character_id;
    impl_->prediction.apply(*impl_->continent, impl_->player, *current, frame, impl_->tick_rate,
                            received, now);
    return frame;
}

} // namespace lc1
