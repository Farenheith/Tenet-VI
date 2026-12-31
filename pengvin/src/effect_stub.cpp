// SPDX-License-Identifier: GPL-3.0-or-later
// Phase 3 of the port: the rewind's visual effect, drawn as an external overlay.
//
// The faithful path — the host's pre-upscale hook — only runs inside the upscale pass, and
// the owner plays at Native (ups=Off): three sessions registered the probe and it never fired
// once, which the host's own source confirms (run_pre_upscale_hooks is called from the
// upscale entry, nowhere else). The overlay path composites every frame through the layer
// system whatever the upscale setting is, so that is where the effect goes for now: the wave
// and the trail copies are drawn in screen space as a premultiplied RGBA layer the host blends
// over the finished picture.
//
// What an overlay cannot do, and the picture pays for it: there is no depth, so the tint and
// the copies do not hide behind walls and the sky is not left for last; the game's own pixels
// are out of reach, so the grading is an additive tint rather than the luma-preserving kind
// that keeps lights nearly white; and the wavefront's bend of the picture is gone. The trail
// copies come from the recorded poses (bone positions turned by the recorded rotation), not
// from spawned entities, so nothing is made and nothing is recorded as a copy. Car copies
// need an oriented box drawn per copy and follow after the owner has seen the player's.
//
// The pre-upscale probe stays registered: it is the door to the faithful version, and it
// fires — logging what a frame carries — the moment upscaling is switched on.
#include "natives.h"
#include "effect.h"
#include "pv_shim.h"
#include "poses.h"
#include "vk_effect.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <sstream>
#include <vector>

namespace effect {
namespace {

// ---- the probe for the faithful path (world api): stays until upscaling gives it work ----

std::atomic<uint64_t> g_probe_calls{0};
uint64_t g_probe_handle = 0;

void probe_frame(uintptr_t /*user*/, const pengvin_pre_upscale_frame_t* f) {
    const uint64_t n = ++g_probe_calls;
    // Every hook call draws the tint. tint_frame builds the pipeline on the first call and reuses
    // it after; it is fail-safe — if anything is missing it logs and leaves the frame untouched.
    vkeffect::tint_frame(f->device, reinterpret_cast<uintptr_t>(f->get_device_proc_addr),
                         reinterpret_cast<uintptr_t>(f->cmd), f->color_image,
                         f->color_width, f->color_height);
    if (n > 3 && n % 600 != 0)
        return;  // the first few calls, then about one log per ten seconds
    pv::logf("pre_upscale probe #%llu: size=%u device=%p physical=%p cmd=%p color=%llu %ux%u "
             "depth=%llu motion=%llu output=%llu proc=%s",
             static_cast<unsigned long long>(n), f->size,
             reinterpret_cast<void*>(f->device), reinterpret_cast<void*>(f->physical_device),
             reinterpret_cast<void*>(f->cmd),
             static_cast<unsigned long long>(f->color_image), f->color_width, f->color_height,
             static_cast<unsigned long long>(f->depth_image),
             static_cast<unsigned long long>(f->motion_image),
             static_cast<unsigned long long>(f->output_image),
             f->get_device_proc_addr ? "yes" : "no");
}

// ---- the settings, from Rewind-effet.txt beside the plugin, re-read at each rewind ----

Settings g_set;
std::wstring g_file;

void load() {
    // The port's shim opens both paths from wchar_t: the module's own directory is one.
    FILE* in = nullptr;
    if (_wfopen_s(&in, g_file.c_str(), L"rb") == 0 && in) {
        std::stringstream all;
        char chunk[4096];
        size_t n;
        while ((n = fread(chunk, 1, sizeof(chunk), in)) > 0)
            all.write(chunk, static_cast<std::streamsize>(n));
        fclose(in);
        g_set = parse(all.str());
        return;
    }
    if (in) fclose(in);
    g_set = Settings{};
    static const char kDefault[] =
        "# Rewind visual effect. Save this file: changes take effect on the next rewind, no reload needed.\n"
        "# French keys (effet, force_fond, nombre_copies, ecart, duree, fond, copie_*) are also accepted.\n"
        "effect = sandevistan        # sandevistan, basic or none\n"
        "style = edgerunners         # edgerunners, red or rgb (rainbow)\n"
        "background_strength = 75    # 0 = normal world, 100 = solid tint\n"
        "copies = 8                  # 0 to 16\n"
        "spacing = 0.45              # metres between two copies\n"
        "duration = 1.6              # seconds before a copy fades\n"
        "# Custom colours (RRGGBB): remove the leading #.\n"
        "#background = 00FF60\n#copy_start = 2090FF\n#copy_middle = 20E0E0\n#copy_end = 40FF80\n";
    FILE* out = nullptr;
    if (_wfopen_s(&out, g_file.c_str(), L"wb") == 0 && out) {
        fwrite(kDefault, 1, sizeof(kDefault) - 1, out);
        fclose(out);
    }
}

// ---- the trail: states left behind, aged and shown, exactly as upstream keeps them ----
// Each copy is a spawned ped of the player's model, held in its recorded pose: the pool makes
// them below the world, a rewind puts one in the trail, and the game draws it. The overlay's 2D
// capsules (k3DCopies off) are the fallback.

constexpr int kCapsules = 15;
struct Limb { uint16_t a, b; float ra, rb; };
// The bones that tell one person from another, from, to, and how thick there (metres).
constexpr Limb kLimbs[kCapsules] = {
    {1, 112, 0.152f, 0.138f}, {112, 113, 0.132f, 0.062f}, {113, 224, 0.055f, 0.085f}, {224, 250, 0.085f, 0.092f}, {115, 340, 0.048f, 0.048f},
    {115, 116, 0.042f, 0.036f}, {116, 117, 0.035f, 0.029f}, {117, 153, 0.030f, 0.035f},
    {340, 341, 0.042f, 0.036f}, {341, 342, 0.035f, 0.029f}, {342, 357, 0.030f, 0.035f},
    {2, 3, 0.105f, 0.080f}, {3, 4, 0.075f, 0.070f}, {38, 39, 0.105f, 0.080f}, {39, 40, 0.075f, 0.070f}};

struct Copy {
    Ped ped{};  // the spawned ped: waits below the world, or stands in the trail pose
    State then;
    double age = -1;  // seconds since it was left behind, under 0: not in use
    bool shown = false;
    float seen = 0;  // seconds since it came into sight
    float life = 1, clear = 0;  // seconds; metres the player must be away for it to show
};
Copy g_copies[kMostCopies];
Vector3 g_last{};
bool g_placed = false, g_running = false;
float g_world = 0;  // how far the world's colour has come in

// The copies are spawned peds of the player's model, held in their recorded pose and drawn by
// the game itself. Flip to false for the overlay's 2D capsules (the fallback).
constexpr bool k3DCopies = true;

int g_leaves = 0;         // diagnostic: copies left behind this rewind
bool g_toldCopy = false;  // diagnostic: a shown copy was reported once
int g_maxTrail = 0;       // diagnostic: most copies in sight at once
float g_maxAlpha = 0;     // diagnostic: highest alpha a copy ped reached

// Out of sight is underground: place() is the only thing that moves a copy ped, to its recorded
// state when it shows and to below the world when it does not.
void place(const Copy& c, bool show) {
    Vector3 at = c.then.pos;
    if (!show) at.z -= 40;
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(c.ped, at, FALSE, FALSE, FALSE, 0.0f);
    if (show && c.ped.valid()) ENTITY::SET_ENTITY_VISIBLE(c.ped, TRUE);
}
void hide(Copy& c) {
    c.age = -1;
    if (c.shown && c.ped.valid() && ENTITY::DOES_ENTITY_EXIST(c.ped)) place(c, false);
    c.shown = false;
}
void removeCopy(Copy& c) {
    if (c.ped.valid() && ENTITY::DOES_ENTITY_EXIST(c.ped)) ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&c.ped));
    c = {};
}

// The next one left behind: a copy ped that exists (the pool's), preferring a free one or the
// one that has been there the longest. It is moved out of the ground and turned to the recorded
// rotation; frame() holds its recorded pose.
void leave(int count, const State& then, float life, float clear) {
    Copy* best = nullptr;
    for (int i = 0; i < count; i++) {
        Copy& c = g_copies[i];
        if (!c.ped.valid() || !ENTITY::DOES_ENTITY_EXIST(c.ped)) continue;
        if (!best || (best->age >= 0 && (c.age < 0 || c.age > best->age))) best = &c;
    }
    if (!best) return;
    g_leaves++;
    best->then = then;
    best->age = 0;
    best->life = life;
    best->clear = clear;
    best->seen = 0;
    place(*best, best->shown = false);
    ENTITY::SET_ENTITY_ROTATION(best->ped, then.rot, 2, TRUE);
}

// Those in sight, a frame older. HERE: where what they are copies of is.
std::vector<Copy*> grow(int count, const Vector3& here, bool on, double dt) {
    std::vector<Copy*> trail;
    for (int i = 0; i < count; i++) {
        Copy& c = g_copies[i];
        if (c.age < 0) continue;
        c.age += dt;
        // Without the colour around them they would stand there as real ones.
        if (c.age > c.life || !on || g_world <= 0 || !ENTITY::DOES_ENTITY_EXIST(c.ped)) { hide(c); continue; }
        const bool show = distance(c.then.pos, here) > c.clear;
        if (show != c.shown) place(c, c.shown = show), c.seen = 0;
        c.seen += static_cast<float>(dt);
        if (show) trail.push_back(&c);
    }
    return trail;
}

void rgb(uint32_t c, float* out) { out[0] = (c >> 16 & 255) / 255.0f, out[1] = (c >> 8 & 255) / 255.0f, out[2] = (c & 255) / 255.0f; }

// U from 0, just left behind, to 1, the oldest.
void colourAt(float u, float* out) {
    if (g_set.rainbow) {
        const auto wave = [&](float shift) { return std::clamp(std::fabs(std::fmod(u * 5.0f + 3.5f + shift, 6.0f) - 3.0f) - 1.0f, 0.0f, 1.0f); };
        out[0] = wave(0), out[1] = wave(4), out[2] = wave(2);
        return;
    }
    float a[3], b[3];
    rgb(u < 0.5f ? g_set.from : g_set.middle, a), rgb(u < 0.5f ? g_set.middle : g_set.to, b);
    const float k = std::fmod(std::clamp(u, 0.0f, 0.999f) * 2, 1.0f);
    for (int i = 0; i < 3; i++) out[i] = a[i] + (b[i] - a[i]) * k;
}

void paintCopy(const Copy& c, float* colour) {
    const float u = static_cast<float>(c.age / c.life);
    colourAt(u, colour);
    // Comes in once its clothes and hair have settled, goes slowly, and all go with the world's colour.
    const auto gentle = [](float x) { x = std::clamp(x, 0.0f, 1.0f); return x * x * (3 - 2 * x); };
    colour[3] = 0.9f * gentle((c.seen - 0.05f) / 0.22f) * gentle((1 - u) * 1.3f) * gentle(g_world * 2);
}

// ---- the camera: the rewind's own when it has set one, the game's otherwise ----

struct View { Vector3 eye, ahead, right, up; float focal; };
struct Lens { Vector3 pos, rot; float fov; };  // radians, degrees
std::optional<Lens> g_lens;  // this frame only: frame() resets it

View viewNow() {
    Lens lens{CAM::GET_FINAL_RENDERED_CAM_COORD(), CAM::GET_FINAL_RENDERED_CAM_ROT(2), CAM::GET_FINAL_RENDERED_CAM_FOV()};
    if (g_lens) lens = *g_lens;
    const Vector3 rot = lens.rot;
    const Quat q = turnOf(rot), back{-q.x, -q.y, -q.z, q.w};
    const auto axis = [&](float x, float y, float z) { const Quat v = q * Quat{x, y, z, 0} * back; return Vector3{v.x, v.y, v.z}; };
    return {lens.pos, axis(0, 1, 0), axis(1, 0, 0), axis(0, 0, 1),
            0.5f / std::tan(lens.fov * 3.14159265f / 360)};
}

Vector3 rotVec(const Quat& q, const Vector3& v) {
    const Quat back{-q.x, -q.y, -q.z, q.w};
    const Quat r = q * Quat{v.x, v.y, v.z, 0} * back;
    return {r.x, r.y, r.z};
}

// ---- what the overlay draws: the picture, in the provider's hands ----
//
// Everything is stored the way the upstream shader saw it — across and up as metres one metre
// away times the focal, the radius the same way — so the provider only has to scale by the
// picture's height and place by its width, and frame() never needs to know the screen size.

struct Cap2 { float ax, ay, ar, bx, by, br; };  // across, up, and how thick, all in focal units
struct Copy2 { Cap2 caps[kCapsules]; int n = 0; float colour[4]; };
struct OvState {
    bool active = false;
    float wave = 0;                  // how far the colour has spread, 0 to 1
    float wr = 0, wg = 0, wb = 0;    // the world's colour
    float ws = 0;                    // and its strength
    bool have_player = false;        // the player is in front of the camera
    float psx = 0, psy = 0;          // where, in focal units
    float pdist = 1;                 // and how far away, in metres
    float focal = 1;
    std::vector<Copy2> copies;
};
std::mutex g_ov_lock;
OvState g_ovs;
uint64_t g_gen = 0;

// One capsule as a soft-edged bar of light: a dim body and, first, a wider brighter halo, the
// way the shader made a copy "of light: a dim body that keeps its folds, and a bright edge".
void drawCapsule(uint8_t* px, int w, int h, const Cap2& cp, float sr, float sg, float sb, float sa, float widen) {
    const float ax = cp.ax * h + w * 0.5f, ay = h * 0.5f - cp.ay * h;
    const float bx = cp.bx * h + w * 0.5f, by = h * 0.5f - cp.by * h;
    const float ar = cp.ar * h * widen, br = cp.br * h * widen;
    const float rad = std::max(ar, br) + 2.f;
    const int x0 = std::max(0, (int)std::floor(std::min(ax, bx) - rad));
    const int x1 = std::min(w, (int)std::ceil(std::max(ax, bx) + rad));
    const int y0 = std::max(0, (int)std::floor(std::min(ay, by) - rad));
    const int y1 = std::min(h, (int)std::ceil(std::max(ay, by) + rad));
    const float dx = bx - ax, dy = by - ay;
    const float len2 = dx * dx + dy * dy;
    for (int y = y0; y < y1; y++) {
        uint8_t* row = px + (size_t)y * w * 4;
        for (int x = x0; x < x1; x++) {
            const float fx = x + 0.5f, fy = y + 0.5f;
            float t = len2 > 1e-6f ? ((fx - ax) * dx + (fy - ay) * dy) / len2 : 0.f;
            t = std::clamp(t, 0.f, 1.f);
            const float cx = ax + dx * t, cy = ay + dy * t;
            const float r = ar + (br - ar) * t;
            const float ddx = fx - cx, ddy = fy - cy;
            const float d = std::sqrt(ddx * ddx + ddy * ddy);
            const float cov = std::clamp((r - d) / 1.5f + 0.5f, 0.f, 1.f);
            if (cov <= 0.004f) continue;
            const float s = sa * cov;
            uint8_t* p = row + (size_t)x * 4;
            const float da = p[3] / 255.f;
            p[0] = (uint8_t)std::clamp((sr * s + (p[0] / 255.f) * (1 - s)) * 255.f, 0.f, 255.f);
            p[1] = (uint8_t)std::clamp((sg * s + (p[1] / 255.f) * (1 - s)) * 255.f, 0.f, 255.f);
            p[2] = (uint8_t)std::clamp((sb * s + (p[2] / 255.f) * (1 - s)) * 255.f, 0.f, 255.f);
            p[3] = (uint8_t)std::clamp((s + da * (1 - s)) * 255.f, 0.f, 255.f);
        }
    }
}

// The host asks every frame, whatever the upscale setting: when there is nothing to show the
// answer is no and the layer costs nothing; when there is, the whole picture is filled here.
bool overlay_provider(uintptr_t /*user*/, uint32_t w, uint32_t h, pengvin_external_overlay_frame_t* out) {
    out->width = 0;
    out->height = 0;
    out->generation = 0;
    out->rgba_ptr = nullptr;
    out->rgba_len = 0;
    out->placement[0] = out->placement[1] = out->placement[2] = out->placement[3] = 0;
    OvState st;
    {
        std::lock_guard<std::mutex> lock(g_ov_lock);
        st = g_ovs;
    }
    if (!st.active || w == 0 || h == 0)
        return false;

    thread_local std::vector<uint8_t> buf;
    const size_t need = (size_t)w * h * 4;
    if (buf.size() != need) buf.resize(need);
    std::fill(buf.begin(), buf.end(), 0);
    uint8_t* px = buf.data();
    const float aspect = (float)w / (float)h;

    // The wave: the colour spreading from the player over the picture, a bright band at its
    // front, the corners pulled down. Without depth the spread is measured on the player's own
    // distance plane — right for where he is, approximate for what is nearer or farther.
    if (st.have_player && st.wave > 0.001f) {
        const float wave = st.wave;
        const float reach = 90.f * wave * wave * wave;
        const float soft = 0.6f + reach * 0.35f;
        const float outer = reach + soft * 0.5f;
        float tint[3] = {1.f + (st.wr - 1.f) * 0.42f, 1.f + (st.wg - 1.f) * 0.42f, 1.f + (st.wb - 1.f) * 0.42f};
        const float tl = 0.299f * tint[0] + 0.587f * tint[1] + 0.114f * tint[2];
        if (tl > 1e-4f) { tint[0] /= tl; tint[1] /= tl; tint[2] /= tl; }
        float bx0 = w * (0.5f + (st.psx - outer) / aspect);
        float bx1 = w * (0.5f + (st.psx + outer) / aspect);
        float by0 = h * (0.5f - st.psy - outer);
        float by1 = h * (0.5f - st.psy + outer);
        if (!std::isfinite(bx0) || !std::isfinite(bx1) || !std::isfinite(by0) || !std::isfinite(by1))
            bx0 = bx1 = by0 = by1 = 0.f;  // the player at a grazing angle: nothing of the wave is on the picture
        const int x0 = std::clamp((int)bx0, 0, (int)w), x1 = std::clamp((int)std::ceil(bx1), 0, (int)w);
        const int y0 = std::clamp((int)by0, 0, (int)h), y1 = std::clamp((int)std::ceil(by1), 0, (int)h);
        const float per_m = st.pdist / st.focal;  // metres per focal unit at the player
        for (int y = y0; y < y1; y++) {
            const float v = (y + 0.5f) / h;
            const float dv = v - 0.5f + st.psy;
            uint8_t* row = px + (size_t)y * w * 4;
            for (int x = x0; x < x1; x++) {
                const float u = (x + 0.5f) / w;
                const float du = (u - 0.5f) * aspect - st.psx;
                const float away = per_m * std::sqrt(du * du + dv * dv);
                float t = std::clamp((outer - away) / soft, 0.f, 1.f);
                const float in_ = t * t * (3.f - 2.f * t);
                if (in_ <= 0.001f) continue;
                const float front = in_ * (1.f - in_) * 4.f * (1.f - wave);
                const float k = st.ws * in_;
                const float mx = u - 0.5f, my = v - 0.5f;
                const float vig = std::clamp((mx * mx + my * my) * 0.7f, 0.f, 1.f);
                const float a = k * 0.65f;
                const float glow = front * 0.25f;
                uint8_t* p = row + (size_t)x * 4;
                p[0] = (uint8_t)std::clamp((tint[0] * a * (1.f - vig) + st.wr * glow) * 255.f, 0.f, 255.f);
                p[1] = (uint8_t)std::clamp((tint[1] * a * (1.f - vig) + st.wg * glow) * 255.f, 0.f, 255.f);
                p[2] = (uint8_t)std::clamp((tint[2] * a * (1.f - vig) + st.wb * glow) * 255.f, 0.f, 255.f);
                p[3] = (uint8_t)std::clamp(a * 255.f, 0.f, 255.f);
            }
        }
    }

    // The capsule trail copies are removed: they read as faceted little men, not the player, and
    // the user would rather have the wave alone than capsule figures. Faithful copies need a
    // spawned ped (blocked on the spawn fix), so the overlay is the wave and nothing else now.
    // The trail recording and capsule projection in frame() stay put — harmless, and the pose
    // data is what real copies will draw from when the spawn is re-landed.

    out->width = w;
    out->height = h;
    out->generation = ++g_gen;
    out->rgba_ptr = buf.data();
    out->rgba_len = buf.size();
    out->placement[0] = 0.f, out->placement[1] = 0.f, out->placement[2] = 1.f, out->placement[3] = 1.f;
    return true;
}

}  // namespace

Settings parse(const std::string& text) {
    Settings s;
    std::istringstream lines(text);
    for (std::string line; std::getline(lines, line);) {
        line = line.substr(0, line.find('#'));
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const auto trim = [](std::string v) {
            const size_t a = v.find_first_not_of(" \t\r"), b = v.find_last_not_of(" \t\r");
            return a == std::string::npos ? std::string() : v.substr(a, b - a + 1);
        };
        const std::string key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        const auto colour = [&](uint32_t& to) {
            char* end = nullptr;
            const unsigned long v = strtoul(value.c_str(), &end, 16);
            if (value.size() == 6 && end && !*end) to = static_cast<uint32_t>(v);
        };
        const auto number = [&](float least, float most, float& to) {
            char* end = nullptr;
            const float v = strtof(value.c_str(), &end);
            if (end != value.c_str() && std::isfinite(v)) to = std::clamp(v, least, most);
        };
        if (key == "effect" || key == "effet") s.kind = (value == "none" || value == "aucun") ? Kind::None : (value == "basic" || value == "basique") ? Kind::Basic : Kind::Sandevistan;
        else if (key == "style") {
            s.rainbow = value == "rgb";
            if (value == "red" || value == "rouge") s.world = 0xFF2020, s.from = 0xFFD020, s.middle = 0xFF7010, s.to = 0xFF1030;
        } else if (key == "background" || key == "fond") colour(s.world);
        else if (key == "copy_start" || key == "copie_debut") colour(s.from);
        else if (key == "copy_middle" || key == "copie_milieu") colour(s.middle);
        else if (key == "copy_end" || key == "copie_fin") colour(s.to);
        else if (key == "background_strength" || key == "force_fond") { float v = s.worldStrength * 100; number(0, 100, v), s.worldStrength = v / 100; }
        else if (key == "copies" || key == "nombre_copies") { float v = static_cast<float>(s.copies); number(0, kMostCopies, v), s.copies = static_cast<int>(v); }
        else if (key == "spacing" || key == "ecart") number(0.1f, 5, s.spacing);
        else if (key == "duration" || key == "duree") number(0.2f, 10, s.life);
    }
    return s;
}

void install(HMODULE module) {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(module, path, MAX_PATH);
    g_file = path;
    g_file = g_file.substr(0, g_file.find_last_of(L"\\/") + 1) + L"Rewind-effet.txt";
    load();
    const pengvin_host_api_t* h = pv::host();
    if (h && h->gpu_ext.set_external_overlay) {
        h->gpu_ext.set_external_overlay(h->gpu_ext.ctx, &overlay_provider, 0);
        pv::log("rewind effect: the overlay is in — the wave and the trail copies draw over the picture at any upscale setting");
    } else {
        pv::log("rewind effect: this host has no external overlay; the effect stays off");
    }
    if (h && h->world.register_pre_upscale) {
        g_probe_handle = h->world.register_pre_upscale(h->world.ctx, &probe_frame, 0);
        if (g_probe_handle)
            pv::logf("pre_upscale probe registered (handle %llu); the faithful depth-aware effect waits on it",
                     static_cast<unsigned long long>(g_probe_handle));
        else
            pv::log("pre_upscale probe: the host refused the registration");
    } else {
        pv::log("pre_upscale probe: this host has no pre-upscale hook");
    }
}

void uninstall() {
    const pengvin_host_api_t* h = pv::host();
    if (h && h->gpu_ext.set_external_overlay)
        h->gpu_ext.set_external_overlay(h->gpu_ext.ctx, nullptr, 0);
    if (h && h->world.unregister_pre_upscale && g_probe_handle)
        h->world.unregister_pre_upscale(h->world.ctx, g_probe_handle);
    g_probe_handle = 0;
    {
        std::lock_guard<std::mutex> lock(g_ov_lock);
        g_ovs = OvState{};
    }
}

// Making a ped waits for the game: in a script of its own, so that the recording goes on. They
// then wait, unseen, below the world, until a rewind puts one in the trail.
void makeCopies() {
    uint64_t dressed = 0;
    double again = 0;
    for (;; WAIT(250)) {
        const Ped me = PLAYER::PLAYER_PED_ID();
        const double t = GetTickCount64() / 1000.0;
        if (g_running || !me.valid() || ENTITY::IS_ENTITY_DEAD(me) || PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) || t < again) continue;
        const uint64_t model = vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, me);
        int made = 0;
        for (int i = 0; i < kMostCopies && !g_running; i++) {
            Copy& c = g_copies[i];
            const bool there = c.ped.valid() && ENTITY::DOES_ENTITY_EXIST(c.ped);
            if (there && (model != dressed || i >= g_set.copies) && c.age < 0) {
                removeCopy(c);
            } else if (there) continue;
            if (i >= g_set.copies || c.age >= 0) continue;
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, TRUE);
            const uint32_t outfit = outfitSave(me);
            Ped spawn{};
            const BOOL ok = spawnPedOutfit(model, Vector3{at.x, at.y, at.z - 40}, 0, outfit, &spawn);
            if (outfit) outfitRelease(outfit);
            if (spawn.valid() && ok) {
                c = {};
                c.ped = spawn;
                ENTITY::SET_ENTITY_COLLISION(spawn, FALSE, FALSE, FALSE);
                ENTITY::FREEZE_ENTITY_POSITION(spawn, TRUE);
                ENTITY::SET_ENTITY_INVINCIBLE(spawn, TRUE);
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(spawn, TRUE);
                made++;
            } else if (spawn.valid()) {
                // Spawned but not dressed -- a rewind began while the look was loading, or the game
                // refused it. Drop it so the pool remakes a dressed copy later, instead of leaving a
                // bare ped that could end up standing in a trail.
                ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&spawn));
            }
            if (!ok) {
                pv::log("rewind effect: the effect could not make a copy of the player");
                again = t + 10;
                break;
            }
        }
        if (made > 0)
            pv::logf("rewind effect: the pool made %d copy peds of the player, model %llx", made,
                     static_cast<unsigned long long>(model));
        dressed = model;
    }
}

void begin() {
    load();
    g_running = true, g_placed = false;
    g_leaves = 0, g_toldCopy = false, g_maxTrail = 0, g_maxAlpha = 0;
}

void end() {
    g_running = false;
    pv::logf("rewind effect: the trail fades by itself: %d copies left behind, %s, max %d in sight at once, max alpha %.2f",
             g_leaves, g_toldCopy ? "one came into sight" : "none came into sight", g_maxTrail, g_maxAlpha);
}

// True while a rewind is running. The copy-dressing script checks this so an outfit load still
// in flight stops instead of running into the rewind restoring the world underneath it.
bool rewinding() { return g_running; }

Kind kind() { return g_set.kind; }

bool owns(const Entity& e) {
    for (const Copy& c : g_copies) if (c.ped.valid() && c.ped == e) return true;
    return false;
}  // one of the copies: never recorded

void seeFrom(const Vector3& pos, const Vector3& rot, float fov) { g_lens = Lens{pos, rot, fov}; }

void frame(Ped player, const State* then, const State* car, double dt) {
    const bool on = g_set.kind == Kind::Sandevistan;
    const float goal = on && then ? 1.0f : 0.0f, step = static_cast<float>(dt) * 1.5f;
    g_world += std::clamp(goal - g_world, -step, step);
    if (on && then && !then->vehicle.valid() && then->pose && (!g_placed || distance(then->pos, g_last) >= g_set.spacing)) {
        leave(g_set.copies, *then, g_set.life, 0.45f);
        g_last = then->pos, g_placed = true;
    }
    const Vector3 here = then ? then->pos : ENTITY::GET_ENTITY_COORDS(player, TRUE);
    std::vector<Copy*> trail = grow(g_set.copies, here, on, dt);
    g_maxTrail = std::max(g_maxTrail, static_cast<int>(trail.size()));

    // Hold the recorded pose on every copy ped in use. The rewind calls poses::show() right
    // after frame(), and that is what makes them take it.
    for (const Copy& c : g_copies) if (c.age >= 0 && c.ped.valid()) poses::hold(c.ped, c.then.pose, 1);

    OvState st;
    st.active = g_world > 0.001f || !trail.empty();
    if (st.active) {
        st.wave = g_world;
        float col[3];
        rgb(g_set.world, col);
        st.wr = col[0], st.wg = col[1], st.wb = col[2];
        st.ws = g_set.worldStrength;
        const View view = viewNow();
        st.focal = view.focal;
        // Where the player is on the picture, and how far: the wave spreads from there.
        {
            const Vector3 d{here.x - view.eye.x, here.y - view.eye.y, here.z - view.eye.z};
            const float rx = d.x * view.right.x + d.y * view.right.y + d.z * view.right.z;
            const float ry = d.x * view.up.x + d.y * view.up.y + d.z * view.up.z;
            const float rz = d.x * view.ahead.x + d.y * view.ahead.y + d.z * view.ahead.z;
            if (rz >= kNear) {
                st.have_player = true;
                st.psx = rx * view.focal / rz, st.psy = ry * view.focal / rz, st.pdist = rz;
            }
        }
        // Each copy: its recorded bones, turned by its recorded rotation, projected the way
        // the upstream shader projected them. A copy whose pose could not be read still gets
        // a standing bar, so the trail never silently loses one of its own.
        st.copies.clear();
        st.copies.reserve(trail.size());
        for (Copy* c : trail) {
            Copy2 c2;
            paintCopy(*c, c2.colour);
            const Pose* pose = c->then.pose.get();
            const Quat rot = pose ? turnOf(c->then.rot) : Quat{0, 0, 0, 1};
            const auto boneAt = [&](uint16_t id, Vector3& out) -> bool {
                if (!pose || !pose->boneIds) return false;
                const auto& ids = *pose->boneIds;
                const size_t n = std::min(ids.size(), pose->bones.size());
                for (size_t r = 0; r < n; r++) {
                    if (ids[r] != id) continue;
                    const Bone& b = pose->bones[r];
                    if (unread(b)) return false;
                    const Vector3 o{b.p[0], b.p[1], b.p[2]};
                    const Vector3 t = rotVec(rot, o);
                    out = Vector3{c->then.pos.x + t.x, c->then.pos.y + t.y, c->then.pos.z + t.z};
                    return true;
                }
                return false;
            };
            for (int i = 0; i < kCapsules; i++) {
                Vector3 wa, wb;
                const bool oka = boneAt(kLimbs[i].a, wa);
                const bool okb = boneAt(kLimbs[i].b, wb);
                if (!oka && !okb) continue;
                if (!oka) wa = wb;
                if (!okb) wb = wa;
                float sax, say, sar, sbx, sby, sbr;
                const auto proj = [&](const Vector3& p, float& sx, float& sy, float& r, float thick) -> bool {
                    const Vector3 d{p.x - view.eye.x, p.y - view.eye.y, p.z - view.eye.z};
                    const float rx = d.x * view.right.x + d.y * view.right.y + d.z * view.right.z;
                    const float ry = d.x * view.up.x + d.y * view.up.y + d.z * view.up.z;
                    const float rz = d.x * view.ahead.x + d.y * view.ahead.y + d.z * view.ahead.z;
                    if (rz < kNear) return false;
                    sx = rx * view.focal / rz, sy = ry * view.focal / rz, r = thick * view.focal / rz;
                    return true;
                };
                if (!proj(wa, sax, say, sar, kLimbs[i].ra)) continue;
                if (!proj(wb, sbx, sby, sbr, kLimbs[i].rb)) continue;
                Cap2& cp = c2.caps[c2.n++];
                cp.ax = sax, cp.ay = say, cp.ar = sar, cp.bx = sbx, cp.by = sby, cp.br = sbr;
            }
            if (c2.n == 0) {
                float sax, say, sar, sbx, sby, sbr;
                const Vector3 head{c->then.pos.x, c->then.pos.y, c->then.pos.z + 1.7f};
                const auto proj = [&](const Vector3& p, float& sx, float& sy, float& r, float thick) -> bool {
                    const Vector3 d{p.x - view.eye.x, p.y - view.eye.y, p.z - view.eye.z};
                    const float rx = d.x * view.right.x + d.y * view.right.y + d.z * view.right.z;
                    const float ry = d.x * view.up.x + d.y * view.up.y + d.z * view.up.z;
                    const float rz = d.x * view.ahead.x + d.y * view.ahead.y + d.z * view.ahead.z;
                    if (rz < kNear) return false;
                    sx = rx * view.focal / rz, sy = ry * view.focal / rz, r = thick * view.focal / rz;
                    return true;
                };
                if (proj(c->then.pos, sax, say, sar, 0.30f) && proj(head, sbx, sby, sbr, 0.22f)) {
                    Cap2& cp = c2.caps[c2.n++];
                    cp.ax = sax, cp.ay = say, cp.ar = sar, cp.bx = sbx, cp.by = sby, cp.br = sbr;
                }
            }
            if (c2.n > 0 && c2.colour[3] > 0.004f) st.copies.push_back(c2);
        }
        if (k3DCopies) {
            // The peds are the copies now: the game draws them, so drop the 2D capsules the loop
            // above just built and fade the peds instead, with the same curve.
            st.copies.clear();
            for (Copy* c : trail) {
                float col[4];
                paintCopy(*c, col);
                g_maxAlpha = std::max(g_maxAlpha, col[3]);
                if (c->ped.valid() && ENTITY::DOES_ENTITY_EXIST(c->ped))
                    ENTITY::SET_ENTITY_ALPHA(c->ped, static_cast<int>(col[3] * 255), FALSE);
            }
            if (!g_toldCopy && !trail.empty()) {
                g_toldCopy = true;
                Copy* c = trail[0];
                const Vector3 at = ENTITY::GET_ENTITY_COORDS(c->ped, TRUE);
                float col[4];
                paintCopy(*c, col);
                const Vector3 d{at.x - view.eye.x, at.y - view.eye.y, at.z - view.eye.z};
                const float fwd = d.x * view.ahead.x + d.y * view.ahead.y + d.z * view.ahead.z;
                pv::logf("rewind effect: copy diag: %d in the trail; first ped %llx:%llx exists=%d visible=%d"
                         " at %.1f %.1f %.1f, want %.1f %.1f %.1f, fwd %.1f, pose=%d alpha=%.2f",
                         static_cast<int>(trail.size()),
                         static_cast<unsigned long long>(c->ped.a), static_cast<unsigned long long>(c->ped.b),
                         ENTITY::DOES_ENTITY_EXIST(c->ped), ENTITY::IS_ENTITY_VISIBLE(c->ped),
                         at.x, at.y, at.z, c->then.pos.x, c->then.pos.y, c->then.pos.z,
                         fwd, c->then.pose ? 1 : 0, col[3]);
            }
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_ov_lock);
        g_ovs = st;
    }
    g_lens.reset();
}

}  // namespace effect