#include "godot_scene.hpp"

#include "godot_text.hpp"

#include <png.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <set>
#include <sstream>

namespace pp
{

namespace
{

    std::string vec3(Vec3 v)
    {
        return "Vector3(" + godot_num(v.x) + ", " + godot_num(v.y) + ", " + godot_num(v.z) + ")";
    }

    std::string vec2(float x, float y)
    {
        return "Vector2(" + godot_num(x) + ", " + godot_num(y) + ")";
    }

    std::string color(Color c)
    {
        return "Color(" + godot_num(c.r) + ", " + godot_num(c.g) + ", " + godot_num(c.b) + ", "
            + godot_num(c.a) + ")";
    }

    // The resources a scene is written with: external textures, then the sub-resources its nodes
    // use.
    class Resources
    {
    public:
        std::vector<std::pair<std::string, std::string>>
            textures; // each file, and its name beside it

        std::string sub(const std::string &type, const std::string &body)
        {
            std::string id = type + "_" + std::to_string(count_[type]++);
            subs_ += "[sub_resource type=\"" + type + "\" id=\"" + id + "\"]\n" + body + "\n";
            steps_++;
            return "SubResource(\"" + id + "\")";
        }

        // Each file once, named by its file name beside the scene; another file of the same name
        // gets a number ("fire_2.png").
        std::string texture(const std::string &path)
        {
            auto found = ext_.find(path);
            if (found != ext_.end())
            {
                return found->second;
            }
            std::filesystem::path p(path);
            std::string           name = p.filename().string();
            for (int k = 2; taken_.count(name); k++)
            {
                name = p.stem().string() + "_" + std::to_string(k) + p.extension().string();
            }
            taken_.insert(name);
            std::string id = std::to_string(textures.size() + 1) + "_tex";
            ext_text_ += "[ext_resource type=\"Texture2D\" path=\"" + godot_quoted(name)
                + "\" id=\"" + id + "\"]\n";
            textures.push_back({ path, name });
            steps_++;
            return ext_[path] = "ExtResource(\"" + id + "\")";
        }

        std::string gradient(const std::vector<std::pair<float, Color>> &stops)
        {
            std::string offsets, colors;
            for (const auto &[at, c] : stops)
            {
                offsets += (offsets.empty() ? "" : ", ") + godot_num(at);
                colors += (colors.empty() ? "" : ", ") + godot_num(c.r) + ", " + godot_num(c.g)
                    + ", " + godot_num(c.b) + ", " + godot_num(c.a);
            }
            std::string g = sub("Gradient",
                "offsets = PackedFloat32Array(" + offsets + ")\ncolors = PackedColorArray(" + colors
                    + ")\n");
            return sub("GradientTexture1D", "gradient = " + g + "\n");
        }

        std::string gradient(const Ramp<Color> &r)
        {
            std::vector<std::pair<float, Color>> stops;
            for (const auto &s : r.stops)
            {
                stops.push_back({ s.at, s.value });
            }
            return gradient(stops);
        }

        // Linear between the stops, as a Ramp is: each point's tangents are its segments' slopes.
        std::string curve(const Ramp<float> &r, float scale)
        {
            float       hi = 0;
            std::string data;
            size_t      n = r.stops.size();
            auto        slope = [&](size_t a, size_t b)
            {
                float dx = r.stops[b].at - r.stops[a].at;
                return dx > 0 ? (r.stops[b].value - r.stops[a].value) * scale / dx : 0.f;
            };
            for (size_t i = 0; i < n; i++)
            {
                hi = std::max(hi, r.stops[i].value * scale);
                float left = i > 0 ? slope(i - 1, i) : 0, right = i + 1 < n ? slope(i, i + 1) : 0;
                data += (i ? ", " : "") + vec2(r.stops[i].at, r.stops[i].value * scale) + ", "
                    + godot_float(left) + ", " + godot_float(right) + ", " + (i > 0 ? "1" : "0")
                    + ", " + (i + 1 < n ? "1" : "0");
            }
            std::string c = sub("Curve",
                "max_value = " + godot_float(std::max(hi, 1.f)) + "\n_data = [" + data
                    + "]\npoint_count = " + std::to_string(n) + "\n");
            return sub("CurveTexture", "curve = " + c + "\n");
        }

        // Our soft dot, for an emitter without a texture: white, fading out to its edge.
        std::string dot()
        {
            if (dot_.empty())
            {
                std::string g
                    = sub("Gradient", "colors = PackedColorArray(1, 1, 1, 1, 1, 1, 1, 0)\n");
                dot_ = sub("GradientTexture2D",
                    "gradient = " + g
                        + "\nwidth = 64\nheight = 64\nfill = 1\nfill_from = Vector2(0.5, 0.5)\n"
                          "fill_to = Vector2(0.5, 0)\n");
            }
            return dot_;
        }

        // RGBF, one pixel a vector: as Godot's emission point textures are.
        std::string points(const std::vector<Vec3> &v)
        {
            std::string bytes;
            for (const Vec3 &p : v)
            {
                for (float f : { p.x, p.y, p.z })
                {
                    unsigned char b[4];
                    std::memcpy(b, &f, 4); // (little-endian, as every platform Godot runs on)
                    for (unsigned char x : b)
                    {
                        bytes += (bytes.empty() ? "" : ", ") + std::to_string(x);
                    }
                }
            }
            std::string image = sub("Image",
                "data = {\n\"data\": PackedByteArray(" + bytes
                    + "),\n\"format\": \"RGBFloat\",\n\"height\": 1,\n\"mipmaps\": "
                      "false,\n\"width\": "
                    + std::to_string(v.size()) + "\n}\n");
            return sub("ImageTexture", "image = " + image + "\n");
        }

        std::string head() const
        {
            return "[gd_scene load_steps=" + std::to_string(steps_ + 1) + " format=3]\n\n"
                + ext_text_ + (ext_text_.empty() ? "" : "\n") + subs_;
        }

    private:
        std::map<std::string, int>         count_;
        std::map<std::string, std::string> ext_;
        std::set<std::string>              taken_; // names beside the scene
        std::string                        ext_text_, subs_, dot_;
        int                                steps_ = 0;
    };

    // A PNG's width and height, or 64 x 64 (the dot's) when it cannot be read.
    void image_size(const std::string &path, float &w, float &h)
    {
        w = h = 64;
        png_image image { };
        image.version = PNG_IMAGE_VERSION;
        if (!path.empty() && png_image_begin_read_from_file(&image, path.c_str()))
        {
            w = static_cast<float>(image.width);
            h = static_cast<float>(image.height);
        }
        png_image_free(&image);
    }

    // Points spread over the triangles by area (the corners in the system's frame).
    std::vector<Vec3> sample(const std::vector<Vec3> &corners, std::vector<Vec3> &normals, size_t n)
    {
        std::vector<float> total;
        float              sum = 0;
        for (size_t i = 0; i + 2 < corners.size(); i += 3)
        {
            sum += 0.5f * length(cross(corners[i + 1] - corners[i], corners[i + 2] - corners[i]));
            total.push_back(sum);
        }
        std::vector<Vec3> out;
        Rng               rng(1);
        for (size_t k = 0; k < n && sum > 0; k++)
        {
            size_t t = static_cast<size_t>(
                std::lower_bound(total.begin(), total.end(), rng.next() * sum) - total.begin());
            t = std::min(t, total.size() - 1);
            const Vec3 *c = &corners[t * 3];
            float       u = rng.next(), v = rng.next();
            if (u + v > 1)
            {
                u = 1 - u;
                v = 1 - v;
            }
            out.push_back(c[0] + (c[1] - c[0]) * u + (c[2] - c[0]) * v);
            Vec3  nn = cross(c[1] - c[0], c[2] - c[0]);
            float len = length(nn);
            normals.push_back(len > 0 ? nn * (1 / len) : Vec3 { 0, 1, 0 });
        }
        return out;
    }

} // namespace

GodotScene godot_scene(
    const ParticleSystemDef &def, const std::string &name, const MeshSlots &meshes)
{
    Resources                res;
    std::string              nodes;
    std::vector<std::string> report;
    bool                     flat = def.flat;
    // Godot's 2D has y down: a flat effect's y turns over
    auto plane = [&](Vec3 v) { return flat ? Vec3 { v.x, -v.y, 0 } : v; };

    nodes += "[node name=\"" + godot_quoted(name) + "\" type=\"" + (flat ? "Node2D" : "Node3D")
        + "\"]\n";
    if (!def.links.empty())
    {
        report.push_back("links (the chain): this effect only");
    }
    for (size_t i = 0; i < def.emitters.size(); i++)
    {
        const EmitterDef        &e = def.emitters[i];
        std::string              label = "emitter " + std::to_string(i + 1);
        std::vector<std::string> left; // what this one leaves out
        if (!e.enabled)
        {
            report.push_back(label + ": disabled: left out");
            continue;
        }
        if (!e.child_system.empty())
        {
            report.push_back(label + ": emits child systems: not carried, left out");
            continue;
        }
        float life = std::max(e.life.min, e.life.max), life_min = std::min(e.life.min, e.life.max);
        bool  rate = e.rate > 0 || !e.rate_ramp.empty();
        float per_second = e.rate;
        if (!e.rate_ramp.empty())
        {
            per_second = 0;
            for (const auto &s : e.rate_ramp.stops)
            {
                per_second = std::max(per_second, s.value);
            }
            left.push_back("rate ramp (its highest rate, held)");
        }
        size_t burst = 0;
        for (const Burst &b : e.bursts)
        {
            burst += b.count;
        }
        if (!(rate && per_second > 0) && burst == 0)
        {
            report.push_back(label
                + (e.rate_per_unit > 0
                        ? ": rate per unit (distance emission): not carried, left out"
                        : ": emits nothing: left out"));
            continue;
        }
        bool one_shot = !(rate && per_second > 0);
        // Held to the pool before it is a count (a huge rate would overflow it). The product in
        // float, as the runtime makes it: 900 * 0.6f is 540, not 540.00002.
        double wanted = one_shot
            ? static_cast<double>(burst)
            : std::ceil(static_cast<double>(per_second * std::max(life, 0.01f)));
        size_t pool = std::max<size_t>(e.max_particles, 1);
        size_t amount = !(wanted < static_cast<double>(pool)) // (NaN too)
            ? pool
            : std::max<size_t>(1, static_cast<size_t>(wanted));
        if (wanted > static_cast<double>(pool))
        {
            left.push_back("held to its pool of " + std::to_string(pool) + " (it would have "
                + godot_num(static_cast<float>(wanted)) + ")");
        }
        if (!one_shot && !e.bursts.empty())
        {
            left.push_back("bursts (with a rate, only the rate)");
        }
        if (one_shot && e.bursts.size() > 1)
        {
            left.push_back("bursts at different times (one burst of all)");
        }
        if (e.start_delay > 0 || (one_shot && e.bursts[0].time > 0))
        {
            left.push_back("start delay");
        }
        if (!one_shot && !def.loop)
        {
            left.push_back("its end: it emits until the game turns `emitting` off");
        }

        // the process material
        std::string m;
        if (flat)
        {
            m += "particle_flag_disable_z = true\n";
        }
        if (life > 0 && life_min < life)
        {
            m += "lifetime_randomness = " + godot_float(1 - life_min / life) + "\n";
        }
        Vec3 extent = e.extent;
        switch (e.shape)
        {
        case Shape::Point:
            break;
        case Shape::Sphere:
            m += "emission_shape = " + std::string(e.surface ? "2" : "1") + "\n";
            m += "emission_sphere_radius = " + godot_float(e.radius) + "\n";
            break;
        case Shape::Circle: // a ring, in the parent's XZ plane (2D: its XY)
            m += "emission_shape = 6\nemission_ring_axis = "
                + vec3(flat ? Vec3 { 0, 0, 1 } : Vec3 { 0, 1, 0 })
                + "\nemission_ring_height = 0.0\nemission_ring_radius = " + godot_float(e.radius)
                + "\nemission_ring_inner_radius = " + godot_float(e.surface ? e.radius : 0) + "\n";
            break;
        case Shape::Line:
            extent = { e.extent.x, 0, 0 };
            [[fallthrough]];
        case Shape::Box:
            if (e.surface)
            {
                left.push_back("box surface (inside it instead)");
            }
            m += "emission_shape = 3\nemission_box_extents = " + vec3(plane(extent * 0.5f)) + "\n";
            break;
        case Shape::Mesh:
        {
            auto found = meshes.find(e.mesh_slot);
            if (found == meshes.end() || found->second.size() < 3)
            {
                left.push_back(
                    "mesh shape: no mesh for slot \"" + e.mesh_slot + "\", a box instead");
                m += "emission_shape = 3\nemission_box_extents = " + vec3(plane(extent * 0.5f))
                    + "\n";
                break;
            }
            std::vector<Vec3> normals, at = sample(found->second, normals, 512);
            if (at.empty())
            { // (its triangles have no area)
                left.push_back(
                    "mesh shape: slot \"" + e.mesh_slot + "\" has no area, a box instead");
                m += "emission_shape = 3\nemission_box_extents = " + vec3(plane(extent * 0.5f))
                    + "\n";
                break;
            }
            for (Vec3 &p : at)
            {
                p = plane(p + e.offset) - plane(e.offset); // (the node is at the offset)
            }
            for (Vec3 &n : normals)
            {
                n = plane(n);
            }
            m += "emission_shape = " + std::string(e.along_normal ? "5" : "4") + "\n";
            m += "emission_point_texture = " + res.points(at) + "\n";
            if (e.along_normal)
            {
                m += "emission_normal_texture = " + res.points(normals) + "\n";
            }
            m += "emission_point_count = " + std::to_string(at.size()) + "\n";
            break;
        }
        }
        if (e.along_normal && e.shape != Shape::Mesh)
        {
            left.push_back("along the shape's normal (only a mesh's)");
        }
        m += "direction = " + vec3(plane(e.direction)) + "\n";
        m += "spread = " + godot_float(e.spread) + "\n";
        m += "initial_velocity_min = " + godot_float(std::min(e.speed.min, e.speed.max)) + "\n";
        m += "initial_velocity_max = " + godot_float(std::max(e.speed.min, e.speed.max)) + "\n";
        m += "inherit_velocity_ratio = " + godot_float(e.inherit) + "\n";

        // the affectors
        Vec3               gravity;
        float              damping = 0, mean_speed = std::fabs(e.speed.min + e.speed.max) / 2;
        const Ramp<Color> *color_ramp = nullptr;
        bool               color_multiply = false;
        const Ramp<float> *size_ramp = nullptr;
        bool               size_multiply = false;
        for (const AffectorDef &a : e.affectors)
        {
            if (!affector_enabled(a))
            {
                continue;
            }
            if (auto *g = std::get_if<Gravity>(&a))
            {
                gravity += g->acceleration;
            }
            else if (auto *d = std::get_if<Drag>(&a))
            {
                damping += d->amount * mean_speed;
                left.push_back(
                    "drag (as damping: a steady slowing, about as much at its start speed)");
            }
            else if (auto *w = std::get_if<Wind>(&a))
            {
                gravity += w->velocity * w->strength;
                damping += w->strength * mean_speed;
                left.push_back("wind (as gravity plus damping, about)");
            }
            else if (auto *c = std::get_if<ColorRamp>(&a))
            {
                color_ramp = &c->ramp;
                color_multiply = c->multiply;
            }
            else if (auto *s = std::get_if<SizeRamp>(&a))
            {
                size_ramp = &s->ramp;
                size_multiply = s->multiply;
            }
            else
            {
                static const char *const names[] = { "gravity", "drag", "color ramp", "size ramp",
                    "wind", "turbulence", "attractor", "flocking", "spin ramp", "size by speed",
                    "color by speed", "limit speed", "collide", "vortex" };
                static_assert(std::size(names) == std::variant_size_v<AffectorDef>);
                left.push_back(std::string(names[a.index()]));
            }
        }
        m += "gravity = " + vec3(plane(gravity)) + "\n";
        if (damping > 0)
        {
            m += "damping_min = " + godot_float(damping) + "\ndamping_max = " + godot_float(damping)
                + "\n";
        }
        float sign = flat ? -1 : 1; // (2D angles turn clockwise)
        if (e.rotation.min != 0 || e.rotation.max != 0)
        {
            m += "angle_min = " + godot_float(sign * (flat ? e.rotation.max : e.rotation.min))
                + "\nangle_max = " + godot_float(sign * (flat ? e.rotation.min : e.rotation.max))
                + "\n";
        }
        if (e.spin.min != 0 || e.spin.max != 0)
        {
            m += "angular_velocity_min = " + godot_float(sign * (flat ? e.spin.max : e.spin.min))
                + "\nangular_velocity_max = " + godot_float(sign * (flat ? e.spin.min : e.spin.max))
                + "\n";
        }

        // size: a quad of 1 x 1 scaled (2D: the texture's frame, scaled to it)
        float frame_w = 64, frame_h = 64;
        if (!e.texture.path.empty())
        {
            image_size(e.texture.path, frame_w, frame_h);
            frame_w /= std::max<uint16_t>(e.texture.columns, 1);
        }
        float unit = flat ? 1 / std::max(frame_w, 1.f) : 1;
        if (size_ramp && !size_ramp->empty())
        {
            if (size_multiply)
            {
                m += "scale_min = " + godot_float(std::min(e.size.min, e.size.max) * unit)
                    + "\nscale_max = " + godot_float(std::max(e.size.min, e.size.max) * unit)
                    + "\n";
            }
            else
            { // (it sets the size: the curve is the size)
                m += "scale_min = " + godot_float(unit) + "\nscale_max = " + godot_float(unit)
                    + "\n";
            }
            m += "scale_curve = " + res.curve(*size_ramp, 1) + "\n";
        }
        else
        {
            m += "scale_min = " + godot_float(std::min(e.size.min, e.size.max) * unit)
                + "\nscale_max = " + godot_float(std::max(e.size.min, e.size.max) * unit) + "\n";
        }
        if (color_ramp && !color_ramp->empty())
        {
            if (color_multiply)
            {
                if (e.color_min.r == e.color_max.r && e.color_min.g == e.color_max.g
                    && e.color_min.b == e.color_max.b && e.color_min.a == e.color_max.a)
                {
                    m += "color = " + color(e.color_min) + "\n";
                }
                else
                {
                    m += "color_initial_ramp = "
                        + res.gradient({ { 0.f, e.color_min }, { 1.f, e.color_max } }) + "\n";
                }
            }
            // (non-multiplying sets the color: Godot's multiplies it, so the start color is white)
            m += "color_ramp = " + res.gradient(*color_ramp) + "\n";
        }
        else if (e.color_min.r == e.color_max.r && e.color_min.g == e.color_max.g
            && e.color_min.b == e.color_max.b && e.color_min.a == e.color_max.a)
        {
            m += "color = " + color(e.color_min) + "\n";
        }
        else
        {
            m += "color_initial_ramp = "
                + res.gradient({ { 0.f, e.color_min }, { 1.f, e.color_max } }) + "\n";
        }
        bool atlas = !e.texture.path.empty() && uint32_t { e.texture.columns } * e.texture.rows > 1;
        if (atlas && e.texture.frames == Frames::OverLife)
        {
            m += "anim_speed_min = 1.0\nanim_speed_max = 1.0\n";
        }
        else if (atlas)
        {
            m += "anim_offset_max = 1.0\n";
        }
        if (flat && e.facing == Facing::Velocity)
        {
            m += "particle_flag_align_y = true\n";
        }
        std::string process = res.sub("ParticleProcessMaterial", m);

        // what it is drawn with
        std::string tex = e.texture.path.empty() ? res.dot() : res.texture(e.texture.path);
        std::string anim = "particles_anim_h_frames = " + std::to_string(e.texture.columns)
            + "\nparticles_anim_v_frames = " + std::to_string(e.texture.rows)
            + "\nparticles_anim_loop = false\n";
        std::string node = "\n[node name=\"emitter_" + std::to_string(i + 1) + "\" type=\""
            + (flat ? "GPUParticles2D" : "GPUParticles3D") + "\" parent=\".\"]\n";
        float g = length(gravity);
        float reach = length(e.offset) + e.radius + length(extent)
            + std::max(e.speed.min, e.speed.max) * life + 0.5f * g * life * life
            + std::max(e.size.min, e.size.max);
        reach = std::max(10.f, std::ceil(reach));
        if (flat)
        {
            if (e.offset.x != 0 || e.offset.y != 0)
            {
                node += "position = " + vec2(e.offset.x, -e.offset.y) + "\n";
            }
            std::string cm = e.blend == Blend::Additive ? "blend_mode = 1\n" : "";
            if (atlas)
            {
                cm += "particles_animation = true\n" + anim;
            }
            if (!cm.empty())
            {
                node += "material = " + res.sub("CanvasItemMaterial", cm) + "\n";
            }
            if (e.facing == Facing::Flat)
            {
                left.push_back("flat facing (2D: towards the camera)");
            }
        }
        else
        {
            if (e.offset.x != 0 || e.offset.y != 0 || e.offset.z != 0)
            {
                node += "transform = Transform3D(1, 0, 0, 0, 1, 0, 0, 0, 1, "
                    + godot_num(e.offset.x) + ", " + godot_num(e.offset.y) + ", "
                    + godot_num(e.offset.z) + ")\n";
            }
        }
        node += "amount = " + std::to_string(amount)
            + "\nlifetime = " + godot_float(std::max(life, 0.01f)) + "\n";
        if (one_shot)
        {
            node += "one_shot = true\nexplosiveness = 1.0\n";
        }
        if (def.prerun > 0)
        {
            node += "preprocess = " + godot_float(def.prerun) + "\n";
        }
        node
            += std::string("local_coords = ") + (e.space == Space::Local ? "true" : "false") + "\n";
        if (flat)
        {
            node += "texture = " + tex + "\nvisibility_rect = Rect2(" + godot_num(-reach) + ", "
                + godot_num(-reach) + ", " + godot_num(2 * reach) + ", " + godot_num(2 * reach)
                + ")\nprocess_material = " + process + "\n";
        }
        else
        {
            std::string sm = "transparency = 1\n";
            sm += e.blend == Blend::Additive ? "blend_mode = 1\n" : "";
            sm += "shading_mode = 0\nvertex_color_use_as_albedo = true\nalbedo_texture = " + tex
                + "\n";
            if (e.facing == Facing::Camera)
            {
                sm += "billboard_mode = 3\nbillboard_keep_scale = true\n" + (atlas ? anim : "");
            }
            else if (atlas)
            {
                left.push_back("the texture's frames (only facing the camera)");
            }
            if (e.facing == Facing::Velocity)
            {
                left.push_back("velocity facing (turned along it, not stretched)");
                node += "transform_align = 3\n";
            }
            std::string quad = "material = " + res.sub("StandardMaterial3D", sm) + "\n";
            if (e.facing == Facing::Flat)
            {
                quad += "orientation = 1\n";
            }
            if (e.blend == Blend::Alpha || e.blend == Blend::Hybrid)
            {
                node += "draw_order = 2\n";
            }
            node += "visibility_aabb = AABB(" + godot_num(-reach) + ", " + godot_num(-reach) + ", "
                + godot_num(-reach) + ", " + godot_num(2 * reach) + ", " + godot_num(2 * reach)
                + ", " + godot_num(2 * reach) + ")\nprocess_material = " + process
                + "\ndraw_pass_1 = " + res.sub("QuadMesh", quad) + "\n";
        }
        if (e.rate_per_unit > 0)
        {
            left.push_back("rate per unit (distance emission)");
        }
        if (!e.on_death.empty())
        {
            left.push_back("its on-death system");
        }
        if (!e.on_collide.empty())
        {
            left.push_back("its on-collide system");
        }
        if (e.trail.length)
        {
            left.push_back("its ribbon trail");
        }
        if (e.blend == Blend::Hybrid)
        {
            left.push_back("hybrid fire-to-smoke blend (as alpha)");
        }
        if (e.texture.path.empty() && e.sprite != Sprite::SoftDot)
        {
            left.push_back("procedural sprite shape (soft dot instead)");
        }
        if (e.intensity != 1.f)
        {
            left.push_back("HDR intensity");
        }
        nodes += node;
        for (const std::string &l : left)
        {
            report.push_back(label + ": " + l);
        }
    }
    GodotScene out;
    out.scene = res.head() + "\n" + nodes;
    out.textures = res.textures;
    out.report = name + " in Godot: ";
    if (report.empty())
    {
        out.report += "all of it carried.\n";
    }
    else
    {
        out.report += "not carried, or only about:\n";
        for (const std::string &r : report)
        {
            out.report += "- " + r + "\n";
        }
    }
    return out;
}

bool write_godot_scene(const ParticleSystemDef &def, const MeshSlots &meshes,
    const std::string &tscn_path, std::string &error)
{
    namespace fs = std::filesystem;
    fs::path path(tscn_path);
    if (path.extension() != ".tscn")
    {
        error = "a Godot scene's name ends in .tscn";
        return false;
    }
    GodotScene s = godot_scene(def, path.stem().string(), meshes);
    fs::path   folder = fs::absolute(path).parent_path();
    for (const auto &[from, name] : s.textures)
    {
        std::error_code e;
        fs::path        to = folder / name;
        if (!fs::exists(from, e))
        { // (an old file of that name may be there: it would not be this one)
            s.report += "- texture " + from + ": not found, not copied\n";
            continue;
        }
        if (!fs::equivalent(from, to, e))
        {
            fs::copy_file(from, to, fs::copy_options::overwrite_existing, e);
        }
        if (e)
        {
            s.report += "- texture " + from + ": cannot copy it beside the scene (" + e.message()
                + ")\n";
        }
    }
    for (const auto &[file, text] : { std::pair { path, s.scene },
             std::pair { fs::path(path).replace_extension(".report.txt"), s.report } })
    {
        std::ofstream f(file, std::ios::binary);
        f << text;
        f.close();
        if (!f)
        {
            error = "cannot write " + file.string();
            return false;
        }
    }
    return true;
}

} // namespace pp
