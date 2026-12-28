/*
 * Copyright (c) 2026 Shahin Sharkar
 * SPDX-License-Identifier: MIT
 *
 * Minimal xf86drm.h compatibility header for Mesa RADV on Darwin,
 * backed by libamdmacgpu_metal_bridge (AMDGPUBringupUserClient).
 */

#ifndef XF86DRM_H
#define XF86DRM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LIBDRM_DARWIN_SHIM          1
#define AMDGPU_DARWIN_RENDER_NODE   "/dev/dri/renderD128"
#define AMDGPU_DARWIN_LIVE_FD       1024

#define DRM_NODE_PRIMARY            0
#define DRM_NODE_CONTROL            1
#define DRM_NODE_RENDER             2
#define DRM_NODE_MAX                3

#define DRM_BUS_PCI                 0
#define DRM_DEVICE_GET_PCI_REVISION (1u << 0)

typedef struct _drmVersion {
    int   version_major;
    int   version_minor;
    int   version_patchlevel;
    int   name_len;
    char *name;
    int   date_len;
    char *date;
    int   desc_len;
    char *desc;
} drmVersion, *drmVersionPtr;

typedef struct _drmPciBusInfo {
    uint16_t domain;
    uint8_t  bus;
    uint8_t  dev;
    uint8_t  func;
} drmPciBusInfo, *drmPciBusInfoPtr;

typedef struct _drmPciDeviceInfo {
    uint16_t vendor_id;
    uint16_t device_id;
    uint16_t subvendor_id;
    uint16_t subdevice_id;
    uint8_t  revision_id;
} drmPciDeviceInfo, *drmPciDeviceInfoPtr;

typedef struct _drmDevice {
    char **nodes;
    int    available_nodes;
    int    bustype;
    union {
        drmPciBusInfoPtr pci;
    } businfo;
    union {
        drmPciDeviceInfoPtr pci;
    } deviceinfo;
} drmDevice, *drmDevicePtr;

drmVersionPtr drmGetVersion(int fd);
void          drmFreeVersion(drmVersionPtr v);

int  drmGetDevices2(uint32_t flags, drmDevicePtr devices[], int max_devices);
void drmFreeDevices(drmDevicePtr devices[], int count);

int  drmIoctl(int fd, unsigned long request, void *arg);

/* Darwin helpers for bypassing Linux /dev/dri/renderD* open()/close() */
int  drmDarwinOpenRenderNode(const char *path);
int  drmDarwinCloseRenderNode(int fd);

#ifdef __cplusplus
}
#endif

#endif /* XF86DRM_H */
