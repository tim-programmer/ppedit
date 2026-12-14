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
    CHECK(names == "create_effect get_effect set_field patch_effect check_effect preview_effect ");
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

    // patch_effect: batched atomic edits + remove + rollback on invalid op + edge cases
    {
        std::string pfx = out + "/patched.json";
        CHECK(!call("create_effect", { { "path", pfx } }, error).empty() && !error);
        CHECK(says(call("patch_effect",
                       { { "path", pfx },
                           { "ops",
                               json::array({
                                   { { "pointer", "/title" }, { "value", "Arcane Spark" } },
                                   { { "pointer", "/emitters/0/rate" }, { "value", 75 } },
                                   { { "pointer", "/emitters/0/sprite" }, { "value", "star" } },
                                   { { "pointer", "/emitters/-" }, { "value", { { "rate", 0 } } } },
                               }) } },
                       error),
                  "applied 4")
            && !error);
        json parsed = json::parse(call("get_effect", { { "path", pfx } }, error));
        CHECK(parsed["title"] == "Arcane Spark" && parsed["emitters"].size() == 2
            && parsed["emitters"][0]["rate"] == 75 && parsed["emitters"][0]["sprite"] == "star");

        // check_effect reports bounds & silent second emitter note without failing the check
        std::string chk = call("check_effect", { { "path", pfx } }, error);
        CHECK(!error && says(chk, "bounds:") && says(chk, "emitter 2 produced 0 particles"));

        // remove second emitter atomically
        CHECK(says(call("patch_effect",
                       { { "path", pfx },
                           { "ops",
                               json::array(
                                   { { { "pointer", "/emitters/1" }, { "remove", true } } }) } },
                       error),
                  "applied 1")
            && !error);
        CHECK(json::parse(call("get_effect", { { "path", pfx } }, error))["emitters"].size() == 1);

        // rollback on invalid op leaves file untouched
        std::string snap = read(pfx);
        CHECK(says(call("patch_effect",
                       { { "path", pfx },
                           { "ops",
                               json::array({
                                   { { "pointer", "/emitters/0/rate" }, { "value", 999 } },
                                   { { "pointer", "/emitters/0/sprite" }, { "value", "invalid" } },
                               }) } },
                       error),
                  "refused")
            && error);
        CHECK(read(pfx) == snap);

        // Edge inputs: empty ops, >256 ops, negative index remove, deeply nested value
        CHECK(says(call("patch_effect", { { "path", pfx }, { "ops", json::array() } }, error),
                  "non-empty")
            && error);
        json huge_ops = json::array();
        for (int i = 0; i < 260; i++)
        {
            huge_ops.push_back({ { "pointer", "/duration" }, { "value", 1 } });
        }
        CHECK(says(call("patch_effect", { { "path", pfx }, { "ops", huge_ops } }, error), "256")
            && error);
        CHECK(says(call("patch_effect",
                       { { "path", pfx },
                           { "ops",
                               json::array(
                                   { { { "pointer", "/emitters/-1" }, { "remove", true } } }) } },
                       error),
                  "out of range")
            && error);
        CHECK(says(call("patch_effect",
                       { { "path", pfx },
                           { "ops",
                               json::array(
                                   { { { "pointer", "/emitters/" }, { "remove", true } } }) } },
                       error),
                  "out of range")
            && error);
        CHECK(says(call("patch_effect",
                       { { "path", pfx },
                           { "ops",
                               json::array({ { { "pointer", "/emitters/0/child_system" },
                                   { "value", nested } } }) } },
                       error),
                  "nested deeper")
            && error);
    }

    // preview_effect multi-time / multi-yaw validation & diagnostics pass-through with mock
    // renderer
    {
        ppmcp::PreviewRequest seen;
        ppmcp::Server         mock(
            [&](const ppmcp::PreviewRequest &req, ppmcp::PreviewOutput &o, std::string &)
            {
                seen = req;
                o.png = { 137, 80, 78, 71 };
                o.diagnostics = "tiles=4 coverage=12.5%";
                return true;
            });
        json r = mock.call("preview_effect",
            { { "path", bolt }, { "times", { 0.25, 1.0 } }, { "yaws", { 0, 90 } }, { "pitch", 25 },
                { "size", 128 }, { "bloom", true }, { "auto_frame", true } });
        CHECK(!r["isError"].get<bool>());
        CHECK(r["content"].size() == 2 && r["content"][0]["type"] == "image"
            && r["content"][1]["text"] == "tiles=4 coverage=12.5%");
        CHECK(seen.times.size() == 2 && seen.yaws_deg.size() == 2 && seen.size == 128);

        // Edge inputs: negative/empty/huge times, yaws, pitch
        CHECK(
            mock.call("preview_effect", { { "path", bolt }, { "times", json::array() } })["isError"]
                .get<bool>());
        CHECK(mock.call("preview_effect", { { "path", bolt }, { "times", { -1.0 } } })["isError"]
                .get<bool>());
        CHECK(mock.call("preview_effect", { { "path", bolt }, { "times", { 999.0 } } })["isError"]
                .get<bool>());
        CHECK(mock.call("preview_effect", { { "path", bolt }, { "yaws", { 999.0 } } })["isError"]
                .get<bool>());
        CHECK(mock.call("preview_effect", { { "path", bolt }, { "pitch", -100.0 } })["isError"]
                .get<bool>());
    }

    std::printf("mcp_test: %d failed\n", failures);
    return failures ? 1 : 0;
}
