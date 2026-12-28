#include "lc1/scene/glb.hpp"
#include "lc1/scene/model-definition.hpp"
#include "lc1/utf8-path.hpp"

#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <sstream>

int main(int argc, char **argv)
{
    bool const check = argc > 1 && std::string_view{argv[1]} == "--check";
    int const first = check ? 2 : 1;
    if (argc <= first) {
        std::cerr << "usage: lc1_export_animation [--check] MODEL.glb[.zst] ...\n";
        return 1;
    }
    for (int i = first; i < argc; ++i) {
        auto const path = lc1::scene::glb_file(lc1::path_from_utf8(argv[i]));
        auto output = path;
        if (output.extension() == ".zst")
            output.replace_extension();
        if (output.extension() != ".glb") {
            std::cerr << "expected a GLB: " << path << '\n';
            return 1;
        }
        output += ".clips";
        auto const clips = lc1::scene::ModelDefinition::load_animation_durations(path);
        std::ostringstream text;
        text << "LC1CLIPS1 " << std::filesystem::file_size(path) << ' ' << clips.size() << '\n'
             << std::setprecision(std::numeric_limits<float>::max_digits10);
        for (auto const &[name, duration] : clips)
            text << std::quoted(name) << ' ' << duration << '\n';
        if (check) {
            std::ifstream in{output, std::ios::binary};
            if (!in || std::string{std::istreambuf_iterator<char>{in}, {}} != text.str()) {
                std::cerr << "stale animation metadata: " << output << '\n';
                return 1;
            }
        }
        else {
            std::ofstream file{output, std::ios::binary};
            file << text.str();
            file.close();
            if (!file) {
                std::cerr << "cannot write " << output << '\n';
                return 1;
            }
        }
        std::cout << output << " (" << clips.size() << " clips)\n";
    }
}
