#include "server.hpp"

#include "effect.hpp"
#include "io.hpp"
#include "library.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace ppmcp
{

namespace
{

    json text_result(const std::string &text, bool error = false)
    {
        return { { "content", json::array({ { { "type", "text" }, { "text", text } } }) },
            { "isError", error } };
    }

    std::string base64(const std::vector<uint8_t> &bytes)
    {
        static const char *const digits
            = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        std::string out;
        for (size_t i = 0; i < bytes.size(); i += 3)
        {
            uint32_t n = uint32_t { bytes[i] } << 16;
            n |= i + 1 < bytes.size() ? uint32_t { bytes[i + 1] } << 8 : 0;
            n |= i + 2 < bytes.size() ? uint32_t { bytes[i + 2] } : 0;
            out += digits[n >> 18 & 63];
            out += digits[n >> 12 & 63];
            out += i + 1 < bytes.size() ? digits[n >> 6 & 63] : '=';
            out += i + 2 < bytes.size() ? digits[n & 63] : '=';
        }
        return out;
    }

    std::string read_file(const std::string &path, bool &ok)
    {
        std::ifstream f(path, std::ios::binary);
        ok = static_cast<bool>(f);
        return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    }

    // Every particle under a system, its child and on-death systems' too.
    template <class F> void each_particle(const pp::ParticleSystem &s, F &&f)
    {
        for (const pp::Emitter &e : s.emitters())
        {
            for (const pp::Particle &p : e.particles())
            {
                f(p);
            }
            for (auto systems : { e.children(), e.death_systems(), e.collide_systems() })
            {
                for (const pp::ParticleSystem &c : systems)
                {
                    f(c);
                    each_particle(c, f);
                }
            }
        }
    }

    const json tools = json::array({
        {
            { "name", "create_effect" },
            { "description",
                "Write a new effect file (JSON). With `from`, a copy of that effect (texture and "
                "link "
                "paths kept working from the new place); with `effect`, that definition; with "
                "neither, "
                "a plain one-emitter effect. Fails if `path` exists, unless `overwrite`." },
            { "inputSchema",
                { { "type", "object" },
                    { "properties",
                        { { "path",
                              { { "type", "string" }, { "description", "the new .json file" } } },
                            { "from",
                                { { "type", "string" },
                                    { "description", "an effect file to copy" } } },
                            { "effect",
                                { { "type", "object" },
                                    { "description", "an effect definition, as in the files" } } },
                            { "overwrite", { { "type", "boolean" } } } } },
                    { "required", { "path" } } } },
        },
        {
            { "name", "get_effect" },
            { "description",
                "Read an effect file: its JSON, every field written out (defaults included), so "
                "the "
                "fields `set_field` can change are all there." },
            { "inputSchema",
                { { "type", "object" }, { "properties", { { "path", { { "type", "string" } } } } },
                    { "required", { "path" } } } },
        },
        {
            { "name", "set_field" },
            { "description",
                "Change one value in an effect file by JSON pointer (\"/emitters/0/rate\", "
                "\"/emitters/1/affectors/0/acceleration\"; \"/emitters/-\" appends). The result is "
                "checked as an effect first: an invalid change is refused and the file left as it "
                "was." },
            { "inputSchema",
                { { "type", "object" },
                    { "properties",
                        { { "path", { { "type", "string" } } },
                            { "pointer", { { "type", "string" } } },
                            { "value", { { "description", "any JSON value" } } } } },
                    { "required", { "path", "pointer", "value" } } } },
        },
        {
            { "name", "patch_effect" },
            { "description",
                "Apply multiple JSON Pointer edits atomically to an effect file. Each entry in "
                "`ops` has `pointer` and either `value` (set/append) or `remove: true` (delete an "
                "object key or array element). Validated as a whole before writing; on any error "
                "the file is left untouched." },
            { "inputSchema",
                { { "type", "object" },
                    { "properties",
                        { { "path", { { "type", "string" } } },
                            { "ops",
                                { { "type", "array" },
                                    { "items",
                                        { { "type", "object" },
                                            { "properties",
                                                { { "pointer", { { "type", "string" } } },
                                                    { "value",
                                                        { { "description", "any JSON value" } } },
                                                    { "remove", { { "type", "boolean" } } } } },
                                            { "required", { "pointer" } } } } } } } },
                    { "required", { "path", "ops" } } } },
        },
        {
            { "name", "check_effect" },
            { "description",
                "Load an effect and every effect it links to, run the chain for `seconds` (default "
                "3) as a game would, and report: started systems, peak particle count, per-emitter "
                "peaks, world bounding box, silent emitters, and any problem (load failure, "
                "missing "
                "link, non-finite value, zero particles)." },
            { "inputSchema",
                { { "type", "object" },
                    { "properties",
                        { { "path", { { "type", "string" } } },
                            { "seconds", { { "type", "number" } } } } },
                    { "required", { "path" } } } },
        },
        {
            { "name", "preview_effect" },
            { "description",
                "Render one frame or a labeled multi-time x multi-angle contact sheet PNG of an "
                "effect with visual diagnostics (coverage, edge clipping, bounds). Needs a "
                "display." },
            { "inputSchema",
                { { "type", "object" },
                    { "properties",
                        { { "path", { { "type", "string" } } },
                            { "seconds", { { "type", "number" } } },
                            { "times",
                                { { "type", "array" }, { "items", { { "type", "number" } } } } },
                            { "yaws",
                                { { "type", "array" }, { "items", { { "type", "number" } } } } },
                            { "pitch", { { "type", "number" } } },
                            { "size", { { "type", "integer" } } },
                            { "bloom", { { "type", "boolean" } } },
                            { "auto_frame", { { "type", "boolean" } } } } },
                    { "required", { "path" } } } },
        },
    });

    json create_effect(const json &a)
    {
        std::string path = a.at("path").get<std::string>();
        if (std::filesystem::exists(path) && !a.value("overwrite", false))
        {
            return text_result(path + " exists: pass overwrite to replace it", true);
        }
        pp::ParticleSystemDef def;
        std::string           error;
        if (a.contains("from"))
        {
            if (!pp::load(a.at("from").get<std::string>(), def, error))
            {
                return text_result(error, true);
            }
        }
        else if (a.contains("effect"))
        {
            if (!pp::from_json(a.at("effect").dump(), def, error))
            {
                return text_result(error, true);
            }
        }
        else
        {
            def.emitters = { pp::EmitterDef { } };
        }
        if (!pp::save(def, path, error))
        {
            return text_result(error, true);
        }
        return text_result("wrote " + path);
    }

    json get_effect(const json &a)
    {
        pp::ParticleSystemDef def;
        std::string           error;
        std::string           path = a.at("path").get<std::string>();
        if (!pp::load(path, def, error))
        {
            return text_result(error, true);
        }
        // (as save would write it: paths relative to the file again)
        std::string text;
        if (!pp::file_text(def, path, text, error))
        {
            return text_result(error, true);
        }
        return text_result(text);
    }

    json set_field(const json &a)
    {
        std::string path = a.at("path").get<std::string>();
        bool        read = false;
        std::string text = read_file(path, read);
        if (!read)
        {
            return text_result("cannot read " + path, true);
        }
        json doc;
        try
        {
            doc = json::parse(text);
            doc[json::json_pointer(a.at("pointer").get<std::string>())] = a.at("value");
        }
        catch (const std::exception &e)
        {
            return text_result(std::string("cannot set it: ") + e.what(), true);
        }
        pp::ParticleSystemDef def;
        std::string           error;
        if (!pp::from_json(doc.dump(), def, error))
        {
            return text_result("refused, the file is unchanged: " + error, true);
        }
        std::ofstream f(path, std::ios::binary);
        f << doc.dump(2) << "\n";
        f.close();
        if (!f)
        {
            return text_result("cannot write " + path, true);
        }
        return text_result("set " + a.at("pointer").get<std::string>() + " in " + path);
    }

    bool remove_pointer(json &doc, const std::string &ptr_str, std::string &error)
    {
        json::json_pointer ptr(ptr_str);
        if (ptr.empty())
        {
            error = "cannot remove the root document";
            return false;
        }
        std::string        token = ptr.back();
        json::json_pointer parent_ptr = ptr.parent_pointer();
        if (!doc.contains(parent_ptr))
        {
            error = "parent not found for " + ptr_str;
            return false;
        }
        json &parent = doc.at(parent_ptr);
        if (parent.is_object())
        {
            if (!parent.contains(token))
            {
                error = "key not found: " + ptr_str;
                return false;
            }
            parent.erase(token);
            return true;
        }
        if (parent.is_array())
        {
            bool digits = !token.empty()
                && std::all_of(token.begin(), token.end(),
                    [](unsigned char c) { return c >= '0' && c <= '9'; });
            if (!digits)
            {
                error = "array index out of range: " + ptr_str;
                return false;
            }
            char *end = nullptr;
            long  idx = std::strtol(token.c_str(), &end, 10);
            if (!end || end == token.c_str() || *end != '\0' || idx < 0
                || static_cast<size_t>(idx) >= parent.size())
            {
                error = "array index out of range: " + ptr_str;
                return false;
            }
            parent.erase(parent.begin() + idx);
            return true;
        }
        error = "parent is neither object nor array: " + ptr_str;
        return false;
    }

    json patch_effect(const json &a)
    {
        std::string path = a.at("path").get<std::string>();
        const json &ops = a.at("ops");
        if (!ops.is_array() || ops.empty() || ops.size() > 256)
        {
            return text_result("ops: non-empty array of at most 256 operations", true);
        }
        bool        read = false;
        std::string text = read_file(path, read);
        if (!read)
        {
            return text_result("cannot read " + path, true);
        }
        json doc;
        try
        {
            doc = json::parse(text);
            for (size_t i = 0; i < ops.size(); i++)
            {
                const json &op = ops[i];
                if (!op.is_object() || !op.contains("pointer") || !op["pointer"].is_string())
                {
                    return text_result(
                        "cannot apply op " + std::to_string(i) + ": missing string pointer", true);
                }
                std::string ptr_str = op.at("pointer").get<std::string>();
                if (op.value("remove", false))
                {
                    std::string err;
                    if (!remove_pointer(doc, ptr_str, err))
                    {
                        return text_result(
                            "cannot apply op " + std::to_string(i) + ": " + err, true);
                    }
                }
                else
                {
                    if (!op.contains("value"))
                    {
                        return text_result("cannot apply op " + std::to_string(i)
                                + ": missing value (or set remove: true)",
                            true);
                    }
                    doc[json::json_pointer(ptr_str)] = op.at("value");
                }
            }
        }
        catch (const std::exception &e)
        {
            return text_result(std::string("cannot apply patch: ") + e.what(), true);
        }
        pp::ParticleSystemDef def;
        std::string           error;
        if (!pp::from_json(doc.dump(), def, error))
        {
            return text_result("refused, the file is unchanged: " + error, true);
        }
        std::ofstream f(path, std::ios::binary);
        f << doc.dump(2) << "\n";
        f.close();
        if (!f)
        {
            return text_result("cannot write " + path, true);
        }
        return text_result("applied " + std::to_string(ops.size()) + " ops to " + path);
    }

    json check_effect(const json &a)
    {
        std::string path = a.at("path").get<std::string>();
        double      seconds = a.value("seconds", 3.0);
        if (!(seconds > 0 && seconds <= 600))
        {
            return text_result("seconds: above 0, up to 600", true);
        }
        pp::Library library;
        std::string error;
        if (!library.load(path, error))
        {
            return text_result("problem: " + error, true);
        }
        std::string                  key = pp::Library::key(path);
        const pp::ParticleSystemDef *root_def = library.find(key);
        std::vector<size_t>          emitter_peaks(root_def ? root_def->emitters.size() : 0, 0);
        std::vector<std::string>     started;
        pp::Effect                   effect(library, key,
            [&](pp::Effect::Running &r)
            {
                if (std::find(started.begin(), started.end(), r.name) == started.end())
                {
                    started.push_back(r.name);
                }
            });
        size_t                       peak = 0;
        float                        peak_at = 0, broke_at = -1;
        pp::Vec3                     lo { }, hi { };
        bool                         has_bounds = false;
        int steps = static_cast<int>(std::lround(seconds / pp::FixedStep::dt));
        for (int i = 1; i <= steps; i++)
        {
            effect.update(pp::FixedStep::dt);
            size_t n = effect.particle_count();
            if (n > peak)
            {
                peak = n;
                peak_at = i * pp::FixedStep::dt;
            }
            for (const pp::Effect::Running &r : effect.running())
            {
                if (r.root)
                {
                    const auto &es = r.system->emitters();
                    for (size_t k = 0; k < es.size() && k < emitter_peaks.size(); k++)
                    {
                        size_t cnt = es[k].particles().size() + es[k].children().size()
                            + es[k].death_systems().size() + es[k].collide_systems().size();
                        emitter_peaks[k] = std::max(emitter_peaks[k], cnt);
                    }
                }
                each_particle(*r.system,
                    [&](const pp::Particle &p)
                    {
                        bool finite = std::ranges::all_of(
                            std::initializer_list<float> { p.position.x, p.position.y, p.position.z,
                                p.size, p.color.r, p.color.g, p.color.b, p.color.a },
                            [](float v) { return std::isfinite(v); });
                        if (!finite)
                        {
                            if (broke_at < 0)
                            {
                                broke_at = i * pp::FixedStep::dt;
                            }
                            return;
                        }
                        if (!has_bounds)
                        {
                            lo = hi = p.position;
                            has_bounds = true;
                        }
                        else
                        {
                            lo.x = std::min(lo.x, p.position.x);
                            lo.y = std::min(lo.y, p.position.y);
                            lo.z = std::min(lo.z, p.position.z);
                            hi.x = std::max(hi.x, p.position.x);
                            hi.y = std::max(hi.y, p.position.y);
                            hi.z = std::max(hi.z, p.position.z);
                        }
                    });
            }
        }
        std::ostringstream out;
        out << "ran " << seconds << " s. started:";
        for (const std::string &s : started)
        {
            out << " " << s;
        }
        out << ". peak " << peak << " particles at " << peak_at << " s";
        if (has_bounds)
        {
            out << ". bounds: [" << lo.x << ", " << lo.y << ", " << lo.z << "]..[" << hi.x << ", "
                << hi.y << ", " << hi.z << "]";
        }
        std::vector<std::string> problems, notes;
        if (root_def && !emitter_peaks.empty())
        {
            out << ". emitters:";
            for (size_t k = 0; k < emitter_peaks.size(); k++)
            {
                const auto &edef = root_def->emitters[k];
                out << " E" << (k + 1) << "=" << emitter_peaks[k];
                if (edef.enabled && emitter_peaks[k] == 0)
                {
                    notes.push_back("emitter " + std::to_string(k + 1)
                        + (edef.name.empty() ? "" : " (" + edef.name + ")")
                        + " produced 0 particles");
                }
            }
        }
        if (broke_at >= 0)
        {
            problems.push_back(
                "a particle's value stopped being finite at " + std::to_string(broke_at) + " s");
        }
        if (peak == 0)
        {
            problems.push_back("no particles at all in that time");
        }
        out << (problems.empty() ? ". no problems." : ".");
        for (const std::string &n : notes)
        {
            out << "\nnote: " << n;
        }
        for (const std::string &p : problems)
        {
            out << "\nproblem: " << p;
        }
        return text_result(out.str(), !problems.empty());
    }

} // namespace

json Server::call(const std::string &name, const json &a)
{
    try
    {
        if (name == "create_effect")
        {
            return create_effect(a);
        }
        if (name == "get_effect")
        {
            return get_effect(a);
        }
        if (name == "set_field")
        {
            return set_field(a);
        }
        if (name == "patch_effect")
        {
            return patch_effect(a);
        }
        if (name == "check_effect")
        {
            return check_effect(a);
        }
        if (name == "preview_effect")
        {
            PreviewRequest req;
            req.path = a.at("path").get<std::string>();
            req.size = a.value("size", 256);
            req.bloom = a.value("bloom", true);
            req.auto_frame = a.value("auto_frame", true);
            double pitch = a.value("pitch", 20.0);
            if (!(pitch >= -89.0 && pitch <= 89.0))
            {
                return text_result("pitch: -89 to 89 degrees", true);
            }
            req.pitch_deg = static_cast<float>(pitch);
            if (req.size < 16 || req.size > 1024)
            {
                return text_result("seconds: 0 to 60; size: 16 to 1024 px", true);
            }
            if (a.contains("times"))
            {
                const json &ts = a.at("times");
                if (!ts.is_array() || ts.empty() || ts.size() > 8)
                {
                    return text_result("times: array of 1 to 8 timestamps (0 to 60 s)", true);
                }
                req.times.clear();
                for (const json &v : ts)
                {
                    double t = v.get<double>();
                    if (!(t >= 0.0 && t <= 60.0))
                    {
                        return text_result("times: each value must be from 0 to 60 s", true);
                    }
                    req.times.push_back(static_cast<float>(t));
                }
            }
            else
            {
                double seconds = a.value("seconds", 1.0);
                if (!(seconds >= 0.0 && seconds <= 60.0))
                {
                    return text_result("seconds: 0 to 60; size: 16 to 1024 px", true);
                }
                req.times = { static_cast<float>(seconds) };
            }
            if (a.contains("yaws"))
            {
                const json &ys = a.at("yaws");
                if (!ys.is_array() || ys.empty() || ys.size() > 4)
                {
                    return text_result("yaws: array of 1 to 4 angles in degrees", true);
                }
                req.yaws_deg.clear();
                for (const json &v : ys)
                {
                    double y = v.get<double>();
                    if (!(y >= -360.0 && y <= 360.0))
                    {
                        return text_result("yaws: -360 to 360 degrees", true);
                    }
                    req.yaws_deg.push_back(static_cast<float>(y));
                }
            }
            PreviewOutput out;
            std::string   error;
            if (!preview_ || !preview_(req, out, error))
            {
                return text_result(preview_ ? error : "no previews here", true);
            }
            json content = json::array({ { { "type", "image" }, { "data", base64(out.png) },
                { "mimeType", "image/png" } } });
            if (!out.diagnostics.empty())
            {
                content.push_back({ { "type", "text" }, { "text", out.diagnostics } });
            }
            return { { "content", std::move(content) }, { "isError", false } };
        }
    }
    catch (const std::exception &e) // (a missing or mistyped argument)
    {
        return text_result(std::string("bad arguments: ") + e.what(), true);
    }
    return text_result("no tool named " + name, true);
}

json Server::handle(const json &m)
{
    if (!m.is_object() || !m.contains("method") || !m["method"].is_string())
    {
        return { { "jsonrpc", "2.0" }, { "id", m.is_object() ? m.value("id", json()) : json() },
            { "error", { { "code", -32600 }, { "message", "not a request" } } } };
    }
    std::string method = m["method"];
    if (!m.contains("id"))
    {
        return nullptr; // a notification (notifications/initialized): no response
    }
    json reply = { { "jsonrpc", "2.0" }, { "id", m["id"] } };
    try
    {
        return answer(method, m.value("params", json::object()), reply);
    }
    catch (const std::exception &e) // (a param of the wrong type: the request still gets a reply)
    {
        reply["error"]
            = { { "code", -32602 }, { "message", std::string("invalid params: ") + e.what() } };
        return reply;
    }
}

json Server::answer(const std::string &method, const json &params, json reply)
{
    if (method == "initialize")
    {
        // the client's version when it is one of ours; else our newest, for it to decide
        static const char *const versions[] = { "2025-06-18", "2025-03-26", "2024-11-05" };
        std::string              asked = params.is_object() && params.contains("protocolVersion")
                && params["protocolVersion"].is_string()
            ? params["protocolVersion"].get<std::string>()
            : "";
        std::string              version = versions[0];
        for (const char *v : versions)
        {
            version = asked == v ? v : version;
        }
        reply["result"] = {
            { "protocolVersion", version },
            { "capabilities", { { "tools", json::object() } } },
            { "serverInfo", { { "name", "ppedit-mcp" }, { "version", "0.1.0" } } },
            { "instructions",
                "Particle effects for ppedit's runtime, as JSON files. Start from create_effect "
                "(from an example to learn the format), read with get_effect, edit with set_field "
                "or patch_effect (batched atomic edits), then verify with check_effect and "
                "preview_effect (single frame or multi-time/multi-angle contact sheet)." },
        };
    }
    else if (method == "ping")
    {
        reply["result"] = json::object();
    }
    else if (method == "tools/list")
    {
        reply["result"] = { { "tools", tools } };
    }
    else if (method == "tools/call")
    {
        if (!params.is_object() || !params.contains("name") || !params["name"].is_string())
        {
            reply["error"] = { { "code", -32602 }, { "message", "invalid params: a tool's name" } };
        }
        else
        {
            reply["result"] = call(
                params["name"].get<std::string>(), params.value("arguments", json::object()));
        }
    }
    else
    {
        reply["error"] = { { "code", -32601 }, { "message", "no method " + method } };
    }
    return reply;
}

} // namespace ppmcp
