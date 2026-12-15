#pragma once

#if defined(KISAK_NX) && defined(KISAK_SP)
#include "game_mp/zmsaver_capture.h"
#include <d3d9.h>
#include <cstdint>
#include <memory>

struct GfxImage;
struct GfxViewport;

std::uint64_t R_RequestZMSaverThumbnail();
bool R_ZMSaverThumbnailPending();
std::unique_ptr<zmsaver::Thumbnail> R_WaitZMSaverThumbnail(std::uint64_t request);
void R_CancelZMSaverThumbnail(std::uint64_t request);
void RB_CaptureZMSaverThumbnail(IDirect3DSurface9 *scene, const GfxViewport &viewport);

GfxImage *R_ZMSaverThumbnailImage();
bool R_UploadZMSaverThumbnail(const zmsaver::Thumbnail &pixels);
unsigned R_ZMSaverThumbnailDeviceGeneration();
void R_ReleaseZMSaverThumbnailImage();

void R_RequestZMSaverAuditShot(const char *osPath);
bool R_ZMSaverAuditShotPending();
void RB_CaptureZMSaverAuditShot();
#endif
