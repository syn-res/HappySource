#include "renderer.h"

#include <DirectXMath.h>
#include <d3dcompiler.h>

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
    float4 params;  // x: vertex colour, y: textured, z: unlit (sky)
};
struct VSIn  { float3 pos : POSITION; float3 nrm : NORMAL; float2 uv : TEXCOORD0; float4 col : COLOR0; };
struct VSOut { float4 pos : SV_Position; float3 nrm : NORMAL; float2 uv : TEXCOORD0; float4 col : COLOR0; };
VSOut VS(VSIn i) {
    VSOut o;
    o.pos = mul(mul(float4(i.pos, 1), world), viewProj);
    o.nrm = mul(i.nrm, (float3x3)world);
    o.uv = i.uv;
    o.col = i.col;
    return o;
}
Texture2D tex : register(t0);
SamplerState smp : register(s0);
float4 PS(VSOut i) : SV_Target {
    float4 base = params.y > 0 ? tex.Sample(smp, i.uv) : float4(0.8, 0.8, 0.8, 1);
    if (params.x > 0) base *= i.col;
    clip(base.a - 0.25);
    float3 n = normalize(i.nrm);
    float light = params.z > 0 ? 1.0 : saturate(dot(n, -lightDir.xyz)) * 0.65 + 0.4;
    return float4(base.rgb * light, 1);
}
)";

struct FrameConstants {
    XMFLOAT4X4 viewProj;
    XMFLOAT4X4 world;
    XMFLOAT4 lightDir;
    XMFLOAT4 params;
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

    const float fov = XMConvertToRadians(45.0f);
    const float dist = camera.follow ? camera.distance * camera.zoom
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
                ctx_->UpdateSubresource(cbuffer_.Get(), 0, nullptr, &fc, 0, 0);
                ctx_->PSSetShaderResources(0, 1, &srv);
                ctx_->DrawIndexed(s.indexCount, s.indexStart, 0);
            }
        }
    }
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
