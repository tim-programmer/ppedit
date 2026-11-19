// ppedit-mcp (DESIGN.md, step 24): tools for coding agents to create, edit, check and preview
// effects, over the Model Context Protocol (JSON-RPC 2.0, a message a line on stdin and stdout).
#pragma once

#include <nlohmann/json.hpp>

#include <functional>
#include <string>
#include <vector>

namespace ppmcp
{

using json = nlohmann::json;

// Renders one frame of an effect `seconds` in, `size` px square, as PNG bytes; false, saying why,
// when it cannot (no display for a GL context). Given by main, which owns the window.
using PreviewFn = std::function<bool(const std::string &path, float seconds, int size,
    std::vector<uint8_t> &png, std::string &error)>;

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
