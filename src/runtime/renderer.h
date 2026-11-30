// Direct3D 11 renderer for recovered models.
#pragma once

#include <DirectXMath.h>
#include <d3d11.h>
#include <windows.h>
#include <wrl/client.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "dds.h"
#include "gfx.h"
#include "rrm.h"
#include "ui.h"

namespace hw {

using Microsoft::WRL::ComPtr;

struct Camera {
    float yaw = 0.6f, pitch = 0.35f, zoom = 1.0f;
    float panRight = 0, panForward = 0;  // orbit-target offset, in model radii
    bool follow = false;                 // orbit an explicit target (play mode)
    float target[3] = {};
    float distance = 400;
    bool pitchFromArgs = false;  // --pitch given: the play camera keeps it instead of the data zoom mode
    float lookAtHeight = 70;
    float fovDeg = 45;
    float pullIn = 1;            // camera collision: fraction of the follow distance kept (1 = none)           // vertical field of view (play: the stage's StageCameraParam fov_deg)     // follow target height above the feet (play: PlayerCamera LookAtHeightOffset)
};

struct RenderOptions {
    bool vertexColor = true;
    bool wireframe = false;
};

class Renderer {
public:
    void Init(HWND hwnd, uint32_t width, uint32_t height);
    void Resize(uint32_t width, uint32_t height);
    Ui& ui() { return ui_; }  // draws on the back buffer after Render
    // textures[i] is the image for model.materials[i]; nullptr means untextured.
    void SetModel(const Model& model, const std::vector<const DdsImage*>& textures);
    // Extra scene mesh; sky meshes are drawn first, around the eye, without depth.
    size_t AddModel(const Model& model, const std::vector<const DdsImage*>& textures, bool sky = false);
    void SetMeshWorld(size_t mesh, DirectX::FXMMATRIX world);
    void SetMeshVisible(size_t mesh, bool visible);
    void SetMeshTint(size_t mesh, DirectX::XMFLOAT4 tint);  // additive rgb x a (0 = none)
    // Stage UV animation (.rrt): a material's texture offset follows keys (frame, u, v), looped over `frames`.
    struct UvKey { float frame, u, v; };
    void AddUvAnimation(size_t mesh, size_t material, std::vector<UvKey> keys, float frames);
    void AdvanceUvAnimations(float seconds);  // INFERRED 30 frames per second (the native playback rate is open)
    size_t UvAnimationCount() const { return uvAnims_.size(); }
    DirectX::XMFLOAT2 MaterialUv(size_t mesh, size_t material) const;
    void UpdateVertices(const std::vector<float>& positions, const std::vector<float>& normals);  // mesh 0
    void UpdateVertices(size_t mesh, const std::vector<float>& positions, const std::vector<float>& normals);
    void Render(const Camera& camera, const RenderOptions& options);
    // Effects: textures by basename, then this frame's camera-facing sprites (drawn after the scene,
    // depth-tested without depth writes, alpha or additive blended).
    bool HasFxTexture(const std::string& name) const { return fxTextures_.count(name) != 0; }
    void AddFxTexture(const std::string& name, const DdsImage& image);
    void SetSprites(std::vector<GfxSprite> sprites) { sprites_ = std::move(sprites); }
    // World point -> screen pixels with the last rendered frame's camera; false when behind the camera.
    bool Project(const DirectX::XMFLOAT3& world, float& sx, float& sy) const;
    void Present();
    void SaveBmp(const std::filesystem::path& path);  // reads back the last rendered frame
    // Only these meshes (visible or not), lit like the scene, into a w x h image with a transparent background,
    // looking at `target` from `yawDeg` (0 = from +Z) at `distance`; premultiplied B8G8R8A8 (DecodeToBgra's layout).
    // The back buffer is left as it was (used for UI previews between frames).
    DdsImage RenderMeshes(const std::vector<size_t>& meshes, DirectX::XMFLOAT3 target, float yawDeg, float pitchDeg,
                          float distance, uint32_t w, uint32_t h);

private:
    DirectX::XMFLOAT4X4 lastViewProj_{};
    bool hasViewProj_ = false;
    struct GpuMaterial {
        ComPtr<ID3D11ShaderResourceView> srv;
        DirectX::XMFLOAT2 uv = {0, 0};  // texture-coordinate offset (stage .rrt UV animation)
    };
    struct UvAnim {
        size_t mesh = 0, material = 0;
        std::vector<UvKey> keys;
        float frames = 1;
    };
    std::vector<UvAnim> uvAnims_;
    float uvClock_ = 0;
    ComPtr<ID3D11Texture2D> CreateTexture(const DdsImage& image, ComPtr<ID3D11ShaderResourceView>& srv);
    ComPtr<ID3D11Buffer> CreateBuffer(UINT bind, const void* data, size_t bytes, bool dynamic = false);
    void CreateTargets();

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> ctx_;
    ComPtr<IDXGISwapChain> swap_;
    ComPtr<ID3D11RenderTargetView> rtv_;
    ComPtr<ID3D11DepthStencilView> dsv_;
    ComPtr<ID3D11VertexShader> vs_;
    ComPtr<ID3D11PixelShader> ps_;
    ComPtr<ID3D11InputLayout> layout_;
    ComPtr<ID3D11Buffer> cbuffer_;
    ComPtr<ID3D11SamplerState> sampler_;
    ComPtr<ID3D11RasterizerState> solid_, wire_;
    ComPtr<ID3D11DepthStencilState> depth_, noDepth_, depthRead_;
    ComPtr<ID3D11BlendState> blendAlpha_, blendAdd_;
    std::map<std::string, ComPtr<ID3D11ShaderResourceView>> fxTextures_;
    std::vector<GfxSprite> sprites_;
    ComPtr<ID3D11Buffer> fxVb_[4], fxIb_;
    size_t fxCapacity_ = 0;  // sprites
    void DrawSprites(DirectX::FXMMATRIX view);

    struct GpuMesh {
        ComPtr<ID3D11Buffer> vb[4], ib;
        std::vector<Submesh> submeshes;
        std::vector<GpuMaterial> materials;
        float radius = 0;
        bool sky = false;
        bool visible = true;
        DirectX::XMFLOAT4 tint = {0, 0, 0, 0};
        DirectX::XMFLOAT4X4 world = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
    };
    GpuMesh Upload(const Model& model, const std::vector<const DdsImage*>& textures);

    std::vector<GpuMesh> meshes_;  // [0] is the primary (framed, skinnable) model
    float center_[3] = {}, radius_ = 1.0f;
    uint32_t width_ = 0, height_ = 0;
    Ui ui_;
};

}  // namespace hw
