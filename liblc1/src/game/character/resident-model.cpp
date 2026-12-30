#include "lc1/error.hpp"
#include "lc1/game/character/character-model.hpp"
#include "lc1/game/character/model-config.hpp"

#include "profile-mesh.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <glm/gtx/quaternion.hpp>
#include <span>

namespace lc1 {
namespace {
// Cross sections of a sewn piece, ordered from the lower edge to the upper edge.
// Gather controls the depth of the folds, bias tilts a seam, shade darkens tucked fabric.
struct Cut {
    float y, width, depth;
    float z = 0, x = 0, gather = 0, bias = 0, shade = 1, border = 0;
};

void drape(ProfileMesh &mesh, std::initializer_list<Cut> pattern, glm::vec3 dye, unsigned sides,
           float twist = 0, glm::vec3 trim = {})
{
    std::span const rows{pattern.begin(), pattern.size()};
    auto const start = static_cast<std::uint32_t>(mesh.vertices.size());
    auto const stride = sides + 1;
    auto const length = rows.back().y - rows.front().y;
    // Put the UV seam at the back. Vary the spacing along the circumference so that
    // folds run continuously from one section to the next, widening away from a seam.
    for (unsigned j = 0; j < sides; ++j) {
        float const a = glm::two_pi<float>() * j / sides;
        float const x = -std::sin(a), z = std::cos(a);
        float const phase = a + .055F * std::sin(3 * a) + .037F * std::sin(5 * a + .8F);
        float const slant = x * .59F + std::sin(2 * a + .41F) * .41F;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            auto const &r = rows[i];
            float const v = (r.y - rows.front().y) / length;
            float const theta = phase + twist * v;
            float const fold = .62F * std::cos(8 * theta) + .38F * std::sin(13 * theta + .6F);
            float const offset = fold * r.gather;
            mesh.vertices.push_back(
                {.position = {r.x + (r.width + offset) * x, r.y + r.bias * slant,
                              r.z + (r.depth + offset) * z},
                 .color = glm::mix(dye, trim, r.border) * r.shade *
                          (1.F + std::min(r.gather * 38.F, .41F) * fold),
                 .uv = {static_cast<float>(j) / sides, 1 - v}});
        }
    }
    auto const count = static_cast<unsigned>(rows.size());
    for (unsigned i = 0; i < count; ++i) {
        auto seam = mesh.vertices[start + i];
        seam.uv.x = 1;
        mesh.vertices.push_back(seam);
    }
    for (unsigned j = 0; j < stride; ++j) {
        for (unsigned i = 0; i < count; ++i) {
            auto const k = start + j * count + i;
            auto &p = mesh.vertices[k];
            auto const up =
                mesh.vertices[k + (i + 1 < count)].position - mesh.vertices[k - (i > 0)].position;
            auto const across =
                mesh.vertices[start + ((j + 1) % sides) * count + i].position -
                mesh.vertices[start + ((j + sides - 1) % sides) * count + i].position;
            p.normal = glm::normalize(glm::cross(up, across));
            if (j < sides && i > 0)
                mesh.indices.insert(mesh.indices.end(),
                                    {k - 1, k, k + count, k - 1, k + count, k + count - 1});
        }
    }
}
} // namespace

scene::ModelDefinition::Source make_resident_model(std::string_view role,
                                                   std::filesystem::path const &asset_root)
{
    using V = glm::vec3;
    enum class Hat { Cap, Hood, Straw, Turban, Bare, Helmet };

    struct Outfit {
        std::string_view name;
        V cloth, trim;
        Hat hat;
        bool robe, pack;
    };

    constexpr V chestnut{0.13F, 0.047F, 0.022F}, black{0.034F, 0.02F, 0.017F};
    constexpr V leather{0.16F, 0.066F, 0.031F}, linen{0.82F, 0.72F, 0.49F},
        brass{0.76F, 0.42F, 0.08F};
    constexpr V indigo{0.06F, 0.12F, 0.32F}, rust{0.46F, 0.09F, 0.046F}, pine{0.05F, 0.21F, 0.13F};
    constexpr Outfit styles[]{{"merchant", rust, brass, Hat::Turban, true, false},
                              {"dyer", {0.31F, 0.075F, 0.25F}, linen, Hat::Bare, true, false},
                              {"porter", {0.48F, 0.27F, 0.09F}, leather, Hat::Cap, false, true},
                              {"baker", indigo, linen, Hat::Cap, true, false},
                              {"hunter", pine, leather, Hat::Hood, false, true},
                              {"herbalist", {0.11F, 0.36F, 0.28F}, linen, Hat::Bare, true, true},
                              {"farmer", {0.29F, 0.31F, 0.11F}, linen, Hat::Straw, false, false},
                              {"scribe", indigo, brass, Hat::Cap, true, false},
                              {"elder", {0.21F, 0.13F, 0.12F}, linen, Hat::Bare, true, false},
                              {"sailor", {0.09F, 0.29F, 0.40F}, rust, Hat::Turban, false, false},
                              {"miner", {0.28F, 0.22F, 0.19F}, brass, Hat::Helmet, false, true},
                              {"shepherd", linen, rust, Hat::Hood, false, false},
                              {"smith", {0.20F, 0.22F, 0.25F}, leather, Hat::Bare, false, false},
                              {"courier", {0.60F, 0.25F, 0.045F}, indigo, Hat::Cap, false, true}};
    std::vector<scene::Mesh> meshes;
    std::vector<scene::ModelNode> nodes;
    ProfileMesh mesh;
    std::size_t mapped = 0;
    auto part = [&](std::string name, V offset, std::optional<std::size_t> parent,
                    float pivot = 0.F) {
        if (pivot != 0)
            for (auto &vertex : mesh.vertices)
                vertex.position.y -= pivot;
        auto const id = nodes.size();
        nodes.push_back({.name = std::move(name),
                         .parent_index = parent,
                         .transform = {.translation = offset},
                         .mesh_index = meshes.size()});
        meshes.emplace_back(std::move(mesh.vertices), std::move(mesh.indices));
        mesh = {};
        mapped = 0;
        return id;
    };
    if (role == "horse") {
        // Forward is -Z. Run the barrel from chest to croup, dipping under the saddle.
        auto const along_back = glm::angleAxis(glm::half_pi<float>(), V{1, 0, 0});
        constexpr V bay{.255F, .081F, .034F}, tack{.065F, .031F, .016F};
        mesh.loft({0, 1.09F, 0},
                  {{-.91F, .04F, .047F, -.025F},
                   {-.834F, .216F, .24F},
                   {-.65F, .303F, .335F, -.034F},
                   {-.44F, .323F, .384F, -.025F},
                   {-.25F, .34F, .37F},
                   {0, .342F, .352F, .019F},
                   {.275F, .293F, .309F, -.034F},
                   {.53F, .334F, .345F, -.053F},
                   {.71F, .315F, .329F, -.043F},
                   {.862F, .226F, .245F, -.026F},
                   {.935F, .092F, .119F}},
                  bay, 16, along_back);
        mesh.loft({},
                  {{1.12F, .257F, .259F, -.616F},
                   {1.36F, .239F, .302F, -.648F},
                   {1.54F, .192F, .27F, -.723F},
                   {1.72F, .15F, .174F, -.838F},
                   {1.884F, .123F, .136F, -.924F},
                   {1.958F, .08F, .073F, -.976F}},
                  bay);
        mesh.loft({},
                  {{1.427F, .062F, .081F, -.383F},
                   {1.584F, .1F, .107F, -.478F},
                   {1.81F, .088F, .103F, -.707F},
                   {1.985F, .067F, .107F, -.913F},
                   {2.025F, .028F, .058F, -.962F}},
                  black);
        mesh.loft({},
                  {{.285F, .018F, .028F, 1.157F, .06F},
                   {.409F, .073F, .069F, 1.102F, .04F},
                   {.768F, .11F, .098F, 1.063F},
                   {1.137F, .075F, .095F, .977F},
                   {1.332F, .086F, .1F, .85F},
                   {1.377F, .049F, .06F, .779F}},
                  black);

        // The cheek, nasal bridge and muzzle share the same inclined axis as the bridle.
        constexpr V head_center{0, 1.805F, -1.13F};
        auto const incline = glm::angleAxis(.78F, V{1, 0, 0});
        mesh.loft(head_center,
                  {{-.345F, .096F, .098F, -.025F},
                   {-.285F, .094F, .093F, -.029F},
                   {-.18F, .098F, .103F, -.026F},
                   {-.068F, .129F, .146F, .008F},
                   {.04F, .152F, .174F, .015F},
                   {.138F, .14F, .143F, .008F},
                   {.207F, .097F, .097F},
                   {.235F, .051F, .058F, .014F}},
                  bay, 12, incline);
        mesh.loft(head_center,
                  {{-.455F, .044F, .048F, -.025F},
                   {-.417F, .093F, .098F, -.024F},
                   {-.37F, .102F, .108F, -.022F},
                   {-.32F, .096F, .096F, -.027F}},
                  chestnut, 12, incline);
        mesh.loft(head_center, {{-.271F, .103F, .103F, -.028F}, {-.242F, .104F, .105F, -.028F}},
                  tack, 12, incline);
        for (float side : {-1.F, 1.F}) {
            mesh.loft({side * .081F, 1.935F, -.982F},
                      {{0, .035F, .045F},
                       {.077F, .044F, .051F, -.019F, side * .017F},
                       {.175F, .011F, .015F, -.062F, side * .045F}},
                      bay, 8);
            mesh.oval(head_center + incline * V{side * .13F, .079F, -.07F}, {.023F, .018F, .03F},
                      black, incline);
            mesh.oval(head_center + incline * V{side * .079F, -.371F, -.084F},
                      {.016F, .031F, .018F}, black, incline);
            auto const bit = head_center + incline * V{side * .104F, -.313F, .012F};
            V const cheek{side * .161F, 1.827F, -1.061F};
            mesh.rod({side * .093F, 1.974F, -.933F}, cheek, .014F, tack);
            mesh.rod(cheek, bit, .014F, tack);
            mesh.oval(bit, {.014F, .028F, .028F}, brass);
            // Stirrup leathers hang down either side of the saddle blanket.
            mesh.rod({side * .239F, 1.405F, -.085F}, {side * .352F, 1.265F, -.095F}, .017F, tack);
            for (float z : {-.164F, -.05F})
                mesh.rod({side * .352F, 1.265F, -.095F}, {side * .366F, .877F, z}, .012F, tack);
            mesh.rod({side * .366F, .877F, -.171F}, {side * .366F, .877F, -.04F}, .017F, brass);
            V const rein{side * .249F, 1.351F, -.829F};
            mesh.rod(bit, rein, .009F, tack);
            mesh.rod(rein, {side * .186F, 1.465F, -.235F}, .009F, tack);
        }

        mesh.loft({0, 1.09F, 0}, {{-.293F, .351F, .385F}, {-.215F, .353F, .38F}}, tack, 16,
                  along_back);
        mesh.loft({0, 1.262F, 0},
                  {{-.346F, .282F, .173F},
                   {-.29F, .34F, .2F},
                   {.31F, .333F, .201F},
                   {.397F, .281F, .181F}},
                  indigo, 16, along_back);
        mesh.loft({0, 1.384F, 0},
                  {{-.288F, .152F, .091F, -.05F},
                   {-.228F, .239F, .12F, -.03F},
                   {0, .281F, .099F},
                   {.19F, .257F, .134F, -.042F},
                   {.261F, .186F, .09F, -.067F}},
                  leather, 12, along_back);
        auto const trunk = part("Horse", {}, {});
        scene::AnimationClip trot{.name = "Trot", .channels = {}};
        for (float side : {-1.F, 1.F})
            for (float end : {-1.F, 1.F}) {
                // Forelegs descend nearly straight. Hind legs turn through the stifle and hock.
                bool const hind = end > 0;
                float const joint = hind ? .103F : -.014F;
                mesh.loft({},
                          {{-.537F, .066F, .069F, joint},
                           {-.451F, .065F, .079F, joint},
                           {-.308F, .082F, .105F, hind ? .008F : .03F},
                           {-.157F, .119F, .157F, hind ? -.089F : .047F},
                           {.04F, .149F, .223F},
                           {.188F, .124F, .188F, .026F},
                           {.302F, .066F, .092F, .036F}},
                          bay);
                mesh.loft({},
                          {{-.925F, .058F, .067F, -.01F},
                           {-.881F, .048F, .057F, .005F},
                           {-.803F, .065F, .068F, .035F},
                           {-.73F, .046F, .047F, .038F},
                           {-.566F, .047F, .049F, joint},
                           {-.495F, .056F, .058F, joint}},
                          tack, 10);
                mesh.loft({},
                          {{-1, .081F, .098F, -.044F},
                           {-.968F, .08F, .094F, -.04F},
                           {-.902F, .061F, .073F, -.013F}},
                          black, 10);
                auto const leg =
                    part(std::string{side < 0 ? "Left" : "Right"} + (end < 0 ? "Fore" : "Hind"),
                         {side * .205F, 1, end * .57F}, trunk);
                auto const rotation = glm::angleAxis(side * end * .39F, V{1, 0, 0});
                trot.channels.push_back(
                    {.node = leg,
                     .path = scene::AnimationChannel::Path::Rotation,
                     .times = {0, .5F, 1},
                     .values = std::vector{rotation, glm::inverse(rotation), rotation}});
            }
        return {std::move(meshes), std::move(nodes), {std::move(trot)}};
    }
    unsigned face = 0;
    if (auto const slash = role.find('/'); slash != role.npos) {
        auto const suffix = role.substr(slash + 1);
        auto const last = suffix.data() + suffix.size();
        auto const result = std::from_chars(suffix.data(), last, face);
        if (result.ec != std::errc{} || result.ptr != last || face >= 2 * portraits_per_gender)
            throw Error("unknown resident face {}", suffix);
        role = role.substr(0, slash);
    }
    auto const it = std::ranges::find(styles, role, &Outfit::name);
    if (it == std::end(styles))
        throw Error("unknown resident outfit {}", role);
    auto const &o = *it;
    auto const portrait = scene::ModelDefinition::load_from_gltf(
        asset_root / "models/characters/residents" / (std::to_string(face) + ".glb"));
    auto const hands = scene::ModelDefinition::load_from_gltf(
        asset_root / "models/characters/residents/hands.glb");
    bool const female = face >= portraits_per_gender;
    bool const apron = role == "baker" || role == "smith";
    bool const hood = o.hat == Hat::Hood;
    float const build = female ? .915F : role == "smith" || role == "porter" ? 1.07F : 1.F;
    constexpr V hide{.45F, .31F, .21F}, iron{.81F, .74F, .64F};
    auto const dye = glm::mix(o.cloth, V{.14F, .12F, .093F}, .24F);
    auto const trim = glm::mix(o.trim, dye, .38F);

    // The last row of the shared atlas holds linen, leather and metal.
    enum class Surface { Linen, Hide, Metal, Skin };

    auto map_surface = [&](Surface surface, float width = 1.F, float height = 1.F) {
        for (auto &vertex : std::span{mesh.vertices}.subspan(mapped))
            vertex.uv = (glm::vec2{static_cast<float>(surface) + .5F, 3.5F} +
                         (vertex.uv - .5F) * glm::vec2{width, height} * .9375F) /
                        4.F;
        mapped = mesh.vertices.size();
    };
    // The shoulders slope towards the armholes. The cloth falls clear of the rib cage
    // and gathers above the belt rather than following the waist all the way down.
    float const shoulder_width = female ? .178F : .193F * build;
    float const chest = female ? .168F : .188F * build;
    float const waist = female ? .137F : .156F * build;
    float const front = female ? .144F : .132F;
    drape(mesh,
          {{.035F, waist, .108F},
           {.104F, waist, .106F, 0, 0, .004F, 0, .48F},
           {.131F, waist + .002F, .113F, 0, 0, .006F, .006F, .62F},
           {.145F, waist + .02F, .129F, -.003F, 0, .009F, .008F, .86F},
           {.164F, waist + .018F, .128F, -.003F, 0, .012F, .014F},
           {.179F, waist + .011F, .121F, 0, 0, .011F, .019F, .81F},
           {.193F, waist + .014F, .124F, 0, 0, .009F, .022F},
           {.22F, waist + .009F, .118F, 0, 0, .011F, .01F},
           {.245F, waist + .006F, .112F, .002F, 0, .008F, -.006F, .88F},
           {.267F, waist + .012F, .118F, 0, 0, .007F, -.012F},
           {.32F, chest - .013F, .118F, -.003F, 0, .005F, -.015F},
           {.371F, chest - .003F, front, -.009F, 0, .004F, -.007F},
           {.412F, chest, front, -.009F, 0, .003F, .002F},
           {.464F, shoulder_width + .009F, .119F, -.003F, 0, .003F, .005F},
           {.49F, shoulder_width + .008F, .109F, 0, 0, .004F, .004F},
           {.515F, shoulder_width - .009F, .101F, .001F, 0, .003F},
           {.546F, .135F, .084F, .004F, 0, .004F},
           {.569F, .087F, .077F, .003F}},
          dye, 48, .26F);
    map_surface(Surface::Linen);
    // A folded collar. The opening drops below the throat and sits higher at the nape.
    auto const collar = hood ? dye : glm::mix(dye, trim, apron ? .18F : .39F);
    drape(mesh,
          {{.517F, .136F, .114F, -.009F, 0, .003F, .008F, .59F},
           {.523F, .139F, .118F, -.01F, 0, .004F, .009F},
           {.535F, .131F, .113F, -.008F, 0, .005F, .012F, .92F},
           {.552F, .119F, .11F, -.006F, 0, .003F, .014F, .7F},
           {.562F, .124F, .113F, -.005F, 0, .004F, .015F},
           {.575F, .11F, .107F, -.003F, 0, .003F, .011F},
           {.582F, .098F, .095F, -.002F, 0, .003F, .008F, .76F},
           {.598F, .094F, .091F, 0, 0, .002F, -.002F},
           {.602F, .089F, .086F, 0, 0, .002F, -.003F},
           {.604F, .052F, .057F, 0, 0, 0, 0, .57F}},
          collar, 40, .31F);
    for (auto &v : std::span{mesh.vertices}.subspan(mapped)) {
        auto &p = v.position;
        float const dip = std::max(-p.z, 0.F);
        float const slope = apron ? 1.2F : 2.2F;
        p.y -= slope * dip * dip;
        v.normal = glm::normalize(v.normal - V{0, 0, 2 * slope * dip * v.normal.y});
    }
    map_surface(Surface::Linen, .72F, .17F);
    if (apron) {
        drape(mesh,
              {{.065F, .131F, .029F, -.109F, 0, 0, 0, .69F},
               {.099F, .122F, .028F, -.095F, 0, 0, 0, .54F},
               {.131F, .139F, .038F, -.10F},
               {.189F, .133F, .043F, -.114F, 0, .004F},
               {.255F, .12F, .04F, -.105F, 0, .002F, .008F, .84F},
               {.32F, .104F, .044F, -.104F, 0, .003F, .009F},
               {.412F, .099F, .042F, -front + .021F},
               {.45F, .103F, .044F, -front + .023F, 0, 0, .003F, .78F},
               {.462F, .103F, .044F, -front + .022F, 0, 0, .002F}},
              role == "smith" ? hide : linen, 24);
        map_surface(role == "smith" ? Surface::Hide : Surface::Linen, .58F, .53F);
    }
    else {
        // Bind the slit with two strips of darker cloth and lace through brass eyelets.
        for (float side : {-1.F, 1.F}) {
            float const end = -front - .019F;
            mesh.loft({},
                      {{.385F, .008F, .005F, end, side * .008F},
                       {.413F, .011F, .006F, end, side * .014F},
                       {.466F, .013F, .006F, -.13F, side * .022F},
                       {.51F, .015F, .008F, -.113F, side * .035F}},
                      collar * .59F, 12);
            map_surface(Surface::Linen, .05F, .19F);
            for (int i = 0; i < 4; ++i) {
                float const w = .029F - .005F * i, y = .493F - .026F * i;
                float const z = glm::mix(-.125F, end - .005F, i / 3.F);
                mesh.oval({side * w, y, z}, {.0046F, .0046F, .0025F}, brass, {1, 0, 0, 0}, 8);
                map_surface(Surface::Metal, .015F, .015F);
                if (i < 3) {
                    mesh.rod({side * w, y, z - .002F}, {-side * (w - .005F), y - .026F, z - .012F},
                             .0017F, linen * .72F);
                    map_surface(Surface::Linen, .02F, .07F);
                }
            }
        }
    }
    // Smooth cowhide at the waist, edged in darker leather. Let the free end
    // follow the cloth instead of hanging straight through the pouch.
    auto const belt = waist + .021F;
    mesh.loft({},
              {{.083F, belt, .143F},
               {.087F, belt + .002F, .146F},
               {.126F, belt + .001F, .146F},
               {.13F, belt, .143F}},
              hide * .73F, 36);
    for (float y : {.087F, .125F})
        mesh.loft({},
                  {{y - .002F, belt + .001F, .146F},
                   {y, belt + .003F, .148F},
                   {y + .002F, belt + .002F, .147F}},
                  hide * .42F, 36);
    mesh.loft({},
              {{-.067F, .007F, .005F, -.18F, .075F},
               {-.055F, .018F, .005F, -.181F, .071F},
               {.008F, .018F, .005F, -.159F, .058F},
               {.058F, .018F, .006F, -.146F, .05F},
               {.095F, .018F, .006F, -.147F, .044F},
               {.11F, .014F, .007F, -.144F, .039F}},
              hide * .64F, 16);
    mesh.loft({-.056F, 0, -.139F}, {{.079F, .008F, .009F}, {.133F, .008F, .009F}}, hide * .58F, 12);
    map_surface(Surface::Hide, 1, .12F);
    for (float sign : {-1.F, 1.F}) {
        mesh.rod({-.029F, .106F + .019F * sign, -.151F}, {.029F, .106F + .019F * sign, -.151F},
                 .0035F, brass);
        mesh.rod({.029F * sign, .087F, -.151F}, {.029F * sign, .125F, -.151F}, .0035F, brass);
    }
    mesh.rod({-.03F, .106F, -.154F}, {.006F, .106F, -.154F}, .0026F, brass);
    for (int i = 0; i < 4; ++i) {
        float const x = -.078F - .017F * i;
        mesh.oval({x, .106F, -.147F * std::sqrt(1 - x * x / (belt * belt))}, V{.0033F}, leather);
    }
    map_surface(Surface::Metal, .06F, .06F);
    if (!apron) {
        V const pouch{belt * .74F, .035F, -.118F};
        mesh.loft(pouch,
                  {{-.071F, .033F, .021F},
                   {-.063F, .053F, .041F},
                   {-.044F, .059F, .045F},
                   {.012F, .057F, .041F},
                   {.041F, .049F, .034F},
                   {.065F, .045F, .018F, .014F}},
                  hide * .77F, 20);
        mesh.loft(pouch,
                  {{-.018F, .024F, .006F, -.046F},
                   {-.011F, .045F, .01F, -.042F},
                   {.021F, .056F, .017F, -.031F},
                   {.044F, .056F, .021F, -.023F},
                   {.059F, .052F, .029F, -.003F},
                   {.065F, .046F, .016F, .008F}},
                  hide, 20);
        mesh.loft(pouch,
                  {{-.047F, .005F, .005F, -.048F},
                   {-.039F, .011F, .004F, -.049F},
                   {.036F, .011F, .005F, -.05F},
                   {.058F, .01F, .004F, -.025F}},
                  hide * .57F, 12);
        map_surface(Surface::Hide, .36F, .24F);
        mesh.oval(pouch + V{0, -.008F, -.056F}, {.006F, .006F, .004F}, brass);
        map_surface(Surface::Metal, .01F, .01F);
    }
    if (o.pack) {
        mesh.loft({},
                  {{.136F, .118F, .067F, .173F},
                   {.155F, .146F, .089F, .173F},
                   {.219F, .158F, .098F, .177F},
                   {.372F, .156F, .092F, .174F},
                   {.414F, .138F, .086F, .17F},
                   {.452F, .121F, .067F, .167F}},
                  hide * .71F, 24);
        mesh.loft({},
                  {{.254F, .085F, .026F, .254F},
                   {.275F, .129F, .052F, .233F},
                   {.392F, .15F, .068F, .215F},
                   {.429F, .148F, .073F, .198F},
                   {.453F, .106F, .067F, .177F}},
                  hide, 24);
        map_surface(Surface::Hide, .83F, .49F);
        // Rolled blanket, folded selvage and the two straps cinching it to the pack.
        auto const cross = glm::angleAxis(glm::half_pi<float>(), V{0, 0, 1});
        mesh.loft({0, .47F, .184F},
                  {{-.202F, .055F, .055F},
                   {-.189F, .069F, .07F},
                   {-.153F, .071F, .071F},
                   {-.118F, .065F, .064F},
                   {0, .071F, .074F},
                   {.114F, .065F, .064F},
                   {.16F, .071F, .071F},
                   {.197F, .068F, .068F},
                   {.202F, .06F, .061F}},
                  trim * .72F, 24, cross);
        map_surface(Surface::Linen, .65F, .69F);
        for (float sign : {-1.F, 1.F}) {
            for (float radius : {.022F, .042F})
                mesh.loft({sign * (.206F - .08F * radius), .47F, .184F},
                          {{-.002F, radius, radius}, {.002F, radius, radius}},
                          trim * (radius > .03F ? .49F : .66F), 16, cross);
            map_surface(Surface::Linen, .19F, .18F);
            mesh.loft({sign * .12F, .47F, .184F}, {{-.014F, .068F, .068F}, {.014F, .068F, .068F}},
                      hide * .68F, 20, cross);
            map_surface(Surface::Hide, .56F, .13F);
            mesh.loft({sign * .075F, 0, 0},
                      {{.178F, .008F, .005F, .253F},
                       {.196F, .016F, .007F, .262F},
                       {.31F, .016F, .01F, .275F},
                       {.425F, .016F, .008F, .261F},
                       {.47F, .014F, .007F, .222F}},
                      hide * .48F, 12);
            map_surface(Surface::Hide, .14F, .41F);
            mesh.oval({sign * .075F, .247F, .28F}, V{.006F}, brass);
            map_surface(Surface::Metal, .02F, .02F);
        }
    }
    if (o.pack || apron) {
        for (float side : {-1.F, 1.F}) {
            float const chest_z = -front - (apron ? .016F : .002F);
            mesh.loft({},
                      {{.112F, .016F, .007F, -.091F, side * .117F},
                       {.221F, .016F, .007F, -.099F, side * .114F},
                       {.316F, .016F, .007F, -.111F, side * .09F},
                       {.409F, .016F, .008F, chest_z, side * .078F},
                       {.455F, .016F, .009F, chest_z, side * .082F},
                       {.499F, .017F, .009F, -.099F, side * .112F},
                       {.52F, .018F, .011F, -.073F, side * .127F},
                       {.54F, .018F, .019F, -.042F, side * .124F},
                       {.552F, .018F, .034F, 0, side * .115F}},
                      hide * .73F, 12);
            mesh.loft({},
                      {{.3F, .017F, .008F, o.pack ? .187F : .098F, side * .12F},
                       {.479F, .017F, .008F, .099F, side * .11F},
                       {.53F, .018F, .017F, .061F, side * .119F},
                       {.552F, .018F, .034F, 0, side * .115F}},
                      hide * .7F, 12);
            map_surface(Surface::Hide, .12F, .68F);
            mesh.oval({side * .08F, .435F, chest_z - .009F}, {.006F, .006F, .004F}, brass);
            map_surface(Surface::Metal, .02F, .02F);
        }
    }
    auto const hips = nodes.size();
    nodes.push_back({.name = "Hips", .transform = {.translation = {0, .91F, 0}}});
    auto const torso = part("Torso", {}, hips);
    mesh.vertices.assign_range(portrait.vertices(0));
    mesh.indices.assign_range(portrait.indices(0));
    // Tuck the lower neck inside the collar when the head nods.
    for (auto &vertex : mesh.vertices) {
        auto &p = vertex.position;
        float const tuck = glm::smoothstep(.132F, .197F, -p.y);
        if (p.z < 0)
            p.z *= 1 - .42F * tuck;
    }
    mapped = mesh.vertices.size();
    if (hood) {
        mesh.loft({},
                  {{-.22F, .17F, .092F, .06F},
                   {-.084F, .121F, .095F, .066F},
                   {.068F, .116F, .11F, .047F},
                   {.142F, .095F, .103F, .031F},
                   {.168F, .05F, .074F, .031F}},
                  dye, 20);
        mesh.loft({},
                  {{.081F, .111F, .145F, -.012F},
                   {.092F, .119F, .152F, -.007F, 0, .003F},
                   {.101F, .116F, .147F, -.003F},
                   {.132F, .101F, .126F, .012F, -.006F, .004F},
                   {.162F, .075F, .092F, .031F, -.013F, .003F},
                   {.179F, .032F, .047F, .044F, -.016F}},
                  dye, 24);
        for (auto &v : std::span{mesh.vertices}.subspan(mapped)) {
            auto &p = v.position;
            p.y -= 1.65F * p.x * p.x;
            v.normal = glm::normalize(v.normal + V{3.3F * p.x * v.normal.y, 0, 0});
        }
        for (float side : {-1.F, 1.F})
            mesh.loft({.105F * side, 0, 0},
                      {{-.22F, .063F, .096F, .01F, side * .026F, .006F},
                       {-.184F, .053F, .113F, .002F, side * .017F, .008F},
                       {-.152F, .044F, .107F, .004F, 0, .006F},
                       {-.135F, .051F, .108F, .012F, 0, .004F},
                       {-.084F, .039F, .102F, -.014F, -side * .005F, .006F},
                       {-.034F, .028F, .112F, -.015F, 0, .004F},
                       {.021F, .025F, .121F, -.012F, -side * .006F, .003F},
                       {.064F, .031F, .124F, -.017F, -side * .017F},
                       {.105F, .031F, .11F, -.016F, -side * .031F}},
                      dye, 16);
        map_surface(Surface::Linen);
    }
    else if (o.hat == Hat::Straw) {
        mesh.loft({},
                  {{.055F, .242F, .247F},
                   {.063F, .244F, .25F},
                   {.105F, .121F, .138F},
                   {.172F, .105F, .11F},
                   {.189F, .078F, .081F}},
                  V{.65F, .43F, .16F}, 32);
        map_surface(Surface::Linen);
        mesh.loft({}, {{.103F, .132F, .145F}, {.125F, .121F, .133F}}, hide, 24);
        map_surface(Surface::Hide, .94F, .04F);
    }
    else if (o.hat == Hat::Turban) {
        auto const wrap = glm::mix(dye, trim, .39F);
        mesh.loft({},
                  {{.053F, .111F, .132F},
                   {.109F, .12F, .136F},
                   {.144F, .102F, .12F, .014F, .005F, .004F},
                   {.169F, .064F, .083F, .024F, .009F, .005F},
                   {.176F, .037F, .049F, .038F, .015F}},
                  wrap, 32);
        // Overlapping turns of cloth cross above the brow.
        for (int i = 0; i < 4; ++i) {
            auto const r = .132F - i * .004F;
            mesh.loft({0, .073F + i * .019F, .007F},
                      {{-.017F, r - .012F, r + .004F},
                       {-.014F, r, r + .017F},
                       {-.008F, r + .001F, r + .02F},
                       {.014F, r - .003F, r + .012F},
                       {.021F, r - .011F, r + .005F}},
                      wrap * (.79F + .07F * i), 32,
                      glm::angleAxis(i % 2 ? -.167F : .187F, V{0, 0, 1}));
        }
        map_surface(Surface::Linen, .87F, .15F);
    }
    else if (o.hat == Hat::Cap) {
        // A soft gathered crown over a turned-up band.
        mesh.loft({0, .078F, .006F},
                  {{-.02F, .104F, .116F},
                   {.011F, .114F, .131F, .002F, 0, .005F},
                   {.028F, .133F, .146F, .011F, .007F, .009F},
                   {.054F, .131F, .14F, .021F, .013F, .007F},
                   {.078F, .102F, .115F, .031F, .019F, .006F},
                   {.094F, .056F, .071F, .039F, .024F, .003F},
                   {.099F, .023F, .029F, .043F, .026F}},
                  glm::mix(dye, trim, .33F), 40, glm::angleAxis(-.14F, V{0, 0, 1}));
        mesh.loft({0, .066F, .004F},
                  {{-.015F, .108F, .119F},
                   {-.011F, .116F, .13F},
                   {.012F, .12F, .135F},
                   {.015F, .118F, .134F},
                   {.021F, .122F, .135F}},
                  dye * .86F, 32, glm::angleAxis(.063F, V{0, 0, 1}));
        map_surface(Surface::Linen, .91F, .17F);
    }
    else if (o.hat == Hat::Helmet) {
        mesh.loft({},
                  {{.055F, .11F, .121F},
                   {.087F, .118F, .13F},
                   {.135F, .11F, .119F, .013F},
                   {.17F, .075F, .09F, .025F},
                   {.185F, .033F, .045F, .032F}},
                  iron, 24);
        mesh.loft({},
                  {{.048F, .147F, .166F},
                   {.054F, .149F, .167F},
                   {.078F, .121F, .137F},
                   {.094F, .12F, .134F}},
                  iron * .58F, 32);
        for (int i = 0; i < 12; ++i) {
            auto const a = glm::two_pi<float>() * i / 12;
            mesh.oval({.12F * std::sin(a), .086F, .135F * std::cos(a)}, V{.004F}, brass);
        }
        map_surface(Surface::Metal);
    }
    auto const head = part("Head", {0, 0.74F, 0}, torso);
    nodes.push_back(
        {.name = "Eyes", .parent_index = head, .transform = {.translation = {0, 0.022F, -0.126F}}});
    using enum scene::AnimationChannel::Path;
    auto const pitch = [](float a) { return glm::angleAxis(a, V{1, 0, 0}); };
    // 1.4 m stride at 1.75 m/s. During stance the planted sole moves back 8.75 cm per sample.
    // Local thigh, knee and ankle angles for 41 cm thighs, 38 cm shins and 12 cm ankle height.
    constexpr V stride[]{{.487F, -.138F, -.130F}, {.553F, -.453F, -.025F}, {.445F, -.450F, .004F},
                         {.288F, -.364F, .076F},  {.119F, -.247F, .128F},  {-.002F, -.228F, .230F},
                         {-.045F, -.368F, .377F}, {-.030F, -.606F, .456F}, {.045F, -.901F, .346F},
                         {.079F, -1.058F, .269F}, {.239F, -1.206F, .247F}, {.417F, -1.224F, .297F},
                         {.570F, -1.037F, .187F}, {.575F, -.620F, -.029F}, {.584F, -.351F, -.103F},
                         {.582F, -.236F, -.071F}};
    constexpr float lift[]{.855F, .854F, .871F, .894F, .905F, .902F, .886F, .869F};
    scene::AnimationClip walk{.name = "Walk", .channels = {}};
    auto cycle = [&](std::size_t node, scene::AnimationChannel::Path path, auto sample) {
        std::vector<float> times;
        std::vector<decltype(sample(0))> values;
        for (std::size_t i = 0; i <= std::size(stride); ++i) {
            times.push_back(i * .05F);
            values.push_back(sample(i % std::size(stride)));
        }
        walk.channels.push_back(
            {.node = node, .path = path, .times = std::move(times), .values = std::move(values)});
    };
    auto const phase = [&](std::size_t i) { return glm::two_pi<float>() * i / std::size(stride); };
    cycle(hips, Translation, [&](std::size_t i) { return V{0, lift[i % std::size(lift)], 0}; });
    cycle(torso, Rotation, [&](std::size_t i) {
        return glm::quat{V{-.06F, -.074F * std::cos(phase(i)), -.04F * std::sin(phase(i))}};
    });
    cycle(head, Rotation, [&](std::size_t i) {
        return glm::quat{V{.055F, .06F * std::cos(phase(i)), .03F * std::sin(phase(i))}};
    });
    scene::AnimationClip work{.name = "Work",
                              .channels = {{.node = hips,
                                            .path = Translation,
                                            .times = {0, .15F, .3F, .45F},
                                            .values = std::vector{V{0, .91F, 0}, V{0, .89F, 0},
                                                                  V{0, .83F, 0}, V{0, .737F, 0}}}}};
    auto bend = [&](std::size_t node, float angle) {
        work.channels.push_back(
            {.node = node,
             .path = Rotation,
             .times = {0, .45F},
             .values = std::vector{nodes[node].transform.rotation, pitch(angle)}});
    };
    bend(torso, -.76F);
    bend(head, .24F);
    scene::AnimationClip greet{.name = "Greet", .channels = {}};
    for (float side : {-1.F, 1.F}) {
        float const sleeve = female ? .91F : 1.F;
        drape(mesh,
              {{-.362F, .049F, .052F, .01F, 0, .002F, 0, .58F},
               {-.346F, .058F, .057F, .013F, 0, .003F, 0, .73F},
               {-.332F, .063F, .061F, .014F, 0, .004F, .006F},
               {-.315F, .061F, .064F, .017F, 0, .006F, .01F, .9F},
               {-.298F, .056F, .059F, .022F, 0, .004F, .006F, .57F},
               {-.29F, .061F, .063F, .023F, 0, .006F, .007F},
               {-.272F, .063F, .067F, .021F, 0, .005F, .012F},
               {-.259F, .058F, .064F, .02F, 0, .003F, .016F, .74F},
               {-.244F, .063F, .068F, .018F, 0, .004F, .02F},
               {-.207F, .063F, .071F, .01F, 0, .004F, .009F},
               {-.16F, .065F, .073F, .006F, 0, .004F, -.013F, .92F},
               {-.137F, .067F, .074F, .004F, 0, .006F, -.019F},
               {-.109F, .064F, .072F, .004F, 0, .004F, -.01F, .85F},
               {-.07F, .067F, .079F, .003F, -.003F * side, .005F},
               {-.031F, .073F, .084F, 0, -.007F * side, .004F},
               {.008F, .071F, .08F, 0, -.015F * side, .003F},
               {.038F, .058F, .065F, 0, -.027F * side, .003F},
               {.057F, .04F, .048F, 0, -.038F * side, .002F},
               {.066F, .012F, .019F, 0, -.046F * side}},
              dye, 28, .37F * side);
        for (auto &v : std::span{mesh.vertices}.subspan(mapped)) {
            v.position.x *= sleeve;
            v.position.z *= sleeve;
            v.normal = glm::normalize(v.normal * V{1, sleeve, 1});
        }
        map_surface(Surface::Linen, .48F, .61F);
        auto const arm =
            part(side > 0 ? "upperarm_r" : "upperarm_l", {shoulder_width * side, .463F, 0}, torso);
        auto const shoulder = [&](float angle) {
            return glm::angleAxis(.123F * side, V{0, 0, 1}) * pitch(angle);
        };
        nodes[arm].transform.rotation = shoulder(-.06F + .035F * side);
        bool const bracer = o.pack || role == "smith" || role == "miner";
        drape(mesh,
              {{-.561F, .039F, .044F, -.012F, 0, .001F, 0, .55F},
               {-.548F, .034F, .038F, -.012F},
               {-.503F, .039F, .044F, -.008F, 0, .001F, .002F, .9F},
               {-.49F, .043F, .048F, -.006F, 0, .003F, .004F},
               {-.473F, .045F, .049F, -.005F, 0, .004F, .007F},
               {-.461F, .041F, .045F, -.004F, 0, .003F, .009F, .7F},
               {-.448F, .05F, .055F, -.002F, 0, .004F, .006F},
               {-.393F, .053F, .056F, .002F, 0, .005F, -.011F},
               {-.374F, .052F, .053F, .005F, 0, .003F, -.007F, .57F},
               {-.353F, .059F, .063F, .011F, 0, .005F, -.006F},
               {-.332F, .061F, .063F, .013F, 0, .003F, .004F, .77F},
               {-.309F, .053F, .056F, .014F, 0, .003F, .004F},
               {-.29F, .041F, .042F, .016F}},
              bracer ? dye * .78F : glm::mix(dye, trim, .26F), 28, -.22F * side);
        map_surface(Surface::Linen, .41F, .45F);
        if (bracer) {
            mesh.loft({},
                      {{-.567F, .037F, .042F, -.013F},
                       {-.56F, .041F, .046F, -.012F},
                       {-.505F, .045F, .05F, -.007F},
                       {-.432F, .061F, .063F, 0},
                       {-.39F, .064F, .069F, .004F}},
                      hide * .85F, 20);
            map_surface(Surface::Hide, .42F, .28F);
            for (float y : {-.533F, -.413F}) {
                auto const r = y < -.5F ? .045F : .066F;
                mesh.loft({0, y, y < -.5F ? -.011F : .001F},
                          {{-.012F, r - .003F, r + .001F},
                           {-.009F, r, r + .005F},
                           {.007F, r + .001F, r + .006F},
                           {.01F, r, r + .005F}},
                          hide * .49F, 20, glm::angleAxis(.116F * side, V{0, 0, 1}));
                map_surface(Surface::Hide, .46F, .042F);
                mesh.oval({r * side * .86F, y + .01F, -.035F}, {.005F, .005F, .005F}, brass);
                map_surface(Surface::Metal, .02F, .02F);
            }
        }
        else {
            mesh.loft({},
                      {{-.567F, .038F, .042F, -.012F},
                       {-.56F, .041F, .045F, -.012F},
                       {-.537F, .04F, .044F, -.011F},
                       {-.533F, .038F, .041F, -.011F}},
                      collar, 20);
            map_surface(Surface::Linen, .32F, .05F);
            mesh.oval({side * .032F, -.552F, -.036F}, V{.005F}, brass);
            map_surface(Surface::Metal, .02F, .02F);
        }
        auto const elbow =
            part(side > 0 ? "lowerarm_r" : "lowerarm_l", {0, -.338F, 0}, arm, -.338F);
        nodes[elbow].transform.rotation = pitch(.31F - .04F * side);
        // Turn the relaxed palm towards the thigh. Mirror the winding for the left hand.
        auto const rest =
            glm::angleAxis(.245F * side, V{0, 1, 0}) * glm::angleAxis(-.07F * side, V{0, 0, 1});
        auto hand_mesh = [&](unsigned pose) {
            mesh.vertices.assign_range(hands.vertices(pose));
            mesh.indices.assign_range(hands.indices(pose));
            for (auto &v : mesh.vertices) {
                v.position.y += .541F;
                v.position.x *= side;
                v.normal.x *= side;
                if (pose == 0) {
                    v.position *= female ? .91F : 1.F;
                    v.position = rest * v.position;
                    v.normal = rest * v.normal;
                }
                v.uv = (v.uv + glm::vec2{face % 3, face / 3}) / glm::vec2{3, 4};
            }
            if (side < 0)
                for (std::size_t i = 0; i < mesh.indices.size(); i += 3)
                    std::swap(mesh.indices[i], mesh.indices[i + 1]);
            map_surface(Surface::Skin);
        };
        hand_mesh(0);
        auto const hand = part(side > 0 ? "hand_r" : "hand_l", {0, -.203F, 0}, elbow);
        cycle(arm, Rotation,
              [&](std::size_t i) { return shoulder(-.06F - .26F * side * std::cos(phase(i))); });
        cycle(elbow, Rotation,
              [&](std::size_t i) { return pitch(.31F - .12F * side * std::cos(phase(i) - .35F)); });
        bend(arm, .91F);
        bend(elbow, .53F);
        if (side > 0) {
            // The wrist rotates both poses about the cuff. Only the empty hand
            // relaxes; a held shaft keeps the same diameter for every body type.
            hand_mesh(1);
            nodes[hand].alternate_mesh_index = meshes.size();
            meshes.emplace_back(std::move(mesh.vertices), std::move(mesh.indices));
            mesh = {};
            mapped = 0;
            nodes.push_back(
                {.name = "RightHandGrip",
                 .parent_index = hand,
                 .transform = {.translation = {0, -.069F, 0}, .rotation = pitch(-1.15F)}});
            greet.channels.push_back(
                {.node = arm,
                 .path = Rotation,
                 .times = {0, .2F, .47F, 1.23F, 1.6F, 1.8F},
                 .values = std::vector{shoulder(-.025F), shoulder(.26F), shoulder(1.03F),
                                       shoulder(.98F), shoulder(.18F), shoulder(-.025F)}});
            greet.channels.push_back(
                {.node = elbow,
                 .path = Rotation,
                 .times = {0, .24F, .52F, .74F, .96F, 1.18F, 1.57F, 1.8F},
                 .values = std::vector{pitch(.27F), pitch(.85F), glm::quat{V{1.58F, -.35F, 0}},
                                       glm::quat{V{1.66F, .24F, 0}}, glm::quat{V{1.61F, -.32F, 0}},
                                       glm::quat{V{1.55F, .18F, 0}}, pitch(.69F), pitch(.27F)}});
        }
        auto const pants = glm::mix(V{.065F, .05F, .04F}, dye, .17F);
        drape(mesh,
              {{-.433F, .058F, .061F, -.014F, -side * .012F},
               {-.409F, .063F, .072F, -.016F, -side * .012F, .003F},
               {-.383F, .065F, .074F, -.015F, -side * .012F, .004F, .005F},
               {-.37F, .063F, .071F, -.014F, -side * .012F, .004F, .009F, .73F},
               {-.353F, .068F, .077F, -.011F, -side * .012F, .004F, .014F},
               {-.332F, .067F, .075F, -.009F, -side * .012F, .003F, .012F, .84F},
               {-.309F, .069F, .079F, -.007F, -side * .012F, .004F, .008F},
               {-.27F, .071F, .081F, -.004F, -side * .011F, .002F},
               {-.191F, .077F, .093F, 0, -side * .009F, .004F, 0, .89F},
               {-.125F, .082F, .1F, 0, -side * .007F, .006F, 0, .75F},
               {-.036F, .084F, .1F, 0, -side * .008F, .004F, 0, .62F}},
              pants, 24, -.26F * side);
        mesh.oval({-side * .012F, -.411F, -.014F}, {.063F, .081F, .071F}, pants, {1, 0, 0, 0}, 16);
        map_surface(Surface::Linen, .55F, .75F);
        auto const leg = part(side > 0 ? "thigh_r" : "thigh_l", {.096F * side, 0, 0}, hips);
        drape(mesh,
              {{-.588F, .048F, .056F, .009F, -side * .008F, 0, 0, .65F},
               {-.535F, .062F, .068F, .01F, -side * .009F, .003F, 0, .62F},
               {-.512F, .072F, .079F, .008F, -side * .01F, .006F, .006F},
               {-.497F, .074F, .078F, .009F, -side * .01F, .006F, .009F},
               {-.479F, .064F, .07F, .006F, -side * .012F, .004F, .007F, .71F},
               {-.461F, .069F, .075F, -.003F, -side * .012F, .004F, .007F},
               {-.448F, .064F, .072F, -.009F, -side * .012F, .005F, .008F, .86F},
               {-.42F, .064F, .074F, -.013F, -side * .012F, .003F},
               {-.398F, .061F, .069F, -.016F, -side * .012F}},
              pants, 24, .24F * side);
        map_surface(Surface::Linen, .54F, .35F);
        ProfileMesh shoe;
        leather_boot(mesh, {0, -.91F, 0}, .86F, &shoe);
        map_surface(Surface::Hide, .55F, .49F);
        auto const knee = part(side > 0 ? "calf_r" : "calf_l", {0, -.41F, 0}, leg, -.41F);
        mesh = std::move(shoe);
        map_surface(Surface::Hide, .55F, .49F);
        auto const ankle = part(side > 0 ? "foot_r" : "foot_l", {0, -.38F, 0}, knee, -.79F);
        int joint = 0;
        for (auto node : {leg, knee, ankle}) {
            cycle(node, Rotation, [&](std::size_t i) {
                auto const step = side > 0 ? i : (i + std::size(lift)) % std::size(stride);
                return pitch(stride[step][joint]);
            });
            ++joint;
        }
        bend(leg, .65F);
        bend(knee, -1.36F);
        bend(ankle, .71F);
    }
    // Keep the hem over the legs when the upper body bends. It opens with each stride.
    float const hem = o.robe ? (role == "elder" ? -.602F : -.549F) : (hood ? -.192F : -.156F);
    float const width = o.robe ? .268F : .211F;
    float const depth = o.robe ? .25F : .176F;
    float const fold = o.robe ? .029F : .012F;
    float const welt = o.robe ? .019F : .012F;
    float const hip = female ? .191F : .181F * build;
    drape(mesh,
          {{hem, width - .002F, depth - .002F, 0, 0, fold, .012F, .48F},
           {hem + .004F, width, depth, 0, 0, fold, .012F, .74F, 1},
           {hem + welt, width - .003F, depth - .003F, 0, 0, fold, .012F, .88F, 1},
           {hem + welt + .004F, width - .004F, depth - .004F, 0, 0, fold, .012F, .68F},
           {hem + welt + .011F, width - .005F, depth - .005F, 0, 0, fold, .012F, .94F, .4F},
           {hem + welt + .016F, width - .006F, depth - .005F, 0, 0, fold, .012F, .9F},
           {hem * .67F, width - .019F, depth - .019F, 0, 0, fold * .92F, .008F, .96F},
           {hem * .4F, hip + .024F, o.robe ? .184F : .147F, 0, 0, fold * .66F, -.007F},
           {hem * .2F, hip + .009F, .143F, 0, 0, .014F, .005F, .95F},
           {.022F, hip, .133F, 0, 0, .012F, .004F},
           {.063F, waist + .015F, .113F, 0, 0, .009F, .003F, .8F},
           {.09F, waist + .004F, .093F, 0, 0, .006F, 0, .51F},
           {.12F, waist, .099F}},
          dye, 48, .217F, glm::mix(dye, trim, .77F));
    map_surface(Surface::Linen, 1, o.robe ? .86F : .44F);
    // The moving hem can be seen from below. Its reverse shares the same weave.
    auto const lining = static_cast<std::uint32_t>(mesh.vertices.size());
    mesh.vertices.reserve(2 * lining);
    for (std::uint32_t i = 0; i < lining; ++i) {
        auto v = mesh.vertices[i];
        v.position.x *= .988F;
        v.position.z *= .988F;
        v.normal = -v.normal;
        v.color *= .36F;
        mesh.vertices.push_back(v);
    }
    auto const outer = mesh.indices.size();
    mesh.indices.reserve(2 * outer);
    for (std::size_t i = 0; i < outer; i += 3)
        mesh.indices.insert(
            mesh.indices.end(),
            {lining + mesh.indices[i], lining + mesh.indices[i + 2], lining + mesh.indices[i + 1]});
    mapped = mesh.vertices.size();
    if (apron) {
        float const end = role == "smith" ? -.298F : -.44F;
        drape(mesh,
              {{end, .137F, .034F, end * .22F - .151F, 0, .005F, .009F, .57F},
               {end + .01F, .146F, .038F, end * .22F - .15F, 0, .006F, .008F},
               {end + .021F, .148F, .04F, end * .22F - .15F, 0, .007F, .008F, .9F},
               {end * .57F, .146F, .039F, -.177F, 0, .009F, .003F},
               {-.066F, .143F, .043F, -.137F, 0, .006F, -.006F},
               {.009F, .143F, .037F, -.122F, 0, .004F, -.002F, .89F},
               {.05F, .133F, .023F, -.101F, 0, .003F, 0, .75F},
               {.108F, .114F, .021F, -.071F, 0, .002F, 0, .53F}},
              role == "smith" ? hide * .76F : linen * .86F, 36, .11F);
        map_surface(role == "smith" ? Surface::Hide : Surface::Linen, .54F, .68F);
    }
    auto const skirt = part("Hem", {}, hips);
    // Follow the bisector of the thighs. The leading knee lifts the front of a long robe.
    auto const opposite = [&](std::size_t i) { return (i + std::size(lift)) % std::size(stride); };
    auto const swing = [&](std::size_t i) { return (stride[i].x + stride[opposite(i)].x) * .5F; };
    cycle(skirt, Rotation, [&](std::size_t i) { return pitch(swing(i)); });
    // Keep the front edge tucked under the belt as the cloth swings about the hips.
    cycle(skirt, Translation, [&](std::size_t i) { return V{0, -.137F * std::sin(swing(i)), 0}; });
    bend(skirt, .46F);
    cycle(skirt, Scale, [&](std::size_t i) {
        auto const spread = std::abs(stride[i].x - stride[opposite(i)].x);
        return V{1, 1 - .07F * spread, 1 + (o.robe ? .53F : .29F) * spread};
    });
    return {std::move(meshes),
            std::move(nodes),
            {breathing_idle(torso), std::move(walk), std::move(work), std::move(greet)}};
}
} // namespace lc1
