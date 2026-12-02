#include "lc1/game/world/soundscape.hpp"
#include "lc1/game/continent/continent.hpp"
#include "lc1/game/world/audio-presentation.hpp"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace {
void check(bool condition, char const *message)
{
    if (!condition)
        throw std::runtime_error(message);
}
} // namespace

int main(int argc, char **argv)
{
    try {
        auto const continent = lc1::Continent::make_present();
        if (argc == 3 && std::string_view{argv[1]} == "--backend") {
            // CTest selects OpenAL Soft's null backend; this never needs a speaker or GPU.
            for (int reload = 0; reload < 2; ++reload) {
                lc1::AudioPresentation presentation{continent, argv[2]};
                presentation.update({0, 2, 130}, {0, 0, -1}, {0, 1, 0});
                presentation.set_volume(0);
                presentation.update({1000, 2, 1000}, {1, 0, 0}, {0, 1, 0});
                presentation.set_volume(50);
                auto sound = lc1::audio::Sound::load_from_file(presentation.context(),
                                                               std::filesystem::path{argv[2]} /
                                                                   "audio/village/wind.wav");
                lc1::audio::Source music{presentation.context()};
                music.play(sound);
                check(music.is_playing(), "shared context supports independent music playback");
                music.stop();
                check(!music.is_playing(), "independent music stops before context teardown");
            }
            std::cout << "Audio null-backend playback passed\n";
            return EXIT_SUCCESS;
        }
        check(argc == 1, "usage: soundscape [--backend asset-root]");
        lc1::Continent const plain{{.origin = {0, 0},
                                    .tile_size = 16,
                                    .tiles = {{lc1::TileData{}}},
                                    .spawn = {1, 0, 1},
                                    .patches = {},
                                    .blocks = {},
                                    .locations = {},
                                    .roads = {},
                                    .height_samples = {}}};
        lc1::Soundscape empty{plain};
        empty.update({0, 0, 0});
        check(empty.emitters().empty(), "maps without village landmarks have no village ambience");
        lc1::Soundscape sounds{continent};
        glm::vec3 const listener{0, 2, 130};
        sounds.update(listener);
        auto const near =
            std::vector<lc1::SoundEmitter>{sounds.emitters().begin(), sounds.emitters().end()};
        check(!near.empty() && std::ranges::all_of(near, [](auto const &e) { return e.gain > 0; }),
              "village ambience is audible inside the village");
        auto const wind =
            std::ranges::find(near, "audio/village/wind.wav", &lc1::SoundEmitter::clip);
        check(wind != near.end() && wind->position == listener, "wind follows the listener");
        glm::vec3 const far{1000, 3, 1000};
        sounds.update(far);
        for (std::size_t i = 0; i < near.size(); ++i) {
            auto const &emitter = sounds.emitters()[i];
            check(emitter.clip == near[i].clip, "moving the listener preserves emitter identity");
            check(emitter.gain == 0, "leaving the village fades its ambience to silence");
            check(emitter.position == (emitter.clip == wind->clip ? far : near[i].position),
                  "localized emitters remain at their landmarks while wind follows the listener");
        }
        sounds.update(listener);
        for (std::size_t i = 0; i < near.size(); ++i)
            check(sounds.emitters()[i].gain == near[i].gain, "returning restores the ambient mix");
        std::cout << "Soundscape tests passed\n";
        return EXIT_SUCCESS;
    }
    catch (std::exception const &error) {
        std::cerr << error.what() << '\n';
        return EXIT_FAILURE;
    }
}
