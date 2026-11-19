// ppedit-mcp's protocol and tools (DESIGN.md, step 24): each request's result, as a client sees it.
#include "server.hpp"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

using ppmcp::json;

static int failures = 0;
#define CHECK(c)                                                                                   \
    do                                                                                             \
    {                                                                                              \
        if (!(c))                                                                                  \
        {                                                                                          \
            std::fprintf(stderr, "%s:%d: CHECK(%s) failed\n", __FILE__, __LINE__, #c);             \
            failures++;                                                                            \
        }                                                                                          \
    } while (0)

static ppmcp::Server server;

static json request(const std::string &method, const json &params = json::object())
{
    return server.handle(
        { { "jsonrpc", "2.0" }, { "id", 7 }, { "method", method }, { "params", params } });
}

// A tool's result: its text, and whether it is an error.
static std::string call(const std::string &tool, const json &arguments, bool &error)
{
    json r = request("tools/call", { { "name", tool }, { "arguments", arguments } });
    error = r["result"]["isError"];
    return r["result"]["content"][0].value("text", "");
}

static bool says(const std::string &text, const std::string &part)
{
    if (text.find(part) == std::string::npos)
    {
        std::fprintf(stderr, "  it said: %s\n", text.c_str());
        return false;
    }
    return true;
}

static std::string read(const std::string &path)
{
    std::ifstream f(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

int main(int argc, char **argv)
{
    std::string out = std::string(argc > 1 ? argv[1] : ".") + "/mcp_test_files";
    std::string examples = argc > 2 ? argv[2] : "examples/effects";
    std::filesystem::remove_all(out);
    std::filesystem::create_directories(out);
    bool error = false;

    // the protocol: initialize, a notification (no reply), the tools, an unknown method
    json init = request("initialize", { { "protocolVersion", "2025-06-18" } });
    CHECK(init["id"] == 7 && init["result"]["serverInfo"]["name"] == "ppedit-mcp");
    CHECK(init["result"]["protocolVersion"] == "2025-06-18"
        && init["result"]["capabilities"].contains("tools"));
    CHECK(server.handle({ { "jsonrpc", "2.0" }, { "method", "notifications/initialized" } })
            .is_null());
    json        list = request("tools/list");
    std::string names;
    for (const json &t : list["result"]["tools"])
    {
        names += t["name"].get<std::string>() + " ";
        CHECK(t["inputSchema"]["type"] == "object");
    }
    CHECK(names == "create_effect get_effect set_field check_effect preview_effect ");
    CHECK(request("no/such")["error"]["code"] == -32601);
    // a version it does not know: it offers its own; a param of the wrong type: an error, its id
    // kept
    CHECK(
        request("initialize", { { "protocolVersion", "1999-01-01" } })["result"]["protocolVersion"]
        == "2025-06-18");
    json wrong = request("initialize", json::array({ 1 }));
    CHECK(wrong["id"] == 7 && (wrong.contains("result") || wrong["error"]["code"] == -32602));
    CHECK(request("tools/call", { { "name", 5 } })["error"]["code"] == -32602);
    CHECK(request("tools/call")["error"]["code"] == -32602);
    CHECK(server.handle(json::array({ 1 }))["error"]["code"] == -32600);
    call("no_such_tool", json::object(), error);
    CHECK(error);
    call("get_effect", json::object(), error); // (no path)
    CHECK(error);

    // create an effect: a plain one, then not over it, then a copy of an example
    std::string fx = out + "/fx.json";
    CHECK(says(call("create_effect", { { "path", fx } }, error), "wrote") && !error);
    CHECK(says(call("create_effect", { { "path", fx } }, error), "exists") && error);
    std::string bolt = out + "/bolt.json";
    call("create_effect", { { "path", bolt }, { "from", examples + "/firebolt.json" } }, error);
    CHECK(!error);
    // (the copy's paths still reach its textures and its linked effect)
    CHECK(says(call("check_effect", { { "path", bolt } }, error), "no problems") && !error);
    call("create_effect",
        { { "path", out + "/given.json" },
            { "effect", { { "emitters", { { { "rate", 5 } } } } } } },
        error);
    CHECK(!error);
    CHECK(says(call("create_effect",
                   { { "path", out + "/bad.json" }, { "effect", { { "duration", "long" } } } },
                   error),
              "duration")
        && error);

    // read it, set a field, read it again
    std::string text = call("get_effect", { { "path", fx } }, error);
    CHECK(!error && json::parse(text)["emitters"][0]["rate"] == 10);
    CHECK(says(call("set_field",
                   { { "path", fx }, { "pointer", "/emitters/0/rate" }, { "value", 40 } }, error),
              "set")
        && !error);
    CHECK(json::parse(call("get_effect", { { "path", fx } }, error))["emitters"][0]["rate"] == 40);
    // an invalid change is refused, the file left as it was
    std::string before = read(fx);
    CHECK(
        says(call("set_field",
                 { { "path", fx }, { "pointer", "/emitters/0/rate" }, { "value", "fast" } }, error),
            "refused")
        && error);
    CHECK(read(fx) == before);
    // negative, zero, huge and deeply nested values
    CHECK(says(call("set_field",
                   { { "path", fx }, { "pointer", "/emitters/0/max_particles" }, { "value", -1 } },
                   error),
              "max_particles")
        && error);
    call("set_field", { { "path", fx }, { "pointer", "/emitters/0/rate" }, { "value", 0 } }, error);
    CHECK(!error);
    CHECK(says(call("check_effect", { { "path", fx } }, error), "no particles") && error);
    CHECK(
        says(call("set_field",
                 { { "path", fx }, { "pointer", "/emitters/0/rate" }, { "value", 1e300 } }, error),
            "float")
        && error);
    json nested = json::object();
    for (int i = 0; i < 20; i++)
    {
        nested = { { "emitters", { { { "child_system", nested } } } } };
    }
    CHECK(
        says(call("set_field",
                 { { "path", fx }, { "pointer", "/emitters/0/child_system" }, { "value", nested } },
                 error),
            "nested deeper")
        && error);
    CHECK(says(call("set_field", { { "path", fx }, { "pointer", "not a pointer" }, { "value", 1 } },
                   error),
              "cannot set")
        && error);

    // check: a broken file, a missing link, bad seconds
    std::ofstream(out + "/broken.json") << "{ \"emitters\": [ {";
    CHECK(says(call("check_effect", { { "path", out + "/broken.json" } }, error), "problem")
        && error);
    std::ofstream(out + "/lonely.json")
        << R"({"emitters": [{}], "links": [{"when": "end", "start": "gone.json"}]})";
    CHECK(says(call("check_effect", { { "path", out + "/lonely.json" } }, error), "gone.json")
        && error);
    CHECK(says(call("check_effect", { { "path", bolt }, { "seconds", -1 } }, error), "seconds")
        && error);
    CHECK(says(call("check_effect", { { "path", bolt }, { "seconds", 0 } }, error), "seconds")
        && error);
    CHECK(says(call("check_effect", { { "path", bolt }, { "seconds", 1e9 } }, error), "seconds")
        && error);

    // a preview needs the server's window: without one it says so
    CHECK(says(call("preview_effect", { { "path", bolt } }, error), "no previews") && error);
    CHECK(
        says(call("preview_effect", { { "path", bolt }, { "size", 0 } }, error), "size") && error);

    std::printf("mcp_test: %d failed\n", failures);
    return failures ? 1 : 0;
}
