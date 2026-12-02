#pragma once

#include "lc1/vk/core/common.hpp"

#include <cstddef>
#include <expected>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <unordered_set>
#include <variant>
#include <vector>

namespace lc1 {

class CommandBuffer;
class GpuImage;

// Schedules synchronous command recording from logical resource dependencies.
// Each resource name denotes one value/version, supplied by an import or one pass.
// Reusing a physical resource requires distinct names for its successive versions.
// A sampled attachment is stored and transitioned for fragment sampling when read.
// Its frame slot and all imported resources remain owned by the caller.
class RenderGraph {
  public:
    void import_resource(std::string name);

    void add_pass(std::string name, std::vector<std::string> inputs,
                  std::vector<std::string> outputs,
                  std::function<void(CommandBuffer &)> record_commands);

    // The new version reuses the previous version's storage after all its readers.
    // Include previous in inputs only when the recorder also consumes its contents.
    void add_in_place_pass(std::string name, std::vector<std::string> inputs, std::string previous,
                           std::string output,
                           std::function<void(CommandBuffer &)> record_commands);

    struct SampledAttachment {
        std::string name;
        // Borrows the frame slot through execute(). The recorder may allocate or resize its image.
        std::reference_wrapper<std::optional<GpuImage> const> image;
    };

    using AttachmentRecorder =
        std::function<void(CommandBuffer &, std::span<vk::AttachmentStoreOp const>)>;

    // Outputs are whole color or depth attachments. The recorder applies the corresponding
    // store ops in declaration order and returns with each image in its attachment layout.
    // Every reader of these versions receives SHADER_READ_ONLY_OPTIMAL for fragment sampling.
    void add_attachment_pass(std::string name, std::vector<std::string> inputs,
                             std::vector<SampledAttachment> outputs, AttachmentRecorder record);

    std::expected<void, std::string> compile();

    // Callbacks run before execute returns. Their borrowed resources must remain alive,
    // and callbacks must not mutate this graph during recording.
    void execute(CommandBuffer &commands) const;

  private:
    using CommandRecorder = std::function<void(CommandBuffer &)>;

    struct Pass {
        std::string name;
        std::vector<std::string> inputs;
        std::vector<std::string> outputs;
        std::variant<CommandRecorder, AttachmentRecorder> record_commands;
        // Empty for logical passes. Otherwise there is one live frame slot per output name.
        std::vector<std::optional<GpuImage> const *> attachments;
        std::optional<std::string> overwrites;
    };

    struct ScheduledPass {
        std::size_t index;
        std::vector<vk::AttachmentStoreOp> stores;
    };

    void invalidate();

    std::vector<Pass> passes_;
    std::unordered_set<std::string> imports_;
    std::vector<ScheduledPass> pass_order_;
    bool compiled_ = false;
};

} // namespace lc1
