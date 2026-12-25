#include "main.h"
#include "natives.h"

#include "effect.h"
#include "poses.h"

#include <d3d12.h>
#include <d3dcompiler.h>

#include <cstdio>
#include <fstream>
#include <mutex>
#include <sstream>

#pragma comment(lib, "d3dcompiler.lib")

namespace effect {
namespace {

// ---- What the shader is told ----

constexpr int kCapsules = 15;
struct Capsule { float ax, ay, bx, by, ra, rb, pad[2]; };  // pixels; ra 0: none
struct Body { float box[4], colour[4]; Capsule caps[kCapsules]; };  // colour[3]: how much of it is left
struct Scene {
    float world[4];  // colour, strength
    float width, height, count, nearer;  // nearer: copies between the eye and the player
    Body bodies[kMostCopies + 1];  // the player first, then the copies, the nearest first
};

const char kShader[] = R"(
struct Capsule { float4 ab; float4 r; };
struct Body { float4 box; float4 colour; Capsule caps[15]; };
cbuffer Scene : register(b0) { float4 world; float4 size; Body bodies[17]; };
Texture2D<float4> scene : register(t0);
float4 vs(uint id : SV_VertexID) : SV_Position { return float4(id == 1 ? 3 : -1, id == 2 ? -3 : 1, 0, 1); }
// How far P is outside the body, in pixels; under 0 inside.
float away(int b, float2 p) {
    float best = 1e6;
    float4 box = bodies[b].box;
    if (p.x < box.x || p.y < box.y || p.x > box.z || p.y > box.w) return best;
    for (int i = 0; i < 15; i++) {
        float4 r = bodies[b].caps[i].r;
        if (r.x <= 0) continue;
        float2 a = bodies[b].caps[i].ab.xy, d = bodies[b].caps[i].ab.zw - a, q = p - a;
        float h = saturate(dot(q, d) / max(dot(d, d), 1e-3));
        best = min(best, length(q - d * h) - lerp(r.x, r.y, h));
    }
    return best;
}
float4 ps(float4 at : SV_Position) : SV_Target {
    float4 c = scene.Load(int3(at.xy, 0));
    float light = dot(c.rgb, float3(0.299, 0.587, 0.114));
    float3 tinted = world.rgb * pow(light, 1.5) * 0.75;
    float soft = size.y / 360, left = 1;
    float3 sum = 0;
    // From the nearest to the farthest; the player, who keeps their colours, comes after size.w of the copies.
    for (int i = 0; i < (int)size.z && left > 0.01; i++) {
        int b = i < (int)size.w ? i + 1 : i == (int)size.w ? 0 : i;
        float d = away(b, at.xy);
        if (d > 1e5) continue;
        float in_ = smoothstep(soft, -soft, d);
        if (b == 0) {
            sum += c.rgb * in_ * left;
            left *= 1 - in_;
            continue;
        }
        float3 k = bodies[b].colour.rgb;
        // Three flat tones, like a drawing, that still follow the folds of the clothes.
        float3 tone = k * 0.45;
        tone = lerp(tone, k, smoothstep(0.10, 0.16, light));
        tone = lerp(tone, lerp(k, 1, 0.55), smoothstep(0.42, 0.50, light));
        sum += k * exp(-max(d, 0) / (soft * 3)) * (1 - in_) * bodies[b].colour.a * left * 0.35;
        in_ *= bodies[b].colour.a;
        sum += tone * in_ * left;
        left *= 1 - in_;
    }
    return float4(sum + lerp(c.rgb, tinted, world.a) * left, c.a);
}
)";

// ---- The graphics card's side: on the thread that presents ----

std::mutex g_sceneLock;
constexpr int kLate = 12;
Scene g_scenes[kLate];  // the last ones: the picture that goes out was made a few frames ago
int g_newest = 0;
float g_late = 0;

constexpr int kRing = 8;  // pictures the card may be behind by
constexpr UINT64 kSlot = (sizeof(Scene) + 255) & ~UINT64{255};
struct Gpu {
    ID3D12Device* device = nullptr;
    ID3D12RootSignature* root = nullptr;
    ID3D12PipelineState* pipe = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    ID3D12Resource *copy = nullptr, *told = nullptr;
    uint8_t* map = nullptr;
    int width = 0, height = 0, slot = 0;
    uint32_t format = 0;
    bool failed = false;
} g_gpu;
int g_present;

template <class T> void drop(T*& p) { if (p) p->Release(); p = nullptr; }
void dropAll() {
    drop(g_gpu.pipe), drop(g_gpu.root), drop(g_gpu.heap), drop(g_gpu.copy), drop(g_gpu.told);
    g_gpu = {};
}

bool compile(const char* entry, const char* target, ID3DBlob** out) {
    ID3DBlob* errors = nullptr;
    const HRESULT hr = D3DCompile(kShader, sizeof(kShader) - 1, nullptr, nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, out, &errors);
    if (errors) {
        if (FAILED(hr)) logLine((std::string("Rewind: the effect's shader: ") + static_cast<const char*>(errors->GetBufferPointer())).c_str());
        errors->Release();
    }
    return SUCCEEDED(hr);
}

bool build(const VhPresent* p) {
    auto* device = static_cast<ID3D12Device*>(p->device);
    g_gpu.device = device, g_gpu.width = p->width, g_gpu.height = p->height, g_gpu.format = p->format;
    D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 1, 0, 0, 0};
    D3D12_ROOT_PARAMETER params[2]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE, params[1].DescriptorTable = {1, &range};
    const D3D12_ROOT_SIGNATURE_DESC rd{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
    const auto serialize = reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(GetProcAddress(GetModuleHandleW(L"d3d12.dll"), "D3D12SerializeRootSignature"));
    ID3DBlob *sig = nullptr, *vs = nullptr, *ps = nullptr;
    bool ok = serialize && SUCCEEDED(serialize(&rd, D3D_ROOT_SIGNATURE_VERSION_1, &sig, nullptr)) &&
              SUCCEEDED(device->CreateRootSignature(0, sig->GetBufferPointer(), sig->GetBufferSize(), IID_PPV_ARGS(&g_gpu.root))) &&
              compile("vs", "vs_5_0", &vs) && compile("ps", "ps_5_0", &ps);
    if (ok) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC d{};
        d.pRootSignature = g_gpu.root;
        d.VS = {vs->GetBufferPointer(), vs->GetBufferSize()}, d.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        d.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        d.SampleMask = UINT_MAX;
        d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID, d.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        d.NumRenderTargets = 1, d.RTVFormats[0] = static_cast<DXGI_FORMAT>(p->format), d.SampleDesc.Count = 1;
        ok = SUCCEEDED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&g_gpu.pipe)));
    }
    drop(sig), drop(vs), drop(ps);
    D3D12_DESCRIPTOR_HEAP_DESC hd{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    ok = ok && SUCCEEDED(device->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&g_gpu.heap)));
    D3D12_HEAP_PROPERTIES card{D3D12_HEAP_TYPE_DEFAULT}, up{D3D12_HEAP_TYPE_UPLOAD};
    D3D12_RESOURCE_DESC picture = static_cast<ID3D12Resource*>(p->backBuffer)->GetDesc();
    picture.Flags = D3D12_RESOURCE_FLAG_NONE;
    ok = ok && SUCCEEDED(device->CreateCommittedResource(&card, D3D12_HEAP_FLAG_NONE, &picture, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr, IID_PPV_ARGS(&g_gpu.copy)));
    D3D12_RESOURCE_DESC buffer{D3D12_RESOURCE_DIMENSION_BUFFER, 0, kSlot * kRing, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0}, D3D12_TEXTURE_LAYOUT_ROW_MAJOR, D3D12_RESOURCE_FLAG_NONE};
    ok = ok && SUCCEEDED(device->CreateCommittedResource(&up, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_GENERIC_READ, nullptr, IID_PPV_ARGS(&g_gpu.told))) &&
         SUCCEEDED(g_gpu.told->Map(0, nullptr, reinterpret_cast<void**>(&g_gpu.map)));
    if (ok) {
        D3D12_SHADER_RESOURCE_VIEW_DESC view{};
        view.Format = static_cast<DXGI_FORMAT>(p->format), view.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        view.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING, view.Texture2D.MipLevels = 1;
        device->CreateShaderResourceView(g_gpu.copy, &view, g_gpu.heap->GetCPUDescriptorHandleForHeapStart());
    }
    char line[128];
    snprintf(line, sizeof(line), "Rewind: the effect's drawing is %s (%dx%d, format %u)", ok ? "ready" : "OFF", p->width, p->height, p->format);
    logLine(line);
    return ok;
}

void onPresent(const VhPresent* p, void*) {
    Scene scene;
    {
        std::lock_guard<std::mutex> lock(g_sceneLock);
        const int back = g_late >= 0 ? std::clamp(static_cast<int>(std::lround(g_late)), 0, kLate - 1) : 0;
        scene = g_scenes[(g_newest + kLate - back) % kLate];
        if (scene.count <= 0) return;
        if (g_late < 0) {
            const Scene& prev = g_scenes[(g_newest + kLate - 1) % kLate];
            const float lead = -g_late;
            if (prev.count > 0) {
                for (int i = 0; i < kCapsules; i++) {
                    Capsule& c = scene.bodies[0].caps[i];
                    const Capsule& o = prev.bodies[0].caps[i];
                    if (c.ra <= 0 || o.ra <= 0) continue;
                    const float dax = c.ax - o.ax, day = c.ay - o.ay, dbx = c.bx - o.bx, dby = c.by - o.by;
                    if (std::fabs(dax) > 0.12f || std::fabs(day) > 0.12f || std::fabs(dbx) > 0.12f || std::fabs(dby) > 0.12f) continue;
                    c.ax += dax * lead, c.ay += day * lead, c.bx += dbx * lead, c.by += dby * lead;
                    c.ra = std::max(0.002f, c.ra + (c.ra - o.ra) * lead);
                    c.rb = std::max(0.002f, c.rb + (c.rb - o.rb) * lead);
                }
            }
        }
    }
    if (g_gpu.device != p->device || g_gpu.width != p->width || g_gpu.height != p->height || g_gpu.format != p->format) {
        // shortcut: what the old size used is not given back, the card may still be reading it; upgrade with a fence if windows get resized a lot
        g_gpu = {};
        g_gpu.failed = !build(p);
    }
    if (g_gpu.failed) return;
    // Places come in heights of the screen, across from its middle, down from its top.
    const float w = static_cast<float>(p->width), h = static_cast<float>(p->height);
    scene.width = w, scene.height = h;
    for (int b = 0; b < static_cast<int>(scene.count); b++) {
        Body& body = scene.bodies[b];
        float box[4] = {1e6f, 1e6f, -1e6f, -1e6f};
        for (Capsule& c : body.caps) {
            if (c.ra <= 0) continue;
            c.ax = w / 2 + c.ax * h, c.bx = w / 2 + c.bx * h, c.ay *= h, c.by *= h, c.ra *= h, c.rb *= h;
            const float r = std::max(c.ra, c.rb) + h / 40;
            box[0] = std::min({box[0], c.ax - r, c.bx - r}), box[1] = std::min({box[1], c.ay - r, c.by - r});
            box[2] = std::max({box[2], c.ax + r, c.bx + r}), box[3] = std::max({box[3], c.ay + r, c.by + r});
        }
        memcpy(body.box, box, sizeof(box));
    }
    const UINT64 at = kSlot * (g_gpu.slot++ % kRing);
    memcpy(g_gpu.map + at, &scene, sizeof(scene));
    auto* list = static_cast<ID3D12GraphicsCommandList*>(p->commandList);
    auto* back = static_cast<ID3D12Resource*>(p->backBuffer);
    const auto turn = [&](ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        list->ResourceBarrier(1, &b);
    };
    turn(back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
    turn(g_gpu.copy, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST);
    list->CopyResource(g_gpu.copy, back);
    turn(g_gpu.copy, D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    turn(back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list->SetGraphicsRootSignature(g_gpu.root);
    list->SetPipelineState(g_gpu.pipe);
    list->SetDescriptorHeaps(1, &g_gpu.heap);
    list->SetGraphicsRootConstantBufferView(0, g_gpu.told->GetGPUVirtualAddress() + at);
    list->SetGraphicsRootDescriptorTable(1, g_gpu.heap->GetGPUDescriptorHandleForHeapStart());
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
}

// ---- The copies: on the script thread ----

struct Copy {
    Ped ped;
    State then;
    double age = -1;  // seconds since it was left behind, under 0: not in use
    bool shown = false;
};
std::wstring g_file;
Settings g_set;
Copy g_copies[kMostCopies];
Vector3 g_last;
float g_world = 0;  // how far the world's colour has come in
bool g_running, g_placed;

// The bones the outline is made of, from, to, and how thick there (metres). Read in game: the two heroes' own skeleton.
struct Limb { uint16_t a, b; float ra, rb; };
constexpr Limb kLimbs[kCapsules] = {
    {1, 112, 0.152f, 0.138f}, {112, 113, 0.132f, 0.062f}, {113, 224, 0.055f, 0.085f}, {224, 250, 0.085f, 0.092f}, {115, 340, 0.048f, 0.048f},
    {115, 116, 0.042f, 0.036f}, {116, 117, 0.035f, 0.029f}, {117, 153, 0.030f, 0.035f},
    {340, 341, 0.042f, 0.036f}, {341, 342, 0.035f, 0.029f}, {342, 357, 0.030f, 0.035f},
    {2, 3, 0.105f, 0.080f}, {3, 4, 0.075f, 0.070f}, {38, 39, 0.105f, 0.080f}, {39, 40, 0.075f, 0.070f}};

// The camera. The game's own native for this is a few centimetres off the picture.
struct View {
    Vector3 eye, ahead, right, up;
    float focal;  // heights of the screen for a metre one metre away
};
View viewNow() {
    const Vector3 rot = CAM::GET_FINAL_RENDERED_CAM_ROT(2);  // in radians, the angle of view in degrees
    const Quat q = turnOf(rot), back{-q.x, -q.y, -q.z, q.w};
    const auto axis = [&](float x, float y, float z) { const Quat v = q * Quat{x, y, z, 0} * back; return Vector3{v.x, v.y, v.z}; };
    return {CAM::GET_FINAL_RENDERED_CAM_COORD(), axis(0, 1, 0), axis(1, 0, 0), axis(0, 0, 1),
            0.5f / std::tan(CAM::GET_FINAL_RENDERED_CAM_FOV() * 3.14159265f / 360)};
}

// Where the game itself has the bones: it draws a hero a little smaller than the recorded skeleton.
bool outline(Ped ped, const View& view, Body& out, float widen = 1.0f) {
    struct Point { float x = 0, y = 0, scale = 0; };
    const auto find = [&](uint16_t id) {
        const Vector3 at = ENTITY::GET_WORLD_POSITION_OF_ENTITY_BONE(ped, id);
        const float x = at.x - view.eye.x, y = at.y - view.eye.y, z = at.z - view.eye.z;
        const auto along = [&](const Vector3& a) { return x * a.x + y * a.y + z * a.z; };
        const float depth = along(view.ahead);
        if (!(depth > 0.2f)) return Point{};
        return Point{along(view.right) * view.focal / depth, 0.5f - along(view.up) * view.focal / depth, view.focal / depth};
    };
    bool any = false;
    for (int i = 0; i < kCapsules; i++) {
        const Point a = find(kLimbs[i].a), b = find(kLimbs[i].b);
        if (a.scale <= 0 || b.scale <= 0) continue;
        out.caps[i] = {a.x, a.y, b.x, b.y, kLimbs[i].ra * widen * a.scale, kLimbs[i].rb * widen * b.scale, {}};
        any = true;
    }
    return any;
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

// Out of sight is under the ground: made invisible, the game lets them fade, ten times too slowly during a rewind.
void place(const Copy& c, bool show) {
    Vector3 at = c.then.pos;
    if (!show) at.z -= 40;
    ENTITY::SET_ENTITY_COORDS_NO_OFFSET(c.ped, at, FALSE, FALSE, FALSE, 0.0f);
}
void hide(Copy& c) {
    c.age = -1;
    if (c.shown && ENTITY::DOES_ENTITY_EXIST(c.ped)) place(c, false);
    c.shown = false;
}

// Making a ped waits for the game: in a script of its own, so that the recording goes on. They then wait, unseen.
void keepCopies() {
    uint64_t dressed = 0;
    double again = 0;
    for (;; WAIT(250)) {
        const Ped me = PLAYER::PLAYER_PED_ID();
        const double t = GetTickCount64() / 1000.0;
        if (g_running || g_set.kind != Kind::Sandevistan || !me.valid() || ENTITY::IS_ENTITY_DEAD(me) || PED::IS_PED_IN_ANY_VEHICLE(me, FALSE, FALSE, FALSE) || t < again) continue;
        const uint64_t model = vh::invoke<uint64_t>(0x6DEF2C9A2589560Cull, me);
        VhWornPiece worn[64];
        uint64_t look = model;
        const int pieces = std::min(pedWorn(me, worn, 64), 64);
        for (int i = 0; i < pieces; i++) look = look * 1099511628211ull ^ worn[i].item;
        for (int i = 0; i < kMostCopies && !g_running; i++) {
            Copy& c = g_copies[i];
            const bool there = c.ped.valid() && ENTITY::DOES_ENTITY_EXIST(c.ped);
            if (there && (look != dressed || i >= g_set.copies) && c.age < 0) {
                ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&c.ped));
                c = {};
            } else if (there) continue;
            if (i >= g_set.copies || c.age >= 0) continue;
            const Vector3 at = ENTITY::GET_ENTITY_COORDS(me, TRUE);
            const uint32_t outfit = outfitSave(me);
            Ped made{};
            const bool ok = spawnPedOutfit(model, Vector3{at.x, at.y, at.z - 40}, 0, outfit, &made);
            if (outfit) outfitRelease(outfit);
            if (made.valid()) {
                c = {};
                c.ped = made;
                ENTITY::SET_ENTITY_COLLISION(made, FALSE, FALSE, FALSE);
                ENTITY::FREEZE_ENTITY_POSITION(made, TRUE);
                ENTITY::SET_ENTITY_INVINCIBLE(made, TRUE);
                PED::SET_BLOCKING_OF_NON_TEMPORARY_EVENTS(made, TRUE);
            }
            if (!ok) {
                logLine("Rewind: the effect could not make a copy of the player");
                again = t + 10;
                break;
            }
        }
        dressed = look;
    }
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
        if (key == "effet") s.kind = value == "aucun" ? Kind::None : value == "basique" ? Kind::Basic : Kind::Sandevistan;
        else if (key == "style") {
            s.rainbow = value == "rgb";
            if (value == "rouge") s.world = 0xFF2020, s.from = 0xFFD020, s.middle = 0xFF7010, s.to = 0xFF1030;
        } else if (key == "fond") colour(s.world);
        else if (key == "copie_debut") colour(s.from);
        else if (key == "copie_milieu") colour(s.middle);
        else if (key == "copie_fin") colour(s.to);
        else if (key == "force_fond") { float v = s.worldStrength * 100; number(0, 100, v), s.worldStrength = v / 100; }
        else if (key == "nombre_copies") { float v = static_cast<float>(s.copies); number(0, kMostCopies, v), s.copies = static_cast<int>(v); }
        else if (key == "ecart") number(0.1f, 5, s.spacing);
        else if (key == "retard") number(-4.0f, 11.0f, s.late);
        else if (key == "duree") number(0.2f, 10, s.life);
    }
    return s;
}

static void load() {
    std::ifstream in(g_file);
    if (!in) {
        std::ofstream(g_file) << "# Effet du retour dans le temps. Enregistre ce fichier : c'est pris au retour suivant, sans recharger.\n"
                                 "effet = sandevistan      # sandevistan, basique ou aucun\n"
                                 "style = edgerunners      # edgerunners, rouge ou rgb (arc-en-ciel)\n"
                                 "force_fond = 75          # 0 = decor normal, 100 = une seule couleur\n"
                                 "nombre_copies = 8        # 0 a 16\n"
                                 "ecart = 0.45             # metres entre deux copies\n"
                                 "duree = 1.6              # secondes avant qu'une copie disparaisse\n"
                                 "retard = -0.5            # decalage des couleurs : -4 a 11\n"
                                 "# Tes couleurs a toi (RRVVBB) : enleve le # devant.\n"
                                 "#fond = 00FF60\n#copie_debut = 2090FF\n#copie_milieu = 20E0E0\n#copie_fin = 40FF80\n";
        return;
    }
    std::stringstream all;
    all << in.rdbuf();
    g_set = parse(all.str());
}

void install(HMODULE module) {
    wchar_t path[MAX_PATH] = {};
    GetModuleFileNameW(module, path, MAX_PATH);
    g_file = path;
    g_file = g_file.substr(0, g_file.find_last_of(L"\\/") + 1) + L"Rewind-effet.txt";
    load();
    g_present = presentRegister(onPresent, nullptr);
    if (!g_present) logLine("Rewind: the effect's drawing is OFF, no way into the frame");
}

void uninstall() {
    {
        std::lock_guard<std::mutex> lock(g_sceneLock);
        for (Scene& s : g_scenes) s.count = 0;
    }
    if (g_present) presentUnregister(g_present);
    g_present = 0;
    if (g_gpu.device) Sleep(150);  // the card finishes the pictures that use them
    dropAll();
    for (Copy& c : g_copies) {
        if (c.ped.valid() && ENTITY::DOES_ENTITY_EXIST(c.ped)) ENTITY::DELETE_ENTITY(reinterpret_cast<Any>(&c.ped));
        c = {};
    }
}

void begin() {
    load();
    g_running = true, g_placed = false;
}
void end() { g_running = false; }
Kind kind() { return g_set.kind; }

bool owns(const Entity& e) {
    for (const Copy& c : g_copies) if (c.ped.valid() && c.ped == e) return true;
    return false;
}

void frame(Ped player, const State* then, double dt) {
    const bool on = g_set.kind == Kind::Sandevistan;
    const float goal = on && then ? 1.0f : 0.0f, step = static_cast<float>(dt) * 5;
    g_world += std::clamp(goal - g_world, -step, step);
    if (on && then && !then->vehicle.valid() && then->pose && (!g_placed || distance(then->pos, g_last) >= g_set.spacing)) {
        // The next one left behind: a free copy, or the one that has been there the longest.
        Copy* best = nullptr;
        for (int i = 0; i < g_set.copies; i++) {
            Copy& c = g_copies[i];
            if (!c.ped.valid() || !ENTITY::DOES_ENTITY_EXIST(c.ped)) continue;
            if (!best || (best->age >= 0 && (c.age < 0 || c.age > best->age))) best = &c;
        }
        if (best) {
            best->then = *then, best->age = 0;
            place(*best, best->shown = false);
            ENTITY::SET_ENTITY_ROTATION(best->ped, then->rot, 2, TRUE);
        }
        g_last = then->pos, g_placed = true;
    }
    std::vector<Copy*> trail;
    const Vector3 here = then ? then->pos : ENTITY::GET_ENTITY_COORDS(player, TRUE);
    for (Copy& c : g_copies) {
        if (c.age < 0) continue;
        c.age += dt;
        if (c.age > g_set.life || !on || !ENTITY::DOES_ENTITY_EXIST(c.ped)) { hide(c); continue; }
        poses::hold(c.ped, c.then.pose, 1);
        const bool show = distance(c.then.pos, here) > 0.45f;  // not inside the player
        if (show != c.shown) place(c, c.shown = show);
        if (show) trail.push_back(&c);
    }
    static Scene scene;
    scene = {};
    if (g_world > 0 || !trail.empty()) {
        const View view = viewNow();
        rgb(g_set.world, scene.world);
        scene.world[3] = g_world * g_set.worldStrength;
        const bool inCar = (then && then->vehicle.valid()) || PED::IS_PED_IN_ANY_VEHICLE(player, FALSE, FALSE, FALSE);
        if (!inCar) outline(player, view, scene.bodies[0], 1.0f);
        int n = 1;
        std::sort(trail.begin(), trail.end(), [&](const Copy* a, const Copy* b) { return distance(a->then.pos, view.eye) < distance(b->then.pos, view.eye); });
        for (Copy* c : trail) {
            const float u = static_cast<float>(c->age / g_set.life);
            Body& b = scene.bodies[n];
            if (!outline(c->ped, view, b, 1.15f)) continue;
            colourAt(u, b.colour);
            if (distance(c->then.pos, view.eye) < distance(here, view.eye)) scene.nearer++;
            b.colour[3] = std::clamp((1 - u) * 4, 0.0f, 1.0f);
            ENTITY::SET_ENTITY_ALPHA(c->ped, static_cast<int>(b.colour[3] * 255), FALSE);
            n++;
        }
        scene.count = static_cast<float>(n);
    }
    std::lock_guard<std::mutex> lock(g_sceneLock);
    g_newest = (g_newest + 1) % kLate;
    g_scenes[g_newest] = scene;
    g_late = g_set.late;
}

void makeCopies() { keepCopies(); }

}  // namespace effect
