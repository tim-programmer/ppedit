// ppedit-mcp (DESIGN.md, step 24): tools for coding agents to create, edit, patch, check and
// preview effects, over the Model Context Protocol (JSON-RPC 2.0, a message a line on stdin/out).
#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ppmcp
{

using json = nlohmann::json;

struct PreviewRequest
{
    std::string        path;
    std::vector<float> times = { 1.0f };
    std::vector<float> yaws_deg = { 28.65f };
    float              pitch_deg = 20.0f;
    int                size = 256;
    bool               bloom = true;
    bool               auto_frame = true;
};

struct PreviewOutput
{
    std::vector<uint8_t> png;
    std::string          diagnostics; // optional text summary (coverage, edge clipping, bounds)
};

// Renders a single frame or labeled multi-time/multi-angle contact sheet as PNG bytes.
using PreviewFn
    = std::function<bool(const PreviewRequest &req, PreviewOutput &out, std::string &error)>;

class Server
{
public:
    explicit Server(PreviewFn preview = { })
        : preview_(std::move(preview))
    {
    }

    // One message in; its response, or null for a notification (which gets none).
    json handle(const json &message);

    // A tool by name, as tools/call runs it: {content: [...], isError}.
    json call(const std::string &name, const json &arguments);

private:
    json      answer(const std::string &method, const json &params, json reply);
    PreviewFn preview_;
};

} // namespace ppmcp
