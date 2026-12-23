#include "lc1/platform/input.hpp"

#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace {
enum class TestAction { Move, Other, Count };
enum class TestContext { Play, Menu };
using Binding = lc1::BasicBinding<TestAction, TestContext>;
using Router = lc1::BasicInputRouter<TestAction, TestContext>;

void check(bool condition, char const *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void routing()
{
    std::array const bindings{Binding{TestContext::Play, TestAction::Move, lc1::Key::W},
                              Binding{TestContext::Play, TestAction::Move, lc1::Key::Up},
                              Binding{TestContext::Menu, TestAction::Other, lc1::Key::W}};
    Router router{bindings, TestContext::Play};
    lc1::InputState state;
    state.on_key(lc1::Key::W, true);
    router.update(state);
    router.update(state);
    check(router.held(TestAction::Move) && router.pressed(TestAction::Move),
          "repeated updates preserve the same press");
    state.begin_frame();
    state.on_key(lc1::Key::Up, true);
    router.update(state);
    check(router.pressed(TestAction::Move), "second binding still reports a new press");
    state.begin_frame();
    state.on_key(lc1::Key::W, false);
    router.update(state);
    check(router.held(TestAction::Move) && !router.released(TestAction::Move),
          "releasing one binding preserves the action held by another");
    state.begin_frame();
    state.on_key(lc1::Key::Up, false);
    router.update(state);
    check(!router.held(TestAction::Move) && router.released(TestAction::Move),
          "last release ends the action");
    state.begin_frame();
    state.on_key(lc1::Key::W, true);
    std::array menu{Router::Layer{TestContext::Menu, lc1::InputPolicy::Exclusive},
                    Router::Layer{TestContext::Play}};
    router.update(state, menu);
    check(!router.held(TestAction::Move) && router.held(TestAction::Other),
          "only top context resolves bindings");
    router.update(state);
    check(router.layers().front().context == TestContext::Play && router.held(TestAction::Move) &&
              !router.held(TestAction::Other),
          "rebuilding layers restores base context without stale actions");
    state.begin_frame();
    state.on_key(lc1::Key::W, false);
    state.on_key(lc1::Key::Up, true);
    state.on_key(lc1::Key::Up, false);
    router.update(state);
    check(router.pressed(TestAction::Move) && router.released(TestAction::Move) &&
              !router.held(TestAction::Move),
          "press and release in one frame preserve both edges");
    check(!router.held(static_cast<TestAction>(999)), "invalid action reads are bounded");
}

void overlays()
{
    using namespace lc1;
    std::array bindings{Binding{TestContext::Play, TestAction::Move, Key::W},
                        Binding{TestContext::Play, TestAction::Other, Key::MouseLeft},
                        Binding{TestContext::Menu, TestAction::Move, Key::MouseLeft, true}};
    Router r{bindings, TestContext::Play};
    std::array layers{Router::Layer{TestContext::Menu}, Router::Layer{TestContext::Play}};
    InputState s;
    s.on_key(Key::MouseLeft, true);
    s.on_key(Key::W, true);
    r.update(s);
    s.begin_frame();
    r.update(s, layers);
    check(r.cancelled(TestAction::Other) && !r.released(TestAction::Other) &&
              r.held(TestAction::Move) && !r.pressed(TestAction::Move),
          "overlay cancels displaced actions without interrupting inherited movement");
    s.begin_frame();
    s.on_key(Key::MouseLeft, false);
    r.update(s);
    check(!r.released(TestAction::Other), "a cancelled trigger cannot fire later");
    layers[0].policy = InputPolicy::Exclusive;
    s.begin_frame();
    s.on_key(Key::MouseLeft, true);
    r.update(s, layers);
    s.begin_frame();
    r.update(s);
    check(!r.held(TestAction::Other) && !r.pressed(TestAction::Other),
          "closing a modal does not transfer its held click");
    s.begin_frame();
    s.on_key(Key::MouseLeft, false);
    r.update(s);
    check(!r.released(TestAction::Other), "a click started inside a modal has no gameplay release");
    s.begin_frame();
    s.on_key(Key::MouseLeft, true);
    r.update(s);
    check(r.pressed(TestAction::Other), "fresh click works after cancellation");
    s.begin_frame();
    s.release_all();
    r.update(s, {});
    check(r.cancelled(TestAction::Other) && !r.released(TestAction::Other),
          "focus loss cancels instead of releasing");
}
} // namespace

int main()
{
    try {
        routing();
        overlays();
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
