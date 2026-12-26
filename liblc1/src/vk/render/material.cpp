#include "lc1/vk/render/material.hpp"
#include "lc1/error.hpp"
#include "lc1/vk/resources/gpu-texture.hpp"

#include <array>
#include <cmath>

namespace lc1 {
void validate_material(MaterialInfo const &info)
{
    info.parameters.validate();
    if (!std::isfinite(info.triplanar_scale) || info.triplanar_scale < 0)
        throw Error("invalid PBR material factors");
    if (info.occlusion.texture)
        throw Error("occlusion textures require the IBL milestone");
    std::array const textures{info.base_color, info.metallic_roughness, info.normal, info.occlusion,
                              info.emissive};
    std::array const color_spaces{TextureColorSpace::Srgb, TextureColorSpace::Linear,
                                  TextureColorSpace::Linear, TextureColorSpace::Linear,
                                  TextureColorSpace::Srgb};
    // Validate every slot, including slots not yet sampled.
    for (std::size_t i = 0; i < textures.size(); ++i)
        if (textures[i].texture && textures[i].texture->color_space() != color_spaces[i])
            throw Error("PBR texture slot {} has the wrong color space", i);
}
} // namespace lc1
