#include "zmsaver_thumbnail.h"

#if defined(KISAK_NX) && defined(KISAK_SP)
#include <gfx_d3d/r_gfx.h>
#include <gfx_d3d/r_image.h>
#include <gfx_d3d/r_rendercmds.h>
#include <gfx_d3d/r_state.h>
#include <gfx_d3d/rb_backend.h>
#include <gfx_d3d/rb_shade.h>
#include <qcommon/common.h>
#include <qcommon/threads.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

namespace {
std::mutex thumbnailMutex;
std::condition_variable thumbnailReady;
std::uint64_t nextThumbnailRequest = 0;
std::uint64_t activeThumbnailRequest = 0;
std::atomic<std::uint64_t> queuedThumbnailRequest{0};
std::unique_ptr<zmsaver::Thumbnail> capturedThumbnail;
bool thumbnailComplete = false;

std::mutex thumbnailImageMutex;
GfxImage thumbnailImage{};
std::atomic<unsigned> thumbnailDeviceGeneration{0};
constexpr unsigned thumbnailPitch = zmsaver::kThumbnailWidth * 4;

std::mutex auditShotMutex;
std::string auditShotPath;
std::atomic<bool> auditShotPending{false};

std::unique_ptr<zmsaver::Thumbnail> ReadZMSaverScene(IDirect3DSurface9 *scene, const GfxViewport &viewport)
{
    D3DSURFACE_DESC desc{};
    if (!dx.device || !scene || FAILED(scene->GetDesc(&desc))
        || (desc.Format != D3DFMT_X8R8G8B8 && desc.Format != D3DFMT_A8R8G8B8)
        || viewport.x < 0 || viewport.y < 0 || viewport.width <= 0 || viewport.height <= 0
        || static_cast<unsigned>(viewport.x) + static_cast<unsigned>(viewport.width) > desc.Width
        || static_cast<unsigned>(viewport.y) + static_cast<unsigned>(viewport.height) > desc.Height)
        return {};

    const auto release = [](IDirect3DSurface9 *surface) { surface->Release(); };
    using Surface = std::unique_ptr<IDirect3DSurface9, decltype(release)>;
    Surface resolved(nullptr, release);
    IDirect3DSurface9 *raw = nullptr;
    if (desc.MultiSampleType != D3DMULTISAMPLE_NONE)
    {
        if (FAILED(dx.device->CreateRenderTarget(desc.Width, desc.Height, desc.Format,
            D3DMULTISAMPLE_NONE, 0, FALSE, &raw, nullptr)) || !raw)
            return {};
        resolved.reset(raw);
        if (FAILED(dx.device->StretchRect(scene, nullptr, resolved.get(), nullptr, D3DTEXF_NONE)))
            return {};
        scene = resolved.get();
    }

    raw = nullptr;
    if (FAILED(dx.device->CreateRenderTarget(zmsaver::kThumbnailWidth, zmsaver::kThumbnailHeight, desc.Format,
        D3DMULTISAMPLE_NONE, 0, FALSE, &raw, nullptr)) || !raw)
        return {};
    const Surface scaled(raw, release);
    const RECT crop{viewport.x, viewport.y, viewport.x + viewport.width, viewport.y + viewport.height};
    if (FAILED(dx.device->StretchRect(scene, &crop, scaled.get(), nullptr, D3DTEXF_LINEAR))
        && FAILED(dx.device->StretchRect(scene, &crop, scaled.get(), nullptr, D3DTEXF_POINT)))
        return {};

    raw = nullptr;
    if (FAILED(dx.device->CreateOffscreenPlainSurface(zmsaver::kThumbnailWidth, zmsaver::kThumbnailHeight,
        desc.Format, D3DPOOL_SYSTEMMEM, &raw, nullptr)) || !raw)
        return {};
    const Surface staging(raw, release);
    auto image = std::unique_ptr<zmsaver::Thumbnail>(new (std::nothrow) zmsaver::Thumbnail);
    if (!image || FAILED(dx.device->GetRenderTargetData(scaled.get(), staging.get())))
        return {};

    D3DLOCKED_RECT locked{};
    if (FAILED(staging->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
        return {};
    const bool readable = locked.pBits && locked.Pitch >= static_cast<int>(thumbnailPitch);
    if (readable)
        for (unsigned row = 0; row < zmsaver::kThumbnailHeight; ++row)
            std::memcpy(image->data() + row * thumbnailPitch,
                static_cast<const std::uint8_t *>(locked.pBits) + row * locked.Pitch, thumbnailPitch);
    if (FAILED(staging->UnlockRect()) || !readable)
        return {};
    bool varies = false;
    for (unsigned pixel = 0; pixel < image->size(); pixel += 4)
    {
        auto *bgra = image->data() + pixel;
        varies |= bgra[0] != (*image)[0] || bgra[1] != (*image)[1] || bgra[2] != (*image)[2];
        bgra[3] = 255;
    }
    return varies ? std::move(image) : nullptr;
}
} // namespace

std::uint64_t R_RequestZMSaverThumbnail()
{
    std::lock_guard lock(thumbnailMutex);
    activeThumbnailRequest = ++nextThumbnailRequest;
    capturedThumbnail.reset();
    thumbnailComplete = false;
    queuedThumbnailRequest.store(activeThumbnailRequest);
    return activeThumbnailRequest;
}

bool R_ZMSaverThumbnailPending()
{
    return queuedThumbnailRequest.load(std::memory_order_relaxed) != 0;
}

std::unique_ptr<zmsaver::Thumbnail> R_WaitZMSaverThumbnail(std::uint64_t request)
{
    if (!request)
        return {};
    std::unique_lock lock(thumbnailMutex);
    thumbnailReady.wait_for(lock, std::chrono::milliseconds(400), [&] {
        return thumbnailComplete || activeThumbnailRequest != request;
    });
    if (activeThumbnailRequest != request)
        return {};
    activeThumbnailRequest = 0;
    queuedThumbnailRequest.store(0);
    return std::move(capturedThumbnail);
}

void R_CancelZMSaverThumbnail(std::uint64_t request)
{
    std::lock_guard lock(thumbnailMutex);
    if (request && activeThumbnailRequest == request)
    {
        activeThumbnailRequest = 0;
        queuedThumbnailRequest.store(0);
        capturedThumbnail.reset();
        thumbnailReady.notify_one();
    }
}

void RB_CaptureZMSaverThumbnail(IDirect3DSurface9 *scene, const GfxViewport &viewport)
{
    if (!R_ZMSaverThumbnailPending())
        return;
    const auto request = queuedThumbnailRequest.exchange(0);
    if (!request)
        return;
    if (tess.indexCount)
        RB_EndTessSurface();
    auto image = ReadZMSaverScene(scene, viewport);
    std::lock_guard lock(thumbnailMutex);
    if (activeThumbnailRequest == request)
    {
        capturedThumbnail = std::move(image);
        thumbnailComplete = true;
        thumbnailReady.notify_one();
    }
}

GfxImage *R_ZMSaverThumbnailImage()
{
    return &thumbnailImage;
}

bool R_UploadZMSaverThumbnail(const zmsaver::Thumbnail &pixels)
{
    if (!dx.device || !Sys_IsMainThread() || r_glob.remoteScreenUpdateNesting)
        return false;
    R_SyncRenderThread();
    std::lock_guard lock(thumbnailImageMutex);
    if (!thumbnailImage.texture.map)
    {
        IDirect3DTexture9 *texture = nullptr;
        if (!dx.device || FAILED(dx.device->CreateTexture(zmsaver::kThumbnailWidth, zmsaver::kThumbnailHeight, 1, 0,
            D3DFMT_A8R8G8B8, D3DPOOL_MANAGED, &texture, nullptr)) || !texture)
            return false;
        thumbnailImage.width = zmsaver::kThumbnailWidth;
        thumbnailImage.height = zmsaver::kThumbnailHeight;
        thumbnailImage.depth = 1;
        thumbnailImage.levelCount = 1;
        thumbnailImage.mapType = MAPTYPE_2D;
        thumbnailImage.name = "$zmsaver_thumbnail";
        thumbnailImage.texture.map = texture;
    }
    auto *texture = thumbnailImage.texture.map;
    D3DLOCKED_RECT locked{};
    if (FAILED(texture->LockRect(0, &locked, nullptr, 0)))
        return false;
    const bool writable = locked.pBits && locked.Pitch >= static_cast<int>(thumbnailPitch);
    if (writable)
        for (unsigned row = 0; row < zmsaver::kThumbnailHeight; ++row)
            std::memcpy(static_cast<std::uint8_t *>(locked.pBits) + row * locked.Pitch,
                pixels.data() + row * thumbnailPitch, thumbnailPitch);
    return SUCCEEDED(texture->UnlockRect(0)) && writable;
}

unsigned R_ZMSaverThumbnailDeviceGeneration()
{
    return thumbnailDeviceGeneration.load();
}

void R_ReleaseZMSaverThumbnailImage()
{
    std::lock_guard lock(thumbnailImageMutex);
    if (auto *texture = thumbnailImage.texture.map)
    {
        thumbnailImage.texture.map = nullptr;
        texture->Release();
    }
    ++thumbnailDeviceGeneration;
}

void R_RequestZMSaverAuditShot(const char *osPath)
{
    std::lock_guard lock(auditShotMutex);
    auditShotPath = osPath ? osPath : "";
    auditShotPending.store(!auditShotPath.empty(), std::memory_order_release);
}

bool R_ZMSaverAuditShotPending()
{
    return auditShotPending.load(std::memory_order_acquire);
}

void RB_CaptureZMSaverAuditShot()
{
    if (!auditShotPending.load(std::memory_order_acquire))
        return;
    std::string path;
    {
        std::lock_guard lock(auditShotMutex);
        path = auditShotPath;
        auditShotPath.clear();
    }
    const auto finishPending = []() {
        auditShotPending.store(false, std::memory_order_release);
    };
    if (path.empty() || !dx.device)
    {
        finishPending();
        return;
    }
    const auto release = [](IDirect3DSurface9 *surface) { surface->Release(); };
    using Surface = std::unique_ptr<IDirect3DSurface9, decltype(release)>;
    IDirect3DSurface9 *raw = nullptr;
    if (dx.targetWindowIndex >= 0 && dx.targetWindowIndex < dx.windowCount && dx.windows[dx.targetWindowIndex].swapChain)
        dx.windows[dx.targetWindowIndex].swapChain->GetBackBuffer(0, D3DBACKBUFFER_TYPE_MONO, &raw);
    if (!raw)
        dx.device->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &raw);
    if (!raw)
    {
        finishPending();
        return;
    }
    const Surface back(raw, release);
    D3DSURFACE_DESC desc{};
    if (FAILED(back->GetDesc(&desc)) || !desc.Width || !desc.Height
        || (desc.Format != D3DFMT_A8R8G8B8 && desc.Format != D3DFMT_X8R8G8B8))
    {
        finishPending();
        return;
    }
    raw = nullptr;
    if (FAILED(dx.device->CreateOffscreenPlainSurface(desc.Width, desc.Height, desc.Format,
        D3DPOOL_SYSTEMMEM, &raw, nullptr)) || !raw)
    {
        finishPending();
        return;
    }
    const Surface staging(raw, release);
    if (FAILED(dx.device->GetRenderTargetData(back.get(), staging.get())))
    {
        finishPending();
        return;
    }
    D3DLOCKED_RECT locked{};
    if (FAILED(staging->LockRect(&locked, nullptr, D3DLOCK_READONLY)))
    {
        finishPending();
        return;
    }
    const unsigned rowBytes = desc.Width * 4u;
    const bool readable = locked.pBits && locked.Pitch >= static_cast<int>(rowBytes);
    bool wrote = false;
    if (readable)
    {
        std::error_code ec;
        auto parent = std::filesystem::path(path).parent_path();
        if (!parent.empty())
            std::filesystem::create_directories(parent, ec);
        if (FILE *fp = std::fopen(path.c_str(), "wb"))
        {
            const std::uint8_t header[18]{
                0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                static_cast<std::uint8_t>(desc.Width & 0xffu), static_cast<std::uint8_t>((desc.Width >> 8) & 0xffu),
                static_cast<std::uint8_t>(desc.Height & 0xffu), static_cast<std::uint8_t>((desc.Height >> 8) & 0xffu),
                24, 0x20
            };
            std::vector<std::uint8_t> bgr(desc.Width * 3u);
            wrote = std::fwrite(header, 1, sizeof(header), fp) == sizeof(header);
            for (unsigned y = 0; y < desc.Height && wrote; ++y)
            {
                const auto *src = static_cast<const std::uint8_t *>(locked.pBits) + y * locked.Pitch;
                for (unsigned x = 0; x < desc.Width; ++x)
                {
                    bgr[x * 3u + 0u] = src[x * 4u + 0u];
                    bgr[x * 3u + 1u] = src[x * 4u + 1u];
                    bgr[x * 3u + 2u] = src[x * 4u + 2u];
                }
                wrote = std::fwrite(bgr.data(), 1, bgr.size(), fp) == bgr.size();
            }
            if (std::fclose(fp) != 0)
                wrote = false;
        }
    }
    staging->UnlockRect();
    if (wrote)
        Com_Printf(15, "ZMSAVER_AUDIT_SHOT path=%s w=%u h=%u\n", path.c_str(), desc.Width, desc.Height);
    finishPending();
}
#endif
