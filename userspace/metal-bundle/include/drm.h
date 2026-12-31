/*
 * Forwarder: the real libdrm xf86drm.h includes <drm.h>. Mesa ships the kernel
 * UAPI under drm-uapi/, so this resolves through Mesa's -I<mesa>/include path.
 */
#ifndef AMDMACGPU_FWD_DRM_H
#define AMDMACGPU_FWD_DRM_H
#include <drm-uapi/drm.h>
#endif
