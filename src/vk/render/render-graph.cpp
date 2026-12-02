#include "lc1/vk/render/render-graph.hpp"

#include "lc1/vk/resources/command-buffer.hpp"
#include "lc1/vk/resources/gpu-image.hpp"

#include <algorithm>
#include <format>
#include <queue>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace lc1 {

void RenderGraph::import_resource(std::string name)
{
    invalidate();
    imports_.insert(std::move(name));
}

void RenderGraph::add_pass(std::string name, std::vector<std::string> inputs,
                           std::vector<std::string> outputs,
                           std::function<void(CommandBuffer &)> record_commands)
{
    invalidate();
    passes_.push_back({std::move(name),
                       std::move(inputs),
                       std::move(outputs),
                       std::move(record_commands),
                       {},
                       {}});
}

void RenderGraph::add_in_place_pass(std::string name, std::vector<std::string> inputs,
                                    std::string previous, std::string output,
                                    std::function<void(CommandBuffer &)> record_commands)
{
    add_pass(std::move(name), std::move(inputs), {std::move(output)}, std::move(record_commands));
    passes_.back().overwrites = std::move(previous);
}

void RenderGraph::add_attachment_pass(std::string name, std::vector<std::string> inputs,
                                      std::vector<SampledAttachment> outputs,
                                      AttachmentRecorder record)
{
    invalidate();
    Pass pass{std::move(name), std::move(inputs), {}, std::move(record), {}, {}};
    for (auto &output : outputs) {
        pass.outputs.push_back(std::move(output.name));
        pass.attachments.push_back(&output.image.get());
    }
    passes_.push_back(std::move(pass));
}

std::expected<void, std::string> RenderGraph::compile()
{
    invalidate();
    if (imports_.contains(""))
        return std::unexpected("Render graph imports an empty resource name.");

    std::unordered_set<std::string> pass_names;

    struct Resource {
        std::optional<std::size_t> writer;
        std::optional<std::size_t> next_writer;
        bool has_reader = false;
    };

    std::unordered_map<std::string, Resource> resources;
    for (auto const &name : imports_)
        resources.try_emplace(name);

    for (std::size_t pass_index = 0; pass_index < passes_.size(); ++pass_index) {
        auto const &pass = passes_[pass_index];
        if (pass.name.empty())
            return std::unexpected(std::format("Render graph pass {} has no name.", pass_index));
        if (!pass_names.insert(pass.name).second)
            return std::unexpected(
                std::format("Render graph has duplicate pass name '{}'.", pass.name));
        if (std::visit([](auto const &record) { return !record; }, pass.record_commands))
            return std::unexpected(std::format("Pass '{}' has no recording callback.", pass.name));

        for (auto const &output : pass.outputs) {
            if (output.empty())
                return std::unexpected(
                    std::format("Pass '{}' declares an empty output resource.", pass.name));
            if (imports_.contains(output))
                return std::unexpected(std::format(
                    "Pass '{}' writes imported resource '{}'; use a distinct name for its new "
                    "version.",
                    pass.name, output));
            auto const [writer, inserted] =
                resources.emplace(output, Resource{.writer = pass_index, .next_writer = {}});
            if (!inserted)
                return std::unexpected(std::format(
                    "Resource '{}' has duplicate writers '{}' and '{}'; declare each output "
                    "once and use distinct names for successive resource versions.",
                    output, passes_[*writer->second.writer].name, pass.name));
        }
    }

    for (std::size_t i = 0; i < passes_.size(); ++i) {
        auto const &pass = passes_[i];
        if (!pass.overwrites)
            continue;
        auto const old = resources.find(*pass.overwrites);
        if (old == resources.end())
            return std::unexpected(std::format("Pass '{}' overwrites unknown resource '{}'.",
                                               pass.name, *pass.overwrites));
        if (old->second.writer == i)
            return std::unexpected(
                std::format("Pass '{}' must give overwritten resource '{}' a new version name.",
                            pass.name, *pass.overwrites));
        if (old->second.next_writer)
            return std::unexpected(std::format("Passes '{}' and '{}' both overwrite version '{}'.",
                                               passes_[*old->second.next_writer].name, pass.name,
                                               *pass.overwrites));
        old->second.next_writer = i;
    }

    struct Edge {
        std::size_t dependent;
        std::string_view resource;
    };

    std::vector<std::vector<Edge>> dependents(passes_.size());
    std::vector<std::size_t> in_degree(passes_.size());
    auto add_edge = [&](std::size_t before, std::size_t after, std::string_view resource) {
        auto &edges = dependents[before];
        if (!std::ranges::contains(edges, after, &Edge::dependent)) {
            edges.emplace_back(after, resource);
            ++in_degree[after];
        }
    };
    for (std::size_t i = 0; i < passes_.size(); ++i) {
        auto const &pass = passes_[i];
        if (pass.overwrites) {
            auto const &old = resources.at(*pass.overwrites);
            if (old.writer)
                add_edge(*old.writer, i, *pass.overwrites);
        }
        for (auto const &input : pass.inputs) {
            if (input.empty())
                return std::unexpected(
                    std::format("Pass '{}' declares an empty input resource.", pass.name));
            auto const found = resources.find(input);
            if (found == resources.end())
                return std::unexpected(
                    std::format("Pass '{}' reads resource '{}' with no producing pass or import.",
                                pass.name, input));
            auto &resource = found->second;
            if (resource.writer == i)
                return std::unexpected(std::format(
                    "Pass '{}' reads and writes resource '{}'; use distinct input and output "
                    "version names.",
                    pass.name, input));
            resource.has_reader = true;
            if (resource.writer)
                add_edge(*resource.writer, i, input);
            if (resource.next_writer && *resource.next_writer != i)
                add_edge(i, *resource.next_writer, input);
        }
    }

    // Among ready passes, preserve declaration order. Hash-table iteration never
    // determines the recording order, and multiple inputs from one writer form one edge.
    std::priority_queue<std::size_t, std::vector<std::size_t>, std::greater<>> ready;
    for (std::size_t pass_index = 0; pass_index < passes_.size(); ++pass_index) {
        if (in_degree[pass_index] == 0)
            ready.push(pass_index);
    }

    std::vector<ScheduledPass> order;
    order.reserve(passes_.size());
    while (!ready.empty()) {
        auto const pass_index = ready.top();
        ready.pop();
        auto &scheduled = order.emplace_back(ScheduledPass{.index = pass_index, .stores = {}});
        auto const &pass = passes_[pass_index];
        if (!pass.attachments.empty())
            for (auto const &output : pass.outputs)
                scheduled.stores.push_back(resources.at(output).has_reader
                                               ? vk::AttachmentStoreOp::eStore
                                               : vk::AttachmentStoreOp::eDontCare);
        for (auto const &edge : dependents[pass_index]) {
            if (--in_degree[edge.dependent] == 0)
                ready.push(edge.dependent);
        }
    }
    if (order.size() != passes_.size()) {
        std::string error = "Render graph has a dependency cycle; remaining pass dependencies:";
        for (std::size_t pass_index = 0; pass_index < passes_.size(); ++pass_index) {
            if (in_degree[pass_index] == 0)
                continue;
            for (auto const &edge : dependents[pass_index])
                if (in_degree[edge.dependent] != 0)
                    error += std::format("\n  Pass '{}' waits for pass '{}' on resource '{}'.",
                                         passes_[edge.dependent].name, passes_[pass_index].name,
                                         edge.resource);
        }
        return std::unexpected(std::move(error));
    }

    pass_order_ = std::move(order);
    compiled_ = true;
    return {};
}

void RenderGraph::execute(CommandBuffer &commands) const
{
    if (!compiled_)
        fail("RenderGraph::execute requires successful compile() after the last graph mutation");
    for (auto const &scheduled : pass_order_) {
        auto const &pass = passes_[scheduled.index];
        if (auto const *record = std::get_if<CommandRecorder>(&pass.record_commands)) {
            (*record)(commands);
            continue;
        }
        std::get<AttachmentRecorder>(pass.record_commands)(commands, scheduled.stores);
        for (std::size_t i = 0; i < scheduled.stores.size(); ++i) {
            if (scheduled.stores[i] == vk::AttachmentStoreOp::eDontCare)
                continue;
            auto const &image = pass.attachments[i]->value();
            bool const depth = bool(image.view_create_info().subresourceRange.aspectMask &
                                    vk::ImageAspectFlagBits::eDepth);
            image.transition_layout(commands.raii(),
                                    depth ? vk::ImageLayout::eDepthStencilAttachmentOptimal
                                          : vk::ImageLayout::eColorAttachmentOptimal,
                                    vk::ImageLayout::eShaderReadOnlyOptimal,
                                    depth ? vk::PipelineStageFlagBits2::eEarlyFragmentTests |
                                                vk::PipelineStageFlagBits2::eLateFragmentTests
                                          : vk::PipelineStageFlagBits2::eColorAttachmentOutput,
                                    depth ? vk::AccessFlagBits2::eDepthStencilAttachmentWrite
                                          : vk::AccessFlagBits2::eColorAttachmentWrite,
                                    vk::PipelineStageFlagBits2::eFragmentShader,
                                    vk::AccessFlagBits2::eShaderSampledRead);
        }
    }
}

void RenderGraph::invalidate()
{
    compiled_ = false;
    pass_order_.clear();
}

} // namespace lc1
