#include "renderer.h"

#include <DirectXMath.h>
#include <d3dcompiler.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

using namespace DirectX;

namespace hw {
namespace {

const char kShader[] = R"(
cbuffer Frame : register(b0) {
    float4x4 viewProj;
    float4x4 world;
    float4 lightDir;
    float4 params;  // x: vertex colour, y: textured, z: unlit (sky), w: effect sprite
    float4 tint;    // additive flash colour (rgb) x strength (a), e.g. damageRecvColor_
    float4 uvShift; // xy: the material's texture offset (stage .rrt UV animation)
};
struct VSIn  { float3 pos : POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; float4 col : COLOR0; };
struct VSOut { float4 pos : SV_Position; float3 nrm : NORMAL; float2 uv : TEXCOORD0; float4 col : COLOR0; };
VSOut VS(VSIn i) {
    VSOut o;
    o.pos = mul(mul(float4(i.pos, 1), world), viewProj);
    o.nrm = mul(i.nrm, (float3x3)world);
    o.uv = i.uv + uvShift.xy;
    o.col = i.col;
    return o;
}
Texture2D tex : register(t0);
SamplerState smp : register(s0);
float4 PS(VSOut i) : SV_Target {
    float4 base = params.y > 0 ? tex.Sample(smp, i.uv) : float4(0.8, 0.8, 0.8, 1);
    if (params.w > 0) return base * i.col;
    if (params.x > 0) base *= i.col;
    clip(base.a - 0.25);
    float3 n = normalize(i.nrm);
    float light = params.z > 0 ? 1.0 : saturate(dot(n, -lightDir.xyz)) * 0.65 + 0.4;
    return float4(base.rgb * light + tint.rgb * tint.a, 1);
}
)";

struct FrameConstants {
    XMFLOAT4X4 viewProj;
    XMFLOAT4X4 world;
    XMFLOAT4 lightDir;
    XMFLOAT4 params;
    XMFLOAT4 tint;
    XMFLOAT4 uvShift;
};

void Check(HRESULT hr, const char* what) {
    if (FAILED(hr)) {
        char buf[128];
        std::snprintf(buf, sizeof(buf), "%s failed (0x%08lX)", what, static_cast<unsigned long>(hr));
        throw std::runtime_error(buf);
    }
}

ComPtr<ID3DBlob> Compile(const char* entry, const char* target) {
    ComPtr<ID3DBlob> code, errors;
    HRESULT hr = D3DCompile(kShader, sizeof(kShader) - 1, "hwrt", nullptr, nullptr, entry, target,
                            D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &errors);
    if (FAILED(hr))
        throw std::runtime_error(errors ? static_cast<const char*>(errors->GetBufferPointer())
                                        : "shader compile failed");
    return code;
}

}  // namespace

void Renderer::Init(HWND hwnd, uint32_t width, uint32_t height) {
    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    // BGRA support lets Direct2D draw the rebuilt UI onto the same back buffer.
    Check(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                                        D3D11_SDK_VERSION, &sd, &swap_, &device_, nullptr, &ctx_),
          "D3D11CreateDeviceAndSwapChain");
    width_ = width;
    height_ = height;
    CreateTargets();
    ui_.Init();
    ui_.Attach(swap_.Get());

    auto vsCode = Compile("VS", "vs_5_0");
    auto psCode = Compile("PS", "ps_5_0");
    Check(device_->CreateVertexShader(vsCode->GetBufferPointer(), vsCode->GetBufferSize(), nullptr, &vs_),
          "CreateVertexShader");
    Check(device_->CreatePixelShader(psCode->GetBufferPointer(), psCode->GetBufferSize(), nullptr, &ps_),
          "CreatePixelShader");
    // One vertex buffer per recovered stream, matching the .rrm layout.
    D3D11_INPUT_ELEMENT_DESC elems[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 1, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 2, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 3, 0, D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    Check(device_->CreateInputLayout(elems, 4, vsCode->GetBufferPointer(), vsCode->GetBufferSize(), &layout_),
          "CreateInputLayout");

    D3D11_BUFFER_DESC cb = {sizeof(FrameConstants), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    Check(device_->CreateBuffer(&cb, nullptr, &cbuffer_), "CreateBuffer(constants)");

    D3D11_SAMPLER_DESC samp = {};
    samp.Filter = D3D11_FILTER_ANISOTROPIC;
    samp.MaxAnisotropy = 8;
    samp.AddressU = samp.AddressV = samp.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    samp.MaxLOD = D3D11_FLOAT32_MAX;
    Check(device_->CreateSamplerState(&samp, &sampler_), "CreateSamplerState");

    D3D11_RASTERIZER_DESC rs = {};
    rs.FillMode = D3D11_FILL_SOLID;
    rs.CullMode = D3D11_CULL_NONE;  // winding convention not yet confirmed
    rs.DepthClipEnable = TRUE;
    Check(device_->CreateRasterizerState(&rs, &solid_), "CreateRasterizerState");
    rs.FillMode = D3D11_FILL_WIREFRAME;
    Check(device_->CreateRasterizerState(&rs, &wire_), "CreateRasterizerState");

    D3D11_DEPTH_STENCIL_DESC ds = {};
    ds.DepthEnable = TRUE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    ds.DepthFunc = D3D11_COMPARISON_LESS;
    Check(device_->CreateDepthStencilState(&ds, &depth_), "CreateDepthStencilState");
    ds.DepthEnable = FALSE;
    ds.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    Check(device_->CreateDepthStencilState(&ds, &noDepth_), "CreateDepthStencilState(sky)");
    ds.DepthEnable = TRUE;
    Check(device_->CreateDepthStencilState(&ds, &depthRead_), "CreateDepthStencilState(effects)");
    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    Check(device_->CreateBlendState(&bd, &blendAlpha_), "CreateBlendState(alpha)");
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    Check(device_->CreateBlendState(&bd, &blendAdd_), "CreateBlendState(additive)");
}

void Renderer::CreateTargets() {
    ComPtr<ID3D11Texture2D> back;
    Check(swap_->GetBuffer(0, IID_PPV_ARGS(&back)), "GetBuffer");
    Check(device_->CreateRenderTargetView(back.Get(), nullptr, &rtv_), "CreateRenderTargetView");
    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = width_;
    dd.Height = height_;
    dd.MipLevels = dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dd.SampleDesc.Count = 1;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    ComPtr<ID3D11Texture2D> depth;
    Check(device_->CreateTexture2D(&dd, nullptr, &depth), "CreateTexture2D(depth)");
    Check(device_->CreateDepthStencilView(depth.Get(), nullptr, &dsv_), "CreateDepthStencilView");
}

void Renderer::Resize(uint32_t width, uint32_t height) {
    if (!swap_ || width == 0 || height == 0 || (width == width_ && height == height_)) return;
    ui_.Detach();
    rtv_.Reset();
    dsv_.Reset();
    ctx_->OMSetRenderTargets(0, nullptr, nullptr);
    Check(swap_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0), "ResizeBuffers");
    width_ = width;
    height_ = height;
    CreateTargets();
    ui_.Attach(swap_.Get());
}

ComPtr<ID3D11Buffer> Renderer::CreateBuffer(UINT bind, const void* data, size_t bytes, bool dynamic) {
    D3D11_BUFFER_DESC bd = {static_cast<UINT>(bytes), dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE, bind,
                            dynamic ? UINT(D3D11_CPU_ACCESS_WRITE) : 0u};
    D3D11_SUBRESOURCE_DATA init = {data};
    ComPtr<ID3D11Buffer> buf;
    Check(device_->CreateBuffer(&bd, &init, &buf), "CreateBuffer");
    return buf;
}

ComPtr<ID3D11Texture2D> Renderer::CreateTexture(const DdsImage& image, ComPtr<ID3D11ShaderResourceView>& srv) {
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = image.width;
    td.Height = image.height;
    td.MipLevels = static_cast<UINT>(image.mips.size());
    td.ArraySize = 1;
    td.Format = image.format;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    std::vector<D3D11_SUBRESOURCE_DATA> init;
    for (const auto& mip : image.mips) init.push_back({image.pixels.data() + mip.offset, mip.rowPitch, 0});
    ComPtr<ID3D11Texture2D> tex;
    Check(device_->CreateTexture2D(&td, init.data(), &tex), "CreateTexture2D");
    Check(device_->CreateShaderResourceView(tex.Get(), nullptr, &srv), "CreateShaderResourceView");
    return tex;
}

Renderer::GpuMesh Renderer::Upload(const Model& model, const std::vector<const DdsImage*>& textures) {
    const uint32_t n = model.vertexCount;
    std::vector<float> normals = model.normals, uvs = model.uv0;
    std::vector<uint32_t> colors = model.colors;
    normals.resize(3ull * n, 0.0f);
    uvs.resize(2ull * n, 0.0f);
    colors.resize(n, 0xFFFFFFFFu);
    GpuMesh g;
    g.vb[0] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, model.positions.data(), model.positions.size() * 4, true);
    g.vb[1] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, normals.data(), normals.size() * 4, true);
    g.vb[2] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, uvs.data(), uvs.size() * 4);
    g.vb[3] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, colors.data(), colors.size() * 4);
    g.ib = CreateBuffer(D3D11_BIND_INDEX_BUFFER, model.indices.data(), model.indices.size() * 4);
    g.submeshes = model.submeshes;
    g.materials.assign(model.materials.size(), {});
    for (size_t i = 0; i < g.materials.size() && i < textures.size(); ++i)
        if (textures[i]) CreateTexture(*textures[i], g.materials[i].srv);
    float ext = 0;
    for (int a = 0; a < 3; ++a) {
        float h = 0.5f * (model.boundsMax[a] - model.boundsMin[a]);
        ext += h * h;
    }
    g.radius = std::sqrt(ext);
    return g;
}

void Renderer::SetModel(const Model& model, const std::vector<const DdsImage*>& textures) {
    meshes_.clear();
    uvAnims_.clear();
    meshes_.push_back(Upload(model, textures));
    for (int a = 0; a < 3; ++a) center_[a] = 0.5f * (model.boundsMin[a] + model.boundsMax[a]);
    radius_ = std::max(meshes_[0].radius, 1e-3f);
}

size_t Renderer::AddModel(const Model& model, const std::vector<const DdsImage*>& textures, bool sky) {
    meshes_.push_back(Upload(model, textures));
    meshes_.back().sky = sky;
    if (sky) meshes_.back().radius = 0;  // drawn around the eye; does not extend the far plane
    return meshes_.size() - 1;
}

void Renderer::SetMeshWorld(size_t mesh, DirectX::FXMMATRIX world) {
    if (mesh < meshes_.size()) XMStoreFloat4x4(&meshes_[mesh].world, world);
}

void Renderer::SetMeshVisible(size_t mesh, bool visible) {
    if (mesh < meshes_.size()) meshes_[mesh].visible = visible;
}

void Renderer::SetMeshTint(size_t mesh, DirectX::XMFLOAT4 tint) {
    if (mesh < meshes_.size()) meshes_[mesh].tint = tint;
}

void Renderer::AddUvAnimation(size_t mesh, size_t material, std::vector<UvKey> keys, float frames) {
    if (mesh >= meshes_.size() || material >= meshes_[mesh].materials.size() || keys.empty()) return;
    uvAnims_.push_back({mesh, material, std::move(keys), std::max(frames, 1.0f)});
    AdvanceUvAnimations(0);
}

void Renderer::AdvanceUvAnimations(float seconds) {
    uvClock_ += seconds;
    for (const auto& a : uvAnims_) {
        if (a.mesh >= meshes_.size() || a.material >= meshes_[a.mesh].materials.size()) continue;
        // Each track loops at its own last key (water: u 0 -> 1 over 900 frames, a whole texture repeat; sligB
        // UVA_water_alp_001 ends at frame 75 of the 901-frame file). INFERRED: per-track looping, the native
        // playback is not recovered.
        const float span = std::min(std::max(a.frames - 1, 1.0f), std::max(a.keys.back().frame, 1.0f));
        const float f = std::fmod(uvClock_ * 30.0f, span);
        const UvKey* lo = &a.keys.front();
        const UvKey* hi = lo;
        for (const auto& k : a.keys) {
            if (k.frame <= f) lo = &k;
            if (k.frame >= f) { hi = &k; break; }
            hi = &k;
        }
        const float t = hi->frame > lo->frame ? (f - lo->frame) / (hi->frame - lo->frame) : 0.0f;
        meshes_[a.mesh].materials[a.material].uv = {lo->u + (hi->u - lo->u) * t, lo->v + (hi->v - lo->v) * t};
    }
}

DirectX::XMFLOAT2 Renderer::MaterialUv(size_t mesh, size_t material) const {
    if (mesh >= meshes_.size() || material >= meshes_[mesh].materials.size()) return {0, 0};
    return meshes_[mesh].materials[material].uv;
}

void Renderer::UpdateVertices(const std::vector<float>& positions, const std::vector<float>& normals) {
    UpdateVertices(0, positions, normals);
}

void Renderer::UpdateVertices(size_t mesh, const std::vector<float>& positions, const std::vector<float>& normals) {
    if (mesh >= meshes_.size()) return;
    const std::vector<float>* src[2] = {&positions, &normals};
    for (int i = 0; i < 2; ++i) {
        ID3D11Buffer* vb = meshes_[mesh].vb[i].Get();
        D3D11_BUFFER_DESC bd;
        vb->GetDesc(&bd);
        if (src[i]->size() * 4 != bd.ByteWidth) throw std::runtime_error("UpdateVertices: size mismatch");
        D3D11_MAPPED_SUBRESOURCE map;
        Check(ctx_->Map(vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "Map(vertex)");
        std::memcpy(map.pData, src[i]->data(), bd.ByteWidth);
        ctx_->Unmap(vb, 0);
    }
}

void Renderer::Render(const Camera& camera, const RenderOptions& options) {
    const float clear[4] = {0.36f, 0.55f, 0.78f, 1.0f};
    ctx_->ClearRenderTargetView(rtv_.Get(), clear);
    ctx_->ClearDepthStencilView(dsv_.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    D3D11_VIEWPORT vp = {0, 0, float(width_), float(height_), 0, 1};
    ctx_->RSSetViewports(1, &vp);
    ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), dsv_.Get());
    if (meshes_.empty()) return;

    const float fov = XMConvertToRadians(camera.fovDeg);
    const float dist = camera.follow ? camera.distance * camera.zoom * camera.pullIn
                                     : radius_ / std::sin(fov / 2) * 1.05f * camera.zoom;
    // Pan moves the orbit target across the ground plane, in units of the model radius.
    const float fx = std::sin(camera.yaw), fz = -std::cos(camera.yaw);
    XMVECTOR target = camera.follow
        ? XMVectorSet(camera.target[0], camera.target[1], camera.target[2], 1)
        : XMVectorSet(center_[0] + (camera.panRight * -fz + camera.panForward * -fx) * radius_,
                      center_[1], center_[2] + (camera.panRight * fx + camera.panForward * -fz) * radius_, 1);
    XMVECTOR offset = XMVectorSet(std::cos(camera.pitch) * fx, std::sin(camera.pitch), std::cos(camera.pitch) * fz, 0);
    float sceneRadius = radius_;
    for (const auto& m : meshes_) sceneRadius = std::max(sceneRadius, m.radius);
    XMMATRIX view = XMMatrixLookAtLH(target + offset * dist, target, XMVectorSet(0, 1, 0, 0));
    XMMATRIX proj = XMMatrixPerspectiveFovLH(fov, float(width_) / float(height_), dist * 0.01f,
                                             dist + radius_ * 4 + sceneRadius * 2);
    FrameConstants fc{};
    XMStoreFloat4x4(&fc.viewProj, XMMatrixTranspose(view * proj));
    XMStoreFloat4x4(&lastViewProj_, view * proj);
    hasViewProj_ = true;
    XMStoreFloat4(&fc.lightDir, XMVector3Normalize(XMVectorSet(-0.4f, -0.8f, 0.45f, 0)));

    UINT strides[4] = {12, 12, 8, 4}, offsets[4] = {};
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->IASetInputLayout(layout_.Get());
    ctx_->VSSetShader(vs_.Get(), nullptr, 0);
    ctx_->PSSetShader(ps_.Get(), nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, cbuffer_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0, 1, cbuffer_.GetAddressOf());
    ctx_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    ctx_->RSSetState(options.wireframe ? wire_.Get() : solid_.Get());

    // Sky meshes first: centred on the eye, unlit, without depth, so the scene draws over them.
    const XMMATRIX skyViewProj = XMMatrixTranslationFromVector(target + offset * dist) * view * proj;
    for (int pass = 0; pass < 2; ++pass) {
        ctx_->OMSetDepthStencilState(pass == 0 ? noDepth_.Get() : depth_.Get(), 0);
        XMStoreFloat4x4(&fc.viewProj, XMMatrixTranspose(pass == 0 ? skyViewProj : view * proj));
        for (const auto& mesh : meshes_) {
            if (mesh.sky != (pass == 0) || !mesh.visible) continue;
            XMStoreFloat4x4(&fc.world, XMMatrixTranspose(XMLoadFloat4x4(&mesh.world)));
            ID3D11Buffer* vbs[4] = {mesh.vb[0].Get(), mesh.vb[1].Get(), mesh.vb[2].Get(), mesh.vb[3].Get()};
            ctx_->IASetVertexBuffers(0, 4, vbs, strides, offsets);
            ctx_->IASetIndexBuffer(mesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
            for (const auto& s : mesh.submeshes) {
                ID3D11ShaderResourceView* srv =
                    s.material < mesh.materials.size() ? mesh.materials[s.material].srv.Get() : nullptr;
                fc.params = XMFLOAT4(options.vertexColor ? 1.0f : 0.0f, srv ? 1.0f : 0.0f, mesh.sky ? 1.0f : 0.0f, 0);
                fc.tint = mesh.tint;
                const XMFLOAT2 uv = s.material < mesh.materials.size() ? mesh.materials[s.material].uv : XMFLOAT2{0, 0};
                fc.uvShift = XMFLOAT4(uv.x, uv.y, 0, 0);
                ctx_->UpdateSubresource(cbuffer_.Get(), 0, nullptr, &fc, 0, 0);
                ctx_->PSSetShaderResources(0, 1, &srv);
                ctx_->DrawIndexed(s.indexCount, s.indexStart, 0);
            }
        }
    }
    if (!sprites_.empty()) {
        XMStoreFloat4x4(&fc.viewProj, XMMatrixTranspose(view * proj));
        XMStoreFloat4x4(&fc.world, XMMatrixIdentity());
        fc.params = XMFLOAT4(1, 1, 1, 1);
        fc.tint = XMFLOAT4(0, 0, 0, 0);
        fc.uvShift = XMFLOAT4(0, 0, 0, 0);
        ctx_->UpdateSubresource(cbuffer_.Get(), 0, nullptr, &fc, 0, 0);
        DrawSprites(view);
    }
}

DdsImage Renderer::RenderMeshes(const std::vector<size_t>& meshes, XMFLOAT3 target, float yawDeg, float pitchDeg,
                                float distance, uint32_t w, uint32_t h) {
    DdsImage out;
    ComPtr<ID3D11Texture2D> back;
    if (FAILED(swap_->GetBuffer(0, IID_PPV_ARGS(&back)))) return out;
    D3D11_TEXTURE2D_DESC bd;
    back->GetDesc(&bd);
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w, td.Height = h, td.MipLevels = 1, td.ArraySize = 1, td.Format = bd.Format;
    td.SampleDesc.Count = 1, td.Usage = D3D11_USAGE_DEFAULT, td.BindFlags = D3D11_BIND_RENDER_TARGET;
    ComPtr<ID3D11Texture2D> color, depth, staging;
    ComPtr<ID3D11RenderTargetView> rtv;
    ComPtr<ID3D11DepthStencilView> dsv;
    if (FAILED(device_->CreateTexture2D(&td, nullptr, &color)) || FAILED(device_->CreateRenderTargetView(color.Get(), nullptr, &rtv)))
        return out;
    D3D11_TEXTURE2D_DESC dd = td;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT, dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(device_->CreateTexture2D(&dd, nullptr, &depth)) || FAILED(device_->CreateDepthStencilView(depth.Get(), nullptr, &dsv)))
        return out;
    const float clear[4] = {0, 0, 0, 0};
    ctx_->ClearRenderTargetView(rtv.Get(), clear);
    ctx_->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
    D3D11_VIEWPORT vp = {0, 0, float(w), float(h), 0, 1};
    ctx_->RSSetViewports(1, &vp);
    ctx_->OMSetRenderTargets(1, rtv.GetAddressOf(), dsv.Get());
    const float yaw = XMConvertToRadians(yawDeg), pitch = XMConvertToRadians(pitchDeg);
    const XMVECTOR at = XMLoadFloat3(&target);
    const XMVECTOR eye = at + XMVectorSet(std::sin(yaw) * std::cos(pitch), std::sin(pitch), std::cos(yaw) * std::cos(pitch), 0) * distance;
    const XMMATRIX view = XMMatrixLookAtLH(eye, at, XMVectorSet(0, 1, 0, 0));
    const XMMATRIX proj = XMMatrixPerspectiveFovLH(XMConvertToRadians(30.0f), float(w) / float(h), distance * 0.05f, distance * 4);
    FrameConstants fc;
    XMStoreFloat4x4(&fc.viewProj, XMMatrixTranspose(view * proj));
    XMStoreFloat4(&fc.lightDir, XMVector3Normalize(XMVectorSet(-0.4f, -0.8f, 0.45f, 0)));
    UINT strides[4] = {12, 12, 8, 4}, offsets[4] = {};
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->IASetInputLayout(layout_.Get());
    ctx_->VSSetShader(vs_.Get(), nullptr, 0);
    ctx_->PSSetShader(ps_.Get(), nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, cbuffer_.GetAddressOf());
    ctx_->PSSetConstantBuffers(0, 1, cbuffer_.GetAddressOf());
    ctx_->PSSetSamplers(0, 1, sampler_.GetAddressOf());
    ctx_->RSSetState(solid_.Get());
    ctx_->OMSetDepthStencilState(depth_.Get(), 0);
    for (size_t id : meshes) {
        if (id >= meshes_.size()) continue;
        const GpuMesh& mesh = meshes_[id];
        XMStoreFloat4x4(&fc.world, XMMatrixTranspose(XMLoadFloat4x4(&mesh.world)));
        ID3D11Buffer* vbs[4] = {mesh.vb[0].Get(), mesh.vb[1].Get(), mesh.vb[2].Get(), mesh.vb[3].Get()};
        ctx_->IASetVertexBuffers(0, 4, vbs, strides, offsets);
        ctx_->IASetIndexBuffer(mesh.ib.Get(), DXGI_FORMAT_R32_UINT, 0);
        for (const auto& sm : mesh.submeshes) {
            ID3D11ShaderResourceView* srv = sm.material < mesh.materials.size() ? mesh.materials[sm.material].srv.Get() : nullptr;
            fc.params = XMFLOAT4(1.0f, srv ? 1.0f : 0.0f, 0, 0);
            fc.tint = XMFLOAT4(0, 0, 0, 0);
            ctx_->UpdateSubresource(cbuffer_.Get(), 0, nullptr, &fc, 0, 0);
            ctx_->PSSetShaderResources(0, 1, &srv);
            ctx_->DrawIndexed(sm.indexCount, sm.indexStart, 0);
        }
    }
    // Read back; the colour target's alpha is the coverage (the scene shader writes opaque pixels).
    D3D11_TEXTURE2D_DESC sd = td;
    sd.Usage = D3D11_USAGE_STAGING, sd.BindFlags = 0, sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (SUCCEEDED(device_->CreateTexture2D(&sd, nullptr, &staging))) {
        ctx_->CopyResource(staging.Get(), color.Get());
        D3D11_MAPPED_SUBRESOURCE map;
        if (SUCCEEDED(ctx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map))) {
            out.width = w, out.height = h, out.format = DXGI_FORMAT_B8G8R8A8_UNORM;
            out.pixels.resize(size_t(w) * h * 4);
            const bool rgba = bd.Format == DXGI_FORMAT_R8G8B8A8_UNORM || bd.Format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB;
            for (uint32_t y = 0; y < h; ++y) {
                const uint8_t* src = static_cast<const uint8_t*>(map.pData) + size_t(y) * map.RowPitch;
                uint8_t* dst = out.pixels.data() + size_t(y) * w * 4;
                for (uint32_t x = 0; x < w; ++x) {
                    const uint8_t a = src[x * 4 + 3];
                    dst[x * 4 + 0] = uint8_t(src[x * 4 + (rgba ? 2 : 0)] * a / 255);
                    dst[x * 4 + 1] = uint8_t(src[x * 4 + 1] * a / 255);
                    dst[x * 4 + 2] = uint8_t(src[x * 4 + (rgba ? 0 : 2)] * a / 255);
                    dst[x * 4 + 3] = a;
                }
            }
            ctx_->Unmap(staging.Get(), 0);
        }
    }
    // Restore the back buffer target and viewport for the frame in progress.
    D3D11_VIEWPORT full = {0, 0, float(width_), float(height_), 0, 1};
    ctx_->RSSetViewports(1, &full);
    ctx_->OMSetRenderTargets(1, rtv_.GetAddressOf(), dsv_.Get());
    return out;
}

void Renderer::AddFxTexture(const std::string& name, const DdsImage& image) {
    ComPtr<ID3D11ShaderResourceView> srv;
    CreateTexture(image, srv);
    fxTextures_[name] = srv;
}

void Renderer::DrawSprites(FXMMATRIX view) {
    // Camera-facing quads built on the CPU in world space (camera right / up from the view matrix).
    XMFLOAT4X4 v;
    XMStoreFloat4x4(&v, view);
    const XMFLOAT3 right = {v._11, v._21, v._31}, up = {v._12, v._22, v._32};
    const size_t n = sprites_.size();
    if (n > fxCapacity_) {
        fxCapacity_ = std::max<size_t>(n, 512);
        std::vector<float> zeros(fxCapacity_ * 4 * 3, 0.0f);
        fxVb_[0] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, zeros.data(), fxCapacity_ * 4 * 12, true);
        fxVb_[1] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, zeros.data(), fxCapacity_ * 4 * 12, true);
        fxVb_[2] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, zeros.data(), fxCapacity_ * 4 * 8, true);
        fxVb_[3] = CreateBuffer(D3D11_BIND_VERTEX_BUFFER, zeros.data(), fxCapacity_ * 4 * 4, true);
        std::vector<uint32_t> idx;
        for (uint32_t q = 0; q < fxCapacity_; ++q)
            for (uint32_t k : {0u, 1u, 2u, 0u, 2u, 3u}) idx.push_back(q * 4 + k);
        fxIb_ = CreateBuffer(D3D11_BIND_INDEX_BUFFER, idx.data(), idx.size() * 4);
    }
    // Order: alpha sprites first, additive after; same texture runs drawn together.
    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        if (sprites_[a].additive != sprites_[b].additive) return !sprites_[a].additive;
        return sprites_[a].texture < sprites_[b].texture;
    });
    std::vector<float> pos(n * 12), nrm(n * 12, 0.0f), uv(n * 8);
    std::vector<uint32_t> col(n * 4);
    for (size_t q = 0; q < n; ++q) {
        const GfxSprite& s = sprites_[order[q]];
        const float h = s.size * 0.5f, c = std::cos(s.rotation) * h, sn = std::sin(s.rotation) * h;
        const float corner[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
        const float tex[4][2] = {{s.u0, s.v1}, {s.u1, s.v1}, {s.u1, s.v0}, {s.u0, s.v0}};
        auto byte = [](float x) { return uint32_t(std::clamp(x, 0.0f, 1.0f) * 255 + 0.5f); };
        const uint32_t rgba = byte(s.color.x) | byte(s.color.y) << 8 | byte(s.color.z) << 16 | byte(s.color.w) << 24;
        for (int k = 0; k < 4; ++k) {
            const float a = corner[k][0] * c - corner[k][1] * sn, b = corner[k][0] * sn + corner[k][1] * c;
            pos[q * 12 + k * 3 + 0] = s.pos.x + right.x * a + up.x * b;
            pos[q * 12 + k * 3 + 1] = s.pos.y + right.y * a + up.y * b;
            pos[q * 12 + k * 3 + 2] = s.pos.z + right.z * a + up.z * b;
            uv[q * 8 + k * 2] = tex[k][0], uv[q * 8 + k * 2 + 1] = tex[k][1];
            col[q * 4 + k] = rgba;
        }
    }
    const void* src[4] = {pos.data(), nrm.data(), uv.data(), col.data()};
    const size_t bytes[4] = {n * 48, n * 48, n * 32, n * 16};
    for (int i = 0; i < 4; ++i) {
        D3D11_MAPPED_SUBRESOURCE map;
        Check(ctx_->Map(fxVb_[i].Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "Map(sprites)");
        std::memcpy(map.pData, src[i], bytes[i]);
        ctx_->Unmap(fxVb_[i].Get(), 0);
    }
    UINT strides[4] = {12, 12, 8, 4}, offsets[4] = {};
    ID3D11Buffer* vbs[4] = {fxVb_[0].Get(), fxVb_[1].Get(), fxVb_[2].Get(), fxVb_[3].Get()};
    ctx_->IASetVertexBuffers(0, 4, vbs, strides, offsets);
    ctx_->IASetIndexBuffer(fxIb_.Get(), DXGI_FORMAT_R32_UINT, 0);
    ctx_->OMSetDepthStencilState(depthRead_.Get(), 0);
    for (size_t q = 0; q < n;) {
        const GfxSprite& s = sprites_[order[q]];
        size_t e = q;
        while (e < n && sprites_[order[e]].additive == s.additive && sprites_[order[e]].texture == s.texture) ++e;
        auto it = fxTextures_.find(s.texture);
        ID3D11ShaderResourceView* srv = it == fxTextures_.end() ? nullptr : it->second.Get();
        if (srv) {
            const float factor[4] = {};
            ctx_->OMSetBlendState(s.additive ? blendAdd_.Get() : blendAlpha_.Get(), factor, 0xffffffff);
            ctx_->PSSetShaderResources(0, 1, &srv);
            ctx_->DrawIndexed(UINT((e - q) * 6), UINT(q * 6), 0);
        }
        q = e;
    }
    ctx_->OMSetBlendState(nullptr, nullptr, 0xffffffff);
    ctx_->OMSetDepthStencilState(depth_.Get(), 0);
}

void Renderer::Present() { swap_->Present(1, 0); }

void Renderer::SaveBmp(const std::filesystem::path& path) {
    ComPtr<ID3D11Texture2D> back, staging;
    Check(swap_->GetBuffer(0, IID_PPV_ARGS(&back)), "GetBuffer");
    D3D11_TEXTURE2D_DESC td;
    back->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.BindFlags = 0;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    Check(device_->CreateTexture2D(&td, nullptr, &staging), "CreateTexture2D(staging)");
    ctx_->CopyResource(staging.Get(), back.Get());
    D3D11_MAPPED_SUBRESOURCE map;
    Check(ctx_->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &map), "Map");

    BITMAPFILEHEADER fh = {};
    BITMAPINFOHEADER ih = {};
    ih.biSize = sizeof(ih);
    ih.biWidth = static_cast<LONG>(td.Width);
    ih.biHeight = -static_cast<LONG>(td.Height);  // top-down
    ih.biPlanes = 1;
    ih.biBitCount = 32;
    ih.biSizeImage = td.Width * td.Height * 4;
    fh.bfType = 0x4D42;
    fh.bfOffBits = sizeof(fh) + sizeof(ih);
    fh.bfSize = fh.bfOffBits + ih.biSizeImage;
    std::ofstream f(path, std::ios::binary);
    f.write(reinterpret_cast<const char*>(&fh), sizeof(fh));
    f.write(reinterpret_cast<const char*>(&ih), sizeof(ih));
    for (UINT y = 0; y < td.Height; ++y)
        f.write(static_cast<const char*>(map.pData) + size_t{y} * map.RowPitch, td.Width * 4);
    ctx_->Unmap(staging.Get(), 0);
    if (!f) throw std::runtime_error("cannot write " + path.string());
}

}  // namespace hw

namespace hw {
bool Renderer::Project(const DirectX::XMFLOAT3& world, float& sx, float& sy) const {
    if (!hasViewProj_) return false;
    const DirectX::XMVECTOR p = DirectX::XMVector4Transform(DirectX::XMVectorSet(world.x, world.y, world.z, 1),
                                                            DirectX::XMLoadFloat4x4(&lastViewProj_));
    const float w = DirectX::XMVectorGetW(p);
    if (w <= 1e-3f) return false;
    sx = (DirectX::XMVectorGetX(p) / w * 0.5f + 0.5f) * float(width_);
    sy = (0.5f - DirectX::XMVectorGetY(p) / w * 0.5f) * float(height_);
    return true;
}
}  // namespace hw
